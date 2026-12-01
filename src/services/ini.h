// Emulation of a Windows private-profile (.INI) file: GetPrivateProfileString/Int and
// WritePrivateProfileString semantics (case-insensitive sections and keys, unknown lines kept,
// the file rewritten on every change). The path is chosen by the caller; an empty path keeps
// the profile in memory only.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/result.h"

namespace tg {

class IniFile {
 public:
  explicit IniFile(std::string path);

  // GetPrivateProfileInt: optional sign and leading digits, otherwise `def`.
  int get_int(std::string_view section, std::string_view key, int def);
  // GetPrivateProfileString: value with surrounding blanks removed, `def` when absent.
  std::string get_string(std::string_view section, std::string_view key, std::string_view def);
  bool has(std::string_view section, std::string_view key) const;
  // WritePrivateProfileString; writes the file immediately.
  void set(std::string_view section, std::string_view key, std::string_view value);
  // WritePrivateProfileString with a NULL value: deletes the key.
  void remove(std::string_view section, std::string_view key);
  // Writes the file; fails when the path cannot be written.
  Status flush();

  const std::string& path() const { return path_; }

 private:
  struct Loc {
    size_t section_begin = 0;  // index of the "[section]" line, npos when absent
    size_t section_end = 0;    // index one past the section's last line
    size_t key_line = std::string::npos;
  };
  Loc find(std::string_view section, std::string_view key) const;

  std::string path_;
  std::string eol_ = "\r\n";
  std::vector<std::string> lines_;
};

// C-style atoi on 16-bit ints (spaces/tabs, optional sign, digits), as the engine's script
// functions use it.
int16_t profile_atoi(std::string_view s);

}  // namespace tg
