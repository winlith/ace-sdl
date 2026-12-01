#include "services/fileio.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <system_error>
#include <utility>

#include "core/fsutil.h"
#include "vm/data_segment.h"
#include "vm/strings.h"

namespace tg {

namespace fs = std::filesystem;

namespace {

int16_t arg(Span<int16_t> a, size_t i) { return i < a.size() ? a[i] : int16_t(0); }
uint16_t uarg(Span<int16_t> a, size_t i) { return uint16_t(arg(a, i)); }

char lower_c(char c) { return char(std::tolower(static_cast<unsigned char>(c))); }

std::string lower(std::string s) {
  for (char& c : s) c = lower_c(c);
  return s;
}

bool iequals(const std::string& a, const std::string& b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); i++)
    if (lower_c(a[i]) != lower_c(b[i])) return false;
  return true;
}

bool is_file(const std::string& p) {
  std::error_code ec;
  return !p.empty() && fs::is_regular_file(p, ec);
}

// DOS wildcards, case-insensitive: '*' any run, '?' one character; "*.*" is every name.
bool wild_match(const std::string& pat, const std::string& name) {
  if (pat == "*.*") return true;
  size_t p = 0, n = 0, star = std::string::npos, mark = 0;
  while (n < name.size()) {
    if (p < pat.size() && (pat[p] == '?' || lower_c(pat[p]) == lower_c(name[n]))) {
      p++;
      n++;
    } else if (p < pat.size() && pat[p] == '*') {
      star = p++;
      mark = n;
    } else if (star != std::string::npos) {
      p = star + 1;
      n = ++mark;
    } else {
      return false;
    }
  }
  while (p < pat.size() && pat[p] == '*') p++;
  return p == pat.size();
}

// The existing entry of `dir` named `part`, exact first, then ignoring case; else `part`.
std::string match_entry(const fs::path& dir, const std::string& part) {
  std::error_code ec;
  if (fs::exists(dir / part, ec)) return part;
  for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
    const std::string n = it->path().filename().string();
    if (iequals(n, part)) return n;
  }
  return part;
}

// `parts` under `base`, each matched to an existing entry; `matched` gets the names used.
std::string resolve_ci(const std::string& base, const std::vector<std::string>& parts,
                       std::vector<std::string>* matched = nullptr) {
  fs::path p(base);
  for (const std::string& part : parts) {
    const std::string m = match_entry(p, part);
    if (matched) matched->push_back(m);
    p /= m;
  }
  return p.string();
}

}  // namespace

// ---- FileTable ------------------------------------------------------------------------

FileTable::Entry* FileTable::entry(int16_t h) {
  if (h <= 0 || size_t(h) > files_.size() || !files_[size_t(h) - 1].f) return nullptr;
  return &files_[size_t(h) - 1];
}

const FileTable::Entry* FileTable::entry(int16_t h) const {
  if (h <= 0 || size_t(h) > files_.size() || !files_[size_t(h) - 1].f) return nullptr;
  return &files_[size_t(h) - 1];
}

int16_t FileTable::add(std::FILE* f, bool can_read, bool can_write) {
  if (!f) return 0;
  size_t i = 0;
  while (i < files_.size() && files_[i].f) i++;
  if (i == files_.size()) {
    if (files_.size() >= kMaxFiles) {
      std::fclose(f);
      return 0;
    }
    files_.emplace_back();
  }
  std::setvbuf(f, nullptr, _IONBF, 0);  // mmio without MMIO_ALLOCBUF: every call reaches the file
  files_[i] = Entry{f, can_read, can_write, 0};
  return int16_t(i + 1);
}

bool FileTable::close(int16_t h) {
  Entry* e = entry(h);
  if (!e) return false;
  std::fclose(e->f);
  *e = Entry{};
  return true;
}

void FileTable::close_all() {
  for (Entry& e : files_)
    if (e.f) std::fclose(e.f);
  files_.clear();
}

size_t FileTable::open_count() const {
  return size_t(std::count_if(files_.begin(), files_.end(), [](const Entry& e) { return e.f; }));
}

long FileTable::read(int16_t h, void* dst, size_t n) {
  Entry* e = entry(h);
  if (!e || !e->can_read) return -1;
  if (n == 0 || e->before_start) return 0;
  if (e->last == 2) std::fseek(e->f, 0, SEEK_CUR);
  e->last = 1;
  const size_t got = std::fread(dst, 1, n, e->f);
  if (got == 0 && std::ferror(e->f)) {
    std::clearerr(e->f);
    return -1;
  }
  return long(got);
}

