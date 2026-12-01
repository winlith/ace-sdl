#include "vm/strings.h"

#include <algorithm>
#include <cstring>
#include <optional>

#include "res/resfile.h"
#include "services/ini.h"
#include "vm/cmd.h"
#include "vm/vm.h"

namespace tg {

// ---- SceneStrings ------------------------------------------------------------------------

void SceneStrings::reset(const ResFile& file) {
  vars_.assign(file.string_var_count(), std::string());
  pool_ = file.key_data(4);
}

void SceneStrings::restore(std::vector<std::string> vars) { vars_ = std::move(vars); }

bool SceneStrings::valid(uint16_t h) const {
  if (h == 0) return false;
  if (h & 0x8000) return size_t(h & 0x7FFF) < pool_.size();
  return size_t(h) - 1 < vars_.size();
}

bool SceneStrings::writable(uint16_t h) const {
  return h != 0 && !(h & 0x8000) && size_t(h) - 1 < vars_.size();
}

std::string SceneStrings::get(uint16_t h) const {
  if (!valid(h)) return std::string();
  if (h & 0x8000) {
    const size_t off = h & 0x7FFF;
    size_t end = off;
    while (end < pool_.size() && pool_[end] != 0) end++;
    return std::string(reinterpret_cast<const char*>(pool_.data()) + off, end - off);
  }
  return vars_[size_t(h) - 1];
}

void SceneStrings::set(uint16_t h, std::string_view s) {
  if (!writable(h)) return;
  const size_t nul = s.find('\0');
  if (nul != std::string_view::npos) s = s.substr(0, nul);
  vars_[size_t(h) - 1] = std::string(s.substr(0, kMaxChars));
}

// ---- wvsprintf ---------------------------------------------------------------------------

namespace {

std::string pad(std::string body, size_t width, bool left) {
  if (body.size() >= width) return body;
  const std::string fill(width - body.size(), ' ');
  return left ? body + fill : fill + body;
}

std::string number(unsigned long v, bool neg, int base, bool upper, size_t width, bool left, bool zero,
                   int precision) {
  static const char* kLower = "0123456789abcdef";
  static const char* kUpper = "0123456789ABCDEF";
  std::string digits;
  do {
    digits.insert(digits.begin(), (upper ? kUpper : kLower)[v % unsigned(base)]);
    v /= unsigned(base);
  } while (v != 0);
  if (precision >= 0 && digits.size() < size_t(precision)) digits.insert(0, size_t(precision) - digits.size(), '0');
  const std::string sign = neg ? "-" : "";
  if (zero && !left && precision < 0 && sign.size() + digits.size() < width)
    digits.insert(0, width - sign.size() - digits.size(), '0');
  return pad(sign + digits, width, left);
}

}  // namespace

std::string win_sprintf(std::string_view fmt, Span<const FmtArg> args) {
  std::string out;
  size_t next = 0;
  auto take = [&]() -> const FmtArg* { return next < args.size() ? &args[next++] : nullptr; };
  auto take_int = [&]() -> int16_t {
    const FmtArg* a = take();
    return a && !a->is_string ? a->i : int16_t(0);
  };

  for (size_t i = 0; i < fmt.size(); i++) {
    if (fmt[i] != '%') {
      out.push_back(fmt[i]);
      continue;
    }
    if (++i >= fmt.size()) break;
    bool left = false, zero = false;
    for (; i < fmt.size() && (fmt[i] == '-' || fmt[i] == '0'); i++) (fmt[i] == '-' ? left : zero) = true;
    size_t width = 0;
    if (i < fmt.size() && fmt[i] == '*') {
      const int16_t w = take_int();
      if (w < 0) left = true;
      width = size_t(w < 0 ? -int(w) : w);
      i++;
    } else {
      for (; i < fmt.size() && fmt[i] >= '0' && fmt[i] <= '9'; i++) width = width * 10 + size_t(fmt[i] - '0');
    }
    int precision = -1;
    if (i < fmt.size() && fmt[i] == '.') {
      precision = 0;
      for (i++; i < fmt.size() && fmt[i] >= '0' && fmt[i] <= '9'; i++) precision = precision * 10 + (fmt[i] - '0');
    }
    while (i < fmt.size() && std::strchr("lLhFN", fmt[i])) i++;
    if (i >= fmt.size()) break;

    switch (fmt[i]) {
      case 'd':
      case 'i': {
        const int16_t v = take_int();
        out += number(unsigned(v < 0 ? -int(v) : v), v < 0, 10, false, width, left, zero, precision);
        break;
      }
      case 'u': out += number(uint16_t(take_int()), false, 10, false, width, left, zero, precision); break;
      case 'x': out += number(uint16_t(take_int()), false, 16, false, width, left, zero, precision); break;
      case 'X': out += number(uint16_t(take_int()), false, 16, true, width, left, zero, precision); break;
      case 'c': out += pad(std::string(1, char(take_int())), width, left); break;
      case 's': {
        const FmtArg* a = take();
        std::string s = a && a->is_string ? a->s : std::string();
        if (precision >= 0 && s.size() > size_t(precision)) s.resize(size_t(precision));
        out += pad(s, width, left);
        break;
      }
      case '%': out.push_back('%'); break;
      default: out.push_back(fmt[i]); break;
    }
  }
  const size_t nul = out.find('\0');
  if (nul != std::string::npos) out.resize(nul);
  return out;
}

// ---- commands ----------------------------------------------------------------------------

// lstrcmp: lexical, with a lowercase letter sorting before its uppercase twin.
int lstrcmp_sign(const std::string& a, const std::string& b, bool ignore_case) {
  const size_t n = a.size() < b.size() ? a.size() : b.size();
  auto low = [](unsigned char c) { return (c >= 'A' && c <= 'Z') ? c + 32 : int(c); };
  int tie = 0;
  for (size_t i = 0; i < n; i++) {
    const unsigned char x = a[i], y = b[i];
    if (low(x) != low(y)) return low(x) < low(y) ? -1 : 1;
    if (tie == 0 && x != y) tie = x > y ? 1 : -1;  // uppercase (smaller code) sorts after
  }
  if (a.size() != b.size()) return a.size() < b.size() ? -1 : 1;
  return ignore_case ? 0 : -tie;
}

namespace {

constexpr const char* kDefaultSection = "Ace Ventura";  // RESGETTITLE is empty in every shipped file
constexpr size_t kCopyChars = 126;                       // lstrcpyn(dst, src, 127)
constexpr size_t kProfileChars = 254;                    // GetPrivateProfileString into 255 bytes

std::string cut(std::string s, size_t n) {
  if (s.size() > n) s.resize(n);
  return s;
}

// Section name of PROFILE*/PROFILEFLUSH (field "file"): 0 = default, else a string handle.
std::optional<std::string> section_of(const SceneStrings& st, uint16_t handle) {
  if (handle == 0) return std::string(kDefaultSection);
  if (!st.valid(handle)) return std::nullopt;
  return st.get(handle);
}

// Each character plus the key's first character, as two digit-offset characters.
std::string profile_encode(const std::string& s, uint8_t key) {
  std::string out;
  for (unsigned char c : s) {
    const uint8_t b = uint8_t(c + key);
    out.push_back(char((b & 0xF) + '0'));
    out.push_back(char(int8_t(b) >> 4) + '0');  // arithmetic shift, like the original `sar`
  }
  return out;
}

std::string profile_decode(const std::string& s, uint8_t key) {
  std::string out;
  for (size_t i = 0; i < s.size(); i += 2) {
    const uint8_t lo = uint8_t(s[i] - 0x30);
    const uint8_t hi = uint8_t((i + 1 < s.size() ? s[i + 1] : 0) << 4);
    out.push_back(char(uint8_t((lo | hi) - key)));
  }
  return out;
}

// Escape \ " tab CR LF for storing in an INI file.
std::string profile_escape(const std::string& s) {
  std::string out;
  for (char c : s) {
    switch (c) {
      case '\\': out += "\\\\"; break;
      case '\t': out += "\\t"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '"': out += "\\\""; break;
      default: out.push_back(c);
    }
  }
  return out;
}

// Unescaping: n r t " become the control character, any other escaped character is
// lower-cased (and a trailing backslash ends the string).
std::string profile_unescape(const std::string& s) {
  std::string out;
  for (size_t i = 0; i < s.size(); i++) {
    if (s[i] != '\\') {
      out.push_back(s[i]);
      continue;
    }
    if (++i >= s.size()) break;
    const char c = (s[i] >= 'A' && s[i] <= 'Z') ? char(s[i] + 32) : s[i];
    switch (c) {
      case 'n': out.push_back('\n'); break;
      case 'r': out.push_back('\r'); break;
      case 't': out.push_back('\t'); break;
      default: out.push_back(c);
    }
  }
  return out;
}

int32_t op_sprintf(SceneStrings& st, Vm& vm, CmdView c) {
  const uint16_t dest = c.w(2), fmt = c.w(4);
  if ((c.b(3) & 0x80) != 0 || !st.valid(dest) || !st.valid(fmt)) return int32_t(c.len);
  const uint16_t count = c.w(6);
  if (count == 0) {
    st.set(dest, cut(st.get(fmt), kCopyChars));
    return int32_t(c.len);
  }
  std::vector<FmtArg> args;
  for (size_t k = 0; k < count && k < 6; k++) {
    const size_t at = 8 + 4 * k;
    const uint16_t w = c.w(at);
    if (c.b(at + 2) == 0) {
      // an invalid string handle prints as "<NULL>"
      args.push_back({true, 0, st.valid(w) ? st.get(w) : std::string("<NULL>")});
    } else {
      args.push_back({false, vm.ds().value(w), {}});
    }
  }
  st.set(dest, cut(win_sprintf(st.get(fmt), Span<const FmtArg>(args)), kCopyChars));
  return int32_t(c.len);
}

// dest = lstrcmp(a, b) (the pascal call pushes a first); null strings skip it.
int32_t op_strcmp(SceneStrings& st, Vm& vm, CmdView c, bool ignore_case) {
  const uint16_t a = c.w(4), b = c.w(6);
  if (st.valid(a) && st.valid(b))
    vm.ds().set_word(vm.ds().ref_addr(c.w(2)), int16_t(lstrcmp_sign(st.get(a), st.get(b), ignore_case)));
  return int32_t(c.len);
}

// PROFILEGET. The "file" field is really the INI section name;
// the file itself is always 7THLEVEL.INI. Section byte != 0 obfuscates the value with the
// first character of the key.
int32_t op_profileget(SceneStrings& st, IniFile& ini, Vm& vm, CmdView c) {
  const auto section = section_of(st, c.w(6));
  const uint16_t key_h = c.w(4);
  if (!section || !st.valid(key_h)) return int32_t(c.len);
  const std::string key = st.get(key_h);
  const uint8_t key0 = key.empty() ? uint8_t(0) : uint8_t(key[0]);
  const bool obfuscated = c.b(8) != 0;
  std::string value = cut(ini.get_string(*section, key, ""), kProfileChars);
  if (c.b(9) == 0) {
    if (!value.empty()) {
      if (obfuscated) value = profile_decode(value, key0);
      vm.ds().set_word(vm.ds().ref_addr(c.w(2)), profile_atoi(value));
    }
  } else {
    const uint16_t dest = c.w(2);
    if ((c.b(3) & 0x80) == 0 && st.valid(dest) && !value.empty()) {
      value = profile_unescape(value);
      if (obfuscated) value = profile_decode(value, key0);
      st.set(dest, cut(value, kCopyChars));
    }
  }
  return int32_t(c.len);
}

// PROFILESET. In integer mode the value field is a variable
// (global or local), not a constant operand.
int32_t op_profileset(SceneStrings& st, IniFile& ini, Vm& vm, CmdView c) {
  const auto section = section_of(st, c.w(6));
  const uint16_t key_h = c.w(4);
  if (!section || !st.valid(key_h)) return int32_t(c.len);
  const std::string key = st.get(key_h);
  const uint8_t key0 = key.empty() ? uint8_t(0) : uint8_t(key[0]);
  const bool obfuscated = c.b(8) != 0;
  if (c.b(9) == 0) {
    std::string text = std::to_string(vm.ds().word(vm.ds().ref_addr(c.w(2))));
    if (obfuscated) text = profile_encode(text, key0);
    ini.set(*section, key, text);
  } else {
    const uint16_t src = c.w(2);
    if (!st.valid(src)) return int32_t(c.len);
    std::string text = profile_escape(st.get(src));
    if (obfuscated) text = profile_encode(cut(text, kCopyChars), key0);
    if (text.find_first_not_of(' ') == std::string::npos)
      ini.remove(*section, key);
    else
      ini.set(*section, key, text);
  }
  return int32_t(c.len);
}

}  // namespace

void install_string_commands(Vm& vm, SceneStrings& strings, IniFile& ini) {
  vm.set_handler(0x38, [&strings](Vm& v, CmdView c) { return op_sprintf(strings, v, c); });
  vm.set_handler(0x39, [&strings](Vm& v, CmdView c) { return op_strcmp(strings, v, c, false); });
  vm.set_handler(0x3A, [&strings](Vm& v, CmdView c) { return op_strcmp(strings, v, c, true); });
  vm.set_handler(0x3B, [&strings, &ini](Vm& v, CmdView c) { return op_profileget(strings, ini, v, c); });
  vm.set_handler(0x3C, [&strings, &ini](Vm& v, CmdView c) { return op_profileset(strings, ini, v, c); });
  // WritePrivateProfileString(NULL, NULL, NULL, file) flushes the cache; every
  // IniFile::set already wrote through.
  vm.set_handler(0x43, [&strings, &ini](Vm&, CmdView c) {
    if (section_of(strings, c.w(2))) (void)ini.flush();
    return int32_t(c.len);
  });
  // _DEBUGSTR only prints when the INI's Debug flag is set; nothing to do beyond the trace.
  vm.set_handler(0x1B, [](Vm&, CmdView c) { return int32_t(c.len); });
}

}  // namespace tg
