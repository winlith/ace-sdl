#include "services/plugins.h"

#include <algorithm>
#include <cctype>
#include <utility>

#include "res/resfile.h"
#include "services/fileio.h"
#include "services/pathfind.h"
#include "vm/data_segment.h"

namespace tg {

namespace {

int16_t arg(Span<int16_t> a, size_t i) { return i < a.size() ? a[i] : int16_t(0); }
uint16_t uarg(Span<int16_t> a, size_t i) { return uint16_t(arg(a, i)); }

std::string upper(std::string s) {
  for (char& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
  return s;
}

std::string lower(std::string s) {
  for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

void trace_call(const PluginContext& ctx, const std::string& name, Span<int16_t> args) {
  if (!ctx.trace) return;
  std::string line = "svc " + lower(name);
  for (int16_t a : args) line += ' ' + std::to_string(a);
  ctx.trace(line);
}

// NUL-separated names as the original walks them: the walk ends at the first empty name.
std::vector<std::string> names(const std::vector<uint8_t>& k) {
  std::vector<std::string> out;
  size_t p = 0;
  while (p < k.size()) {
    size_t e = p;
    while (e < k.size() && k[e]) e++;
    if (e == p) break;
    out.emplace_back(k.begin() + long(p), k.begin() + long(e));
    p = e + 1;
  }
  return out;
}

// i = dir*6 + frame, dirs N NE E SE S SW W NW (checked against the library's init).
// clang-format off
constexpr int16_t kWalkIncX[48] = {
     2,   3,  -1,  -4,  -5,   4,     7,   6,   8,   4,   9,  -6,   // N  NE
     3,  15,  15,  14,  14,  -2,     3,  12,   7,  11,   6,   0,   // E  SE
    -1,  -4,   6,  -2,   1,   1,    -3, -12,  -7, -11,  -6,   0,   // S  SW
    -3, -15, -15, -14, -14,   2,    -7,  -6,  -8,  -4,  -9,   6};  // W  NW
constexpr int16_t kWalkIncY[48] = {
    -8,  -8,  -6,  -9,  -8,  -6,    -7, -11,  -3,  -8,   0,   1,
    -4,  -2,   2,  -3,   4,   2,     3,  13,   4,   1,   3,  14,
     3,   6,   3,   1,   5,  -1,     3,  13,   4,   1,   3,  14,
    -4,  -2,   2,  -3,   4,   2,    -7, -11,  -3,  -8,   0,   1};
constexpr int16_t kWalkDelay[48] = {
    72,  72,  48,  72,  48,  48,    72,  72,  48,  72,  48,  48,
    72,  48,  72,  48,  48,  72,    72,  48,  72,  48,  48,  72,
    72,  48,  72,  48,  48,  72,    72,  48,  72,  48,  48,  72,
    72,  48,  72,  48,  48,  72,    72,  72,  48,  72,  48,  48};
// clang-format on

}  // namespace

// ---- ace1util -------------------------------------------------------------------------

Ace1Util::Ace1Util() { init(); }

void Ace1Util::init() {
  for (int16_t i = 0; i < 48; i++) {
    set(kIncX, i, kWalkIncX[i]);
    set(kIncY, i, kWalkIncY[i]);
    set(kDelay, i, kWalkDelay[i]);
  }
}

int16_t Ace1Util::get(uint16_t table, int16_t i) const {
  const uint16_t a = uint16_t(table + 2 * i);
  return a >= kIncX && a < kEnd && (a & 1) == 0 ? words_[(a - kIncX) / 2] : int16_t(0);
}

void Ace1Util::set(uint16_t table, int16_t i, int16_t v) {
  const uint16_t a = uint16_t(table + 2 * i);
  if (a >= kIncX && a < kEnd && (a & 1) == 0) words_[(a - kIncX) / 2] = v;
}

bool Ace1Util::call(const std::string& name, Span<int16_t> a, int16_t& r) {
  struct Getter {
    const char* name;
    uint16_t table;
  };
  static const Getter getters[] = {{"VSWALKINCX", kIncX},
                                   {"VSWALKINCY", kIncY},
                                   {"VSWALKDELAY", kDelay},
                                   {"?VSWALKQ@@ZCIII@Z", kWalkQ},
                                   {"?VSBEGCEL@@ZCIII@Z", kBegCel},
                                   {"?VSENDCEL@@ZCIII@Z", kEndCel},
                                   {"GETPATHX", kPathX},
                                   {"GETPATHY", kPathY},
                                   {"GETPATHDIR", kPathDir},
                                   {"?ARWALKNDX@@ZCIII@Z", kWalkNdx}};
  for (const Getter& g : getters) {
    if (name == g.name) {
      r = get(g.table, arg(a, 0));
      return true;
    }
  }
  static const Getter setters[] = {
      {"SETPATHX", kPathX}, {"SETPATHY", kPathY}, {"SETPATHDIR", kPathDir}};
  for (const Getter& s : setters) {
    if (name == s.name) {
      set(s.table, arg(a, 0), arg(a, 1));
      r = 0;
      return true;
    }
  }
  return false;
}

// ---- dynalloc -------------------------------------------------------------------------

DynAlloc::Slot* DynAlloc::slot(int16_t h) {
  if (h < 0 || size_t(h) >= slots_.size() || slots_[size_t(h)].size == 0) return nullptr;
  return &slots_[size_t(h)];
}

const uint8_t* DynAlloc::data(int16_t h) const {
  if (h < 0 || size_t(h) >= slots_.size() || slots_[size_t(h)].size == 0) return nullptr;
  return slots_[size_t(h)].mem.data();
}

// DYNALLOCBUF: the first slot whose size word is 0, else a new one at the end.
int16_t DynAlloc::alloc(uint16_t size) {
  size_t i = 0;
  while (i < slots_.size() && slots_[i].size != 0) i++;
  if (i == slots_.size()) {
    if (slots_.size() >= kMaxBuffers) return -1;
    slots_.emplace_back();
  }
  Slot& s = slots_[i];
  s.size = size;
  s.mem.assign(65536, 0);  // WINMALLOC(1, size): zero-filled
  return int16_t(i);
}

void DynAlloc::free(int16_t h) {
  if (Slot* s = slot(h)) {
    s->size = 0;
    s->mem.clear();
    s->mem.shrink_to_fit();
  }
}

void DynAlloc::get_byte(int16_t h, uint16_t off, uint16_t var, uint16_t n) {
  Slot* s = slot(h);
  if (!s) return;
  for (uint16_t i = 0; i < n; i++)
    ctx_.ds.set_word(uint16_t(var + 2 * i), s->mem[uint16_t(off + i)]);
}

static uint16_t word_at(const std::vector<uint8_t>& m, uint16_t off) {
  return uint16_t(m[off] | m[uint16_t(off + 1)] << 8);
}

static void set_word_at(std::vector<uint8_t>& m, uint16_t off, uint16_t v) {
  m[off] = uint8_t(v);
  m[uint16_t(off + 1)] = uint8_t(v >> 8);
}

void DynAlloc::get_short(int16_t h, uint16_t idx, uint16_t var, uint16_t n) {
  Slot* s = slot(h);
  if (!s) return;
  for (uint16_t i = 0; i < n; i++)
    ctx_.ds.set_word(uint16_t(var + 2 * i), int16_t(word_at(s->mem, uint16_t(idx * 2 + 2 * i))));
}

void DynAlloc::get_long(int16_t h, uint16_t idx, uint16_t var, uint16_t n) {
  Slot* s = slot(h);
  if (!s) return;
  for (uint16_t i = 0; i < n; i++)
    ctx_.ds.set_word(uint16_t(var + 2 * i), int16_t(word_at(s->mem, uint16_t(idx * 4 + 4 * i))));
}

void DynAlloc::put_byte(int16_t h, uint16_t off, uint16_t var, uint16_t n) {
  Slot* s = slot(h);
  if (!s) return;
  for (uint16_t i = 0; i < n; i++) s->mem[uint16_t(off + i)] = ctx_.ds.byte(uint16_t(var + 2 * i));
}

// The buffer offset is idx*2 on every pass.
void DynAlloc::put_short(int16_t h, uint16_t idx, uint16_t var, uint16_t n) {
  Slot* s = slot(h);
  if (!s) return;
  for (uint16_t i = 0; i < n; i++)
    set_word_at(s->mem, uint16_t(idx * 2), uint16_t(ctx_.ds.word(uint16_t(var + 2 * i))));
}

void DynAlloc::put_long(int16_t h, uint16_t idx, uint16_t var, uint16_t n) {
  Slot* s = slot(h);
  if (!s) return;
  for (uint16_t i = 0; i < n; i++) {
    const uint16_t off = uint16_t(idx * 4 + 4 * i);
    set_word_at(s->mem, off, uint16_t(ctx_.ds.word(uint16_t(var + 2 * i))));
    set_word_at(s->mem, uint16_t(off + 2), 0);
  }
}

// The original passes a far pointer to buf+off and an unsigned count; a range past the 64 KiB
// segment would fault there. Here it stops at the segment's end.
int16_t DynAlloc::read_file(int16_t hfile, int16_t h, uint16_t off, uint16_t count) {
  Slot* s = slot(h);
  if (!s) return 0;
  if (!files_) return -1;
  const size_t n = std::min<size_t>(count, s->mem.size() - off);
  return int16_t(files_->read(hfile, s->mem.data() + off, n));
}

int16_t DynAlloc::write_file(int16_t hfile, int16_t h, uint16_t off, uint16_t count) {
  Slot* s = slot(h);
  if (!s) return 0;
  if (!files_) return -1;
  const size_t n = std::min<size_t>(count, s->mem.size() - off);
  return int16_t(files_->write(hfile, s->mem.data() + off, n));
}

bool DynAlloc::call(const std::string& name, Span<int16_t> a, int16_t& r) {
  r = 0;
  using Accessor = void (DynAlloc::*)(int16_t, uint16_t, uint16_t, uint16_t);
  struct Entry {
    const char* name;
    Accessor fn;
  };
  static const Entry accessors[] = {
      {"DYNGETBYTE", &DynAlloc::get_byte},   {"DYNGETSHORT", &DynAlloc::get_short},
      {"DYNGETLONG", &DynAlloc::get_long},   {"DYNPUTBYTE", &DynAlloc::put_byte},
      {"DYNPUTSHORT", &DynAlloc::put_short}, {"DYNPUTLONG", &DynAlloc::put_long}};
  for (const Entry& e : accessors) {
    if (name == e.name) {  // (h, off/idx, &var, n)
      (this->*e.fn)(arg(a, 0), uarg(a, 1), uarg(a, 2), uarg(a, 3));
      return true;
    }
  }
  if (name == "DYNALLOCBUF") {
    r = alloc(uarg(a, 0));
  } else if (name == "DYNFREEBUF") {
    free(arg(a, 0));
  } else if (name == "DYNFREESYSTEM") {
    free_system();
  } else if (name == "DYNREADFILE") {
    r = read_file(arg(a, 0), arg(a, 1), uarg(a, 2), uarg(a, 3));
  } else if (name == "DYNWRITEFILE") {
    r = write_file(arg(a, 0), arg(a, 1), uarg(a, 2), uarg(a, 3));
  } else {
    return false;
  }
  return true;
}

// ---- stubs ----------------------------------------------------------------------------

bool StubPlugin::call(const std::string& name, Span<int16_t> a, int16_t& r) {
  trace_call(ctx_, name, a);
  r = 0;
  return true;
}

// ---- registry -------------------------------------------------------------------------

PluginRegistry::PluginRegistry(PluginContext ctx)
    : ctx_(std::move(ctx)), files_(std::make_unique<FileTable>()) {}

PluginRegistry::~PluginRegistry() = default;

std::unique_ptr<Plugin> PluginRegistry::make(const std::string& name) {
  if (name == "ace1util") return std::make_unique<Ace1Util>();
  if (name == "dynalloc") return std::make_unique<DynAlloc>(ctx_, files_.get());
  if (name == "fileio") return std::make_unique<FileIo>(ctx_, *files_);
  if (name == "pathfind") return std::make_unique<PathFind>(ctx_);
  return std::make_unique<StubPlugin>(ctx_);
}

void PluginRegistry::load_scene(const ResFile& file) {
  std::vector<Library> next;
  for (const std::string& raw : names(file.key_data(10))) {
    const std::string name = lower(raw);
    Library lib{name, nullptr};
    auto old = std::find_if(libs_.begin(), libs_.end(),
                            [&](const Library& l) { return l.name == name && l.impl; });
    if (old != libs_.end()) {
      lib.impl = std::move(old->impl);
      lib.impl->init();  // RtLibInit again; the module's data stays
    } else {
      lib.impl = make(name);
    }
    next.push_back(std::move(lib));
  }
  libs_ = std::move(next);

  funcs_.clear();
  const std::vector<std::string> fn = names(file.key_data(11));
  const std::vector<uint8_t>& idx = file.key_data(12);
  for (size_t k = 0; k < fn.size() && 2 * k + 1 < idx.size(); k++) {
    const uint16_t lib = uint16_t(idx[2 * k] | idx[2 * k + 1] << 8);
    funcs_.push_back({upper(fn[k]), lib < libs_.size() ? libs_[lib].impl.get() : nullptr});
  }
}

int16_t PluginRegistry::call(uint16_t fid, Span<int16_t> args) {
  const size_t k = size_t(fid) - kFirstId;
  int16_t r = 0;
  if (fid >= kFirstId && k < funcs_.size() && funcs_[k].lib &&
      funcs_[k].lib->call(funcs_[k].name, args, r))
    return r;
  // No such function: GetProcAddress would have failed at load (the original stops there).
  std::string line = "svc plugin " + std::to_string(fid);
  if (fid >= kFirstId && k < funcs_.size()) line += ' ' + lower(funcs_[k].name);
  for (int16_t a : args) line += ' ' + std::to_string(a);
  if (ctx_.trace) ctx_.trace(line);
  return 0;
}

Plugin* PluginRegistry::library(const std::string& name) {
  for (Library& l : libs_)
    if (l.name == name) return l.impl.get();
  return nullptr;
}

}  // namespace tg