long FileTable::write(int16_t h, const void* src, size_t n) {
  Entry* e = entry(h);
  if (!e || !e->can_write) return -1;
  if (n == 0 || e->before_start) return 0;
  if (e->last == 1) std::fseek(e->f, 0, SEEK_CUR);
  e->last = 2;
  const size_t put = std::fwrite(src, 1, n, e->f);
  if (put == 0) {
    std::clearerr(e->f);
    return -1;
  }
  return long(put);
}

long FileTable::seek(int16_t h, long off, int origin) {
  Entry* e = entry(h);
  if (!e) return -1;
  e->last = 0;
  if (std::fseek(e->f, off, origin) != 0) return -1;
  e->before_start = false;
  return std::ftell(e->f);
}

long FileTable::seek_back(int16_t h, uint16_t back) {
  Entry* e = entry(h);
  if (!e) return -1;
  const long size = length(h);
  if (size < 0) return -1;
  if (long(back) > size) {
    e->before_start = true;
    return -1;
  }
  return seek(h, size - long(back), SEEK_SET);
}

long FileTable::length(int16_t h) {
  Entry* e = entry(h);
  if (!e) return -1;
  e->last = 0;  // the seeks below also separate a read from a write
  const long cur = std::ftell(e->f);
  if (cur < 0 || std::fseek(e->f, 0, SEEK_END) != 0) return -1;
  const long len = std::ftell(e->f);
  std::fseek(e->f, cur, SEEK_SET);
  return len;
}

// ---- PathMap --------------------------------------------------------------------------

PathMap::PathMap(std::string save_dir, std::string data_dir)
    : save_(std::move(save_dir)), data_(std::move(data_dir)) {}

PathMap::Split PathMap::split(const std::string& win) const {
  std::string s = win;
  std::replace(s.begin(), s.end(), '/', '\\');
  Split out;
  std::string rest = s;
  if (s.size() >= 2 && std::isalpha(static_cast<unsigned char>(s[0])) && s[1] == ':') {
    out.module = false;
    out.root = std::string(1, lower_c(s[0]));
    rest = s.substr(2);  // "c:name" (drive-relative) is taken from the root
  } else if (!s.empty() && s[0] == '\\') {
    out.module = false;
    out.root = "c";
  }
  size_t p = 0;
  while (p <= rest.size()) {
    size_t e = rest.find('\\', p);
    if (e == std::string::npos) e = rest.size();
    const std::string part = rest.substr(p, e - p);
    if (part == "..") {
      if (!out.parts.empty()) out.parts.pop_back();
    } else if (!part.empty() && part != ".") {
      out.parts.push_back(part);
    }
    p = e + 1;
  }
  // C:\ACE is the module directory.
  const std::string mod(kModuleDir);
  const std::string mod_dir = lower(mod.substr(3, mod.size() - 4));  // "ace"
  if (!out.module && out.root == lower(mod.substr(0, 1)) && !out.parts.empty() &&
      iequals(out.parts[0], mod_dir)) {
    out.module = true;
    out.root.clear();
    out.parts.erase(out.parts.begin());
  }
  return out;
}

bool PathMap::game_file(const std::string& name) {
  return name.size() > 4 && iequals(name.substr(name.size() - 4), ".dat");
}

PathMap::Host PathMap::map(const std::string& win) const {
  const Split sp = split(win);
  Host h;
  h.area_root = sp.parts.empty();
  // A name the save area does not have yet takes the game file's spelling (LAB.DAT, not lab.dat).
  std::vector<std::string> names = sp.parts;
  if (sp.module && !data_.empty() && !sp.parts.empty() && game_file(sp.parts.back())) {
    names.clear();
    h.data = resolve_ci(data_, sp.parts, &names);
  }
  if (!save_.empty()) {
    const std::string base = sp.root.empty() ? save_ : (fs::path(save_) / sp.root).string();
    h.save = resolve_ci(base, names);
  }
  return h;
}

bool PathMap::ensure_save_root(const std::string& win) const {
  if (save_.empty()) return false;
  const Split sp = split(win);
  fs::path root(save_);
  if (!sp.root.empty()) root /= match_entry(root, sp.root);
  return fsx::make_dirs(root.string());
}

// ---- FileIo ---------------------------------------------------------------------------

FileIo::FileIo(PluginContext& ctx, FileTable& files)
    : ctx_(ctx), files_(files), paths_(ctx.save_dir, ctx.data_dir) {}

std::optional<std::string> FileIo::get_string(uint16_t h) const {
  if (!ctx_.strings || !ctx_.strings->valid(h)) return std::nullopt;
  return ctx_.strings->get(h);
}

