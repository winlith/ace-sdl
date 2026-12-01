// Script strings, wvsprintf emulation, the string/INI commands
// and the core built-in functions that need nothing but the data segment.
#pragma once

#include <cstdint>
#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

#include "core/span.h"

namespace tg {

class ResFile;
class Vm;
class IniFile;

// The string variables of the current scene plus its constant pool. A string handle is
// 0 = none, bit 15 set = byte offset into the constant pool (key 4), otherwise $handle
// (1-based). Variables are 128-byte buffers in the original: writes keep 127 characters.
class SceneStrings {
 public:
  static constexpr size_t kMaxChars = 127;

  // Variable count from the file header, constants from key 4, all variables empty.
  void reset(const ResFile& file);
  void restore(std::vector<std::string> vars);

  // True when the handle names a string (the original returns NULL otherwise).
  bool valid(uint16_t handle) const;
  // True when the handle names a writable string variable.
  bool writable(uint16_t handle) const;
  std::string get(uint16_t handle) const;
  // Constant, null and out-of-range handles are ignored.
  void set(uint16_t handle, std::string_view s);
  std::vector<std::string>& vars() { return vars_; }

 private:
  std::vector<std::string> vars_;
  std::vector<uint8_t> pool_;
};

struct FmtArg {
  bool is_string;
  int16_t i;
  std::string s;
};

// wvsprintf with the engine's 16-bit arguments: %d %i %u %x %X %c %s %%, flags '-' and '0',
// width, optional precision and an ignored 'l'. Missing or mismatched arguments read as 0/"".
std::string win_sprintf(std::string_view fmt, Span<const FmtArg> args);
inline std::string win_sprintf(std::string_view fmt, std::initializer_list<FmtArg> args) {
  return win_sprintf(fmt, Span<const FmtArg>(args.begin(), args.size()));
}

// lstrcmp / lstrcmpi as -1, 0, 1: lexical, a lowercase letter sorts before its uppercase twin.
int lstrcmp_sign(const std::string& a, const std::string& b, bool ignore_case);

// SPRINTF, STRCMP(I), PROFILEGET/SET/FLUSH and DEBUGSTR. `strings` and `ini` must outlive the VM.
void install_string_commands(Vm& vm, SceneStrings& strings, IniFile& ini);
// random, getangle, strcmp(i), cos, sin, abs, strlen, strstr, strchar, strsetchar, atoi,
// distance, sqrt, min, max, freemem, winver.
void install_core_builtins(Vm& vm, SceneStrings& strings);

}  // namespace tg
