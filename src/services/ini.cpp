#include "services/ini.h"

#include <cctype>
#include <cstdint>
#include <fstream>
#include <iterator>

namespace tg {

namespace {

std::string_view trim(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
  return s;
}

bool ieq(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); i++)
    if (std::tolower(uint8_t(a[i])) != std::tolower(uint8_t(b[i]))) return false;
  return true;
}

// Name of a "[section]" line, nullopt-like via bool.
bool section_name(std::string_view line, std::string_view& name) {
  line = trim(line);
  if (line.empty() || line.front() != '[') return false;
  const size_t close = line.find(']');
  if (close == std::string_view::npos) return false;
  name = trim(line.substr(1, close - 1));
  return true;
}

// Key of a "key=value" line.
bool split_key(std::string_view line, std::string_view& key, std::string_view& value) {
  line = trim(line);
  if (line.empty() || line.front() == ';' || line.front() == '[') return false;
  const size_t eq = line.find('=');
  if (eq == std::string_view::npos) return false;
  key = trim(line.substr(0, eq));
  value = trim(line.substr(eq + 1));
  return true;
}

}  // namespace

int16_t profile_atoi(std::string_view s) {
  size_t i = 0;
  while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) i++;
  bool neg = false;
  if (i < s.size() && (s[i] == '-' || s[i] == '+')) neg = s[i++] == '-';
  uint16_t v = 0;
  for (; i < s.size() && s[i] >= '0' && s[i] <= '9'; i++) v = uint16_t(v * 10 + (s[i] - '0'));
  return int16_t(neg ? uint16_t(-int(v)) : v);
}

IniFile::IniFile(std::string path) : path_(std::move(path)) {
  if (path_.empty()) return;
  std::ifstream f(path_, std::ios::binary);
  if (!f) return;
  const std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  const size_t nl = text.find('\n');
  if (nl != std::string::npos) eol_ = nl > 0 && text[nl - 1] == '\r' ? "\r\n" : "\n";
  size_t pos = 0;
  while (pos < text.size()) {
    size_t end = text.find('\n', pos);
    const size_t next = end == std::string::npos ? text.size() : end + 1;
    if (end == std::string::npos) end = text.size();
    size_t len = end - pos;
    if (len > 0 && text[pos + len - 1] == '\r') len--;
    lines_.emplace_back(text, pos, len);
    pos = next;
  }
}

IniFile::Loc IniFile::find(std::string_view section, std::string_view key) const {
  Loc loc;
  loc.section_begin = std::string::npos;
  size_t i = 0;
  for (; i < lines_.size(); i++) {
    std::string_view name;
    if (section_name(lines_[i], name) && ieq(name, section)) {
      loc.section_begin = i;
      break;
    }
  }
  if (loc.section_begin == std::string::npos) return loc;
  size_t j = loc.section_begin + 1;
  for (; j < lines_.size(); j++) {
    std::string_view name, k, v;
    if (section_name(lines_[j], name)) break;
    if (loc.key_line == std::string::npos && split_key(lines_[j], k, v) && ieq(k, key)) loc.key_line = j;
  }
  loc.section_end = j;
  return loc;
}

bool IniFile::has(std::string_view section, std::string_view key) const {
  return find(section, key).key_line != std::string::npos;
}

std::string IniFile::get_string(std::string_view section, std::string_view key, std::string_view def) {
  const Loc loc = find(section, key);
  if (loc.key_line == std::string::npos) return std::string(def);
  std::string_view k, v;
  split_key(lines_[loc.key_line], k, v);
  return std::string(v);
}

int IniFile::get_int(std::string_view section, std::string_view key, int def) {
  const Loc loc = find(section, key);
  if (loc.key_line == std::string::npos) return def;
  std::string_view k, v;
  split_key(lines_[loc.key_line], k, v);
  size_t i = 0;
  bool neg = false;
  if (i < v.size() && (v[i] == '-' || v[i] == '+')) neg = v[i++] == '-';
  if (i >= v.size() || v[i] < '0' || v[i] > '9') return def;
  long n = 0;
  for (; i < v.size() && v[i] >= '0' && v[i] <= '9'; i++) {
    n = n * 10 + (v[i] - '0');
    if (n > 0x7FFFFFFF) n = 0x7FFFFFFF;
  }
  return int(neg ? -n : n);
}

void IniFile::set(std::string_view section, std::string_view key, std::string_view value) {
  const Loc loc = find(section, key);
  if (loc.key_line != std::string::npos) {
    std::string_view k, v;
    split_key(lines_[loc.key_line], k, v);
    lines_[loc.key_line] = std::string(k) + "=" + std::string(value);
  } else if (loc.section_begin != std::string::npos) {
    // after the section's last non-blank line, so a trailing blank separator stays in place
    size_t at = loc.section_end;
    while (at > loc.section_begin + 1 && trim(lines_[at - 1]).empty()) at--;
    lines_.insert(lines_.begin() + std::ptrdiff_t(at), std::string(key) + "=" + std::string(value));
  } else {
    lines_.push_back("[" + std::string(section) + "]");
    lines_.push_back(std::string(key) + "=" + std::string(value));
  }
  (void)flush();
}

void IniFile::remove(std::string_view section, std::string_view key) {
  const Loc loc = find(section, key);
  if (loc.key_line == std::string::npos) return;
  lines_.erase(lines_.begin() + std::ptrdiff_t(loc.key_line));
  (void)flush();
}

Status IniFile::flush() {
  if (path_.empty()) return Status::success();
  std::ofstream f(path_, std::ios::binary | std::ios::trunc);
  if (!f) return Status::fail("cannot write " + path_);
  for (const std::string& l : lines_) f << l << eol_;
  f.flush();
  if (!f) return Status::fail("cannot write " + path_);
  return Status::success();
}

}  // namespace tg