bool FileIo::variable(uint16_t h) const { return ctx_.strings && ctx_.strings->writable(h); }

std::vector<char> FileIo::buffer(uint16_t h) const {
  std::vector<char> b(SceneStrings::kMaxChars + 1, 0);
  const std::string s = ctx_.strings->get(h);
  std::copy_n(s.begin(), std::min(s.size(), SceneStrings::kMaxChars), b.begin());
  return b;
}

void FileIo::store(uint16_t h, const std::vector<char>& b) {
  const auto nul = std::find(b.begin(), b.end(), '\0');
  ctx_.strings->set(h, std::string(b.begin(), nul));
}

bool FileIo::exists(const PathMap::Host& h) const { return is_file(h.save) || is_file(h.data); }

// MMIO_EXIST / MMIO_DELETE / MMIO_CREATE are OpenFile's OF_EXIST / OF_DELETE /
// OF_CREATE: a regular file, deleted only in the save area, created or truncated there.
int16_t FileIo::open(const std::string& name, uint16_t flags) {
  const PathMap::Host h = paths_.map(name);
  if (flags & 0x200) {
    return int16_t(fsx::remove_file(h.save));
  }
  int mode = 0;  // MMIO_READ
  if ((flags & 1) && (flags & 2))
    mode = 2;  // MMIO_READWRITE
  else if (flags & 2)
    mode = 1;  // MMIO_WRITE
  bool create = false;
  if (flags & 0x10) {
    if (exists(h)) return 0;
    create = true;
  }
  if (flags & 0x120) create = true;
  if ((flags & 0x40) && !exists(h)) return 0;
  if ((flags & 0xC0) && !(flags & 3)) return 0;

  const bool can_read = mode != 1, can_write = mode != 0;
  std::FILE* f = nullptr;
  if (create) {
    if (h.save.empty() || h.area_root) return 0;
    if (!paths_.ensure_save_root(name)) return write_failed(h.save);
    f = std::fopen(h.save.c_str(), "w+b");
    if (!f) return write_failed(h.save);
  } else if (!can_write) {
    const std::string& p = is_file(h.save) ? h.save : h.data;
    if (is_file(p)) f = std::fopen(p.c_str(), "rb");
  } else {
    if (!is_file(h.save)) {  // writing a game file: work on a copy in the save area
      if (h.save.empty() || !is_file(h.data)) return 0;
      if (!paths_.ensure_save_root(name)) return write_failed(h.save);
      fsx::make_dirs(fs::path(h.save).parent_path().string());
      if (!fsx::copy_file(h.data, h.save)) return write_failed(h.save);
    }
    f = std::fopen(h.save.c_str(), "r+b");
    if (!f) return write_failed(h.save);
  }
  return files_.add(f, can_read, can_write);
}

// The save directory cannot be written (read-only game directory): FILEOPEN returns 0 as in the
// original; the first such failure is traced once.
int16_t FileIo::write_failed(const std::string& path) {
  if (!write_failed_traced_ && ctx_.trace) ctx_.trace("svc fileio write_failed " + path);
  write_failed_traced_ = true;
  return 0;
}

// N items of 1, 2 or 4 bytes into consecutive variables; stops at a short read.
int16_t FileIo::get_items(int16_t h, uint16_t var, uint16_t n, int size) {
  uint16_t count = 0;
  for (; count < n; count++, var = uint16_t(var + 2)) {
    uint8_t b[4] = {};
    if (files_.read(h, b, size_t(size)) != size) break;
    const int16_t v = int16_t(uint16_t(b[0] | b[1] << 8));
    if (size == 1) {
      ctx_.ds.set_byte(var, b[0]);  // only the low byte
    } else {
      ctx_.ds.set_word(var, v);
      if (size == 4) ctx_.ds.set_word(uint16_t(var + 2), 0);  // the next variable
    }
  }
  return int16_t(count);
}

// The low byte, the word, or the word and a zero high word.
int16_t FileIo::put_items(int16_t h, uint16_t var, uint16_t n, int size) {
  uint16_t count = 0;
  for (; count < n; count++, var = uint16_t(var + 2)) {
    const uint16_t v = uint16_t(ctx_.ds.word(var));
    const uint8_t b[4] = {uint8_t(v), uint8_t(v >> 8), 0, 0};
    if (files_.write(h, b, size_t(size)) != size) break;
  }
  return int16_t(count);
}

// (Default path +) pattern; counts every match (attribute 0: no directories), then
// finds the first again and copies its name.
int16_t FileIo::find_first(uint16_t pattern, uint16_t out, bool default_path) {
  const std::optional<std::string> pat = get_string(pattern);
  if (!pat) return 0;
  find_ = Find{};
  std::string full = (default_path ? std::string(PathMap::kModuleDir) : std::string()) + *pat;
  std::replace(full.begin(), full.end(), '/', '\\');
  const size_t slash = full.find_last_of("\\:");
  const std::string dir = slash == std::string::npos ? std::string() : full.substr(0, slash + 1);
  const std::string name = slash == std::string::npos ? full : full.substr(slash + 1);
  const PathMap::Host h = paths_.map(dir);

  std::vector<std::string> names;
  const std::string data_dir = paths_.map(dir + "x.dat").data;  // the module dir in the game files
  const std::string game_dir = data_dir.empty() ? data_dir : fs::path(data_dir).parent_path().string();
  const std::string dirs[2] = {h.save, game_dir};
  for (int k = 0; k < 2; k++) {
    const std::string& d = dirs[k];
    std::error_code ec;
    if (d.empty() || !fs::is_directory(d, ec)) continue;
    for (fs::directory_iterator it(d, ec), end; !ec && it != end; it.increment(ec)) {
      std::error_code fec;
      if (!it->is_regular_file(fec)) continue;
      const std::string n = it->path().filename().string();
      if (!wild_match(name, n) || (k == 1 && !PathMap::game_file(n))) continue;
      if (std::none_of(names.begin(), names.end(), [&](const std::string& o) { return iequals(o, n); }))
        names.push_back(n);
    }
  }
  std::sort(names.begin(), names.end(),
            [](const std::string& a, const std::string& b) { return lower(a) < lower(b); });
  if (names.empty()) return 0;
  find_->names = std::move(names);
  find_->next = 1;
  if (variable(out)) ctx_.strings->set(out, find_->names[0]);
  return int16_t(find_->names.size());
}

int16_t FileIo::find_next(uint16_t out) {
  if (!find_ || find_->next >= find_->names.size()) return 0;
  if (variable(out)) ctx_.strings->set(out, find_->names[find_->next]);
  find_->next++;
  return 1;
}

// DOS mkdir / rmdir, in the save area only.
bool FileIo::dir_create(const std::string& path) {
  const PathMap::Host h = paths_.map(path);
  if (h.save.empty() || h.area_root || !paths_.ensure_save_root(path)) return false;
  std::error_code ec;
  return fs::create_directory(h.save, ec);
}

bool FileIo::dir_remove(const std::string& path) {
  const PathMap::Host h = paths_.map(path);
  if (h.save.empty() || h.area_root) return false;
  return fsx::remove_dir(h.save);
}

// The original returns TEMP= / TMP= from the DOS environment. The port's temp dir is the save
// area's "temp", created on demand.
int16_t FileIo::temp_dir(uint16_t out) {
  if (!variable(out)) return 0;
  const std::string path = std::string(PathMap::kModuleDir) + "temp";
  ctx_.strings->set(out, path);
  dir_create(path);
  return 1;
}

bool FileIo::call(const std::string& name, Span<int16_t> a, int16_t& r) {
  r = 0;
  struct Items {
    const char* name;
    int size;
    bool put;
  };
  static const Items items[] = {{"FILEGETC", 1, false}, {"FILEGETS", 2, false},
                                {"FILEGETL", 4, false}, {"FILEPUTC", 1, true},
                                {"FILEPUTS", 2, true},  {"FILEPUTL", 4, true}};
  for (const Items& it : items) {
    if (name == it.name) {  // (h, &var, n)
      r = it.put ? put_items(arg(a, 0), uarg(a, 1), uarg(a, 2), it.size)
                 : get_items(arg(a, 0), uarg(a, 1), uarg(a, 2), it.size);
      return true;
    }
  }

  if (name == "FILEOPEN") {
    if (auto s = get_string(uarg(a, 0))) r = open(*s, uarg(a, 1));
  } else if (name == "FILEDATAOPEN") {
    // The data path (or the default path) + name is copied back into the string
    // with lstrcpy, then FILEOPEN reads it from there. A constant cannot be written here; the
    // original overwrites the constant pool copy (and whatever follows it) until the scene is
    // loaded again. A variable keeps 127 characters; the original runs into the next one.
    const uint16_t h = uarg(a, 0);
    if (auto s = get_string(h)) {
      const std::string full = (data_path_.empty() ? std::string(PathMap::kModuleDir) : data_path_) + *s;
      if (variable(h)) ctx_.strings->set(h, full);
      r = open(full, uarg(a, 1));
    }
  } else if (name == "FILECLOSE") {
    files_.close(arg(a, 0));  // mmioClose returns 0
  } else if (name == "FILEREAD" || name == "FILEWRITE") {
    const uint16_t sv = uarg(a, 1);
    if (variable(sv)) {  // (h, &strvar, count), count clamped to 127
      const size_t n = std::min<size_t>(uarg(a, 2), SceneStrings::kMaxChars);
      std::vector<char> b = buffer(sv);
      if (name == "FILEREAD") {
        const long got = files_.read(arg(a, 0), b.data(), n);
        if (got > 0) store(sv, b);
        r = int16_t(got);
      } else {
        r = int16_t(files_.write(arg(a, 0), b.data(), n));
      }
    }
  } else if (name == "FILEREADLINE") {
    // Up to 127 bytes until a CR; the CR becomes the end and the byte after it is
    // read and dropped. Nothing else ends the string: at the end of the file the old text after
    // the new bytes stays. The original also looks at the byte before the buffer (the previous
    // variable's last byte); here that byte is 0.
    const int16_t fh = arg(a, 0);
    const uint16_t sv = uarg(a, 1);
    if (variable(sv)) {
      std::vector<char> b = buffer(sv);
      char before = 0;
      auto at = [&](size_t p) -> char& { return p == 0 ? before : b[p - 1]; };  // p[-1]
      size_t p = 0;
      uint16_t count = 0;
      b[0] = 0;
      if (at(p) != '\r') {
        while (count <= 0x7E) {
          const long got = files_.read(fh, &b[p], 1);
          p++;
          if (got == 0) break;
          count++;
          if (b[p - 1] == '\r') break;
        }
      }
      if (at(p) == '\r') {
        at(p) = 0;
        char skip;
        files_.read(fh, &skip, 1);
      }
      store(sv, b);
      r = int16_t(count);
    }
  } else if (name == "FILEWRITELINE") {
    // The text, then CRLF only if the text write returned non-zero.
    const uint16_t sv = uarg(a, 1);
    if (variable(sv)) {
      const std::string s = ctx_.strings->get(sv);
      if (files_.write(arg(a, 0), s.data(), s.size()) != 0)
        r = int16_t(files_.write(arg(a, 0), "\r\n", 2));
    }
  } else if (name == "FILESEEK") {
    // The plugin calls mmioSeek(h, (u16)offset, origin) with origin 2 (SEEK_END) for modes 0..2
    // and 0 (SEEK_SET) otherwise, and Windows 3.1 mmio counts a SEEK_END offset back from the
    // end: a save from the original game has its room slots at 20000 - X where a port with
    // SEEK_SET wrote them at X. Past the start the seek fails; see
    // FileTable::seek_back.
    const int16_t fh = arg(a, 0), mode = arg(a, 2);
    const long pos = mode == 0 || mode == 1 || mode == 2 ? files_.seek_back(fh, uarg(a, 1))
                                                         : files_.seek(fh, long(uarg(a, 1)), SEEK_SET);
    r = int16_t(pos);
  } else if (name == "FILELENGTH") {
    r = int16_t(files_.length(arg(a, 0)));
  } else if (name == "FILEFINDFIRST") {
    r = find_first(uarg(a, 0), uarg(a, 1), arg(a, 2) != 0);
  } else if (name == "FILEFINDNEXT") {
    r = find_next(uarg(a, 0));
  } else if (name == "FILEFINDCLOSE") {
    find_.reset();
  } else if (name == "FILESETDATAPATH" || name == "FILESETDATAPATHREL") {
    if (auto s = get_string(uarg(a, 0))) {
      std::string p = name == "FILESETDATAPATHREL" ? std::string(PathMap::kModuleDir) + *s
                      : s->empty()                 ? std::string(PathMap::kModuleDir)
                                                   : *s;
      if (p.back() != '\\') p += '\\';
      data_path_ = p;
      r = 1;
    }
  } else if (name == "FILEDIRCREATE" || name == "FILEDIRCREATEREL" || name == "FILEDIRREMOVE" ||
             name == "FILEDIRREMOVEREL") {
    if (auto s = get_string(uarg(a, 0))) {
      const bool rel = name.size() > 3 && name.compare(name.size() - 3, 3, "REL") == 0;
      const std::string p = rel ? std::string(PathMap::kModuleDir) + *s : *s;
      r = int16_t(name.compare(0, 13, "FILEDIRCREATE") == 0 ? dir_create(p) : dir_remove(p));
    }
  } else if (name == "FILEGETTEMPDIR") {
    r = temp_dir(uarg(a, 0));
  } else {
    return false;
  }
  return true;
}

}  // namespace tg
