// fileio.r16, "File Access PlugIn". The original works on MMSYSTEM
// HMMIO handles; here a handle is a small positive integer for a std::FILE* (scripts only test
// it for 0 and pass it back). Script paths are Windows paths; PathMap turns them into host paths
// under the save directory, with the game's own files readable from the data directory.
#pragma once

#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <vector>

#include "core/span.h"
#include "services/plugins.h"

namespace tg {

// The open HMMIOs. They belong to the process, not to a plugin instance, so they stay open across
// scenes; dynalloc's DYNREADFILE/DYNWRITEFILE use them too.
class FileTable {
 public:
  static constexpr size_t kMaxFiles = 64;  // past this mmioOpen "fails"
  FileTable() = default;
  FileTable(const FileTable&) = delete;
  FileTable& operator=(const FileTable&) = delete;
  ~FileTable() { close_all(); }

  // Takes ownership; 0 when the table is full (the file is closed then).
  int16_t add(std::FILE* f, bool can_read, bool can_write);
  bool close(int16_t h);  // mmioClose; false for an unknown handle
  void close_all();
  bool valid(int16_t h) const { return entry(h) != nullptr; }
  size_t open_count() const;
  // mmioRead / mmioWrite: bytes moved, or -1 (unknown handle, wrong access, I/O error).
  long read(int16_t h, void* dst, size_t n);
  long write(int16_t h, const void* src, size_t n);
  // mmioSeek with SEEK_SET/CUR/END: the new position, or -1. A good seek ends before_start.
  long seek(int16_t h, long off, int origin);
  // mmioSeek with SEEK_END as Windows 3.1 mmio does it: `back` bytes before the end. Past the
  // start it fails (-1), the position is kept and the handle reads and writes nothing until the
  // next seek.
  long seek_back(int16_t h, uint16_t back);
  // The file size; the position and the before-start state are kept. -1 for an unknown handle.
  long length(int16_t h);

 private:
  struct Entry {
    std::FILE* f = nullptr;
    bool can_read = false, can_write = false;
    int last = 0;  // 1 read, 2 write: C streams need a seek between the two
    bool before_start = false;  // a seek_back went past the start
  };
  Entry* entry(int16_t h);
  const Entry* entry(int16_t h) const;
  std::vector<Entry> files_;  // handle h = index + 1
};

// Script (Windows) paths to host paths. The module directory, RTGETMODULEPATH + "\", is the
// virtual kModuleDir; it and relative names are the "module" area: save_dir, over the read-only
// data_dir for the game's walk grids (*.dat, the only game files scripts open). The original's
// install dir also collects what the game writes (acegame.sav, tmp.zzz, save\*.sv7); a copy of
// those in the data dir is never used, so an empty save_dir is a fresh game. Other drives map
// to save_dir/<letter>/..., a rooted path without a drive to save_dir/c/.... '/' counts as '\';
// "." and ".." are resolved and never leave the area.
// Existing names are matched case-insensitively, one component at a time.
class PathMap {
 public:
  static constexpr const char* kModuleDir = "C:\\ACE\\";
  PathMap(std::string save_dir, std::string data_dir);

  struct Host {
    std::string save;  // where the file is or would be written; "" when there is no save dir
    std::string data;  // the game's copy (module area only), "" when there is none to look at
    bool area_root = false;  // the path names the area's root directory itself
  };
  Host map(const std::string& win) const;
  // The save-area directory of a script path, created if missing (drive roots included). False
  // when there is no save dir.
  bool ensure_save_root(const std::string& win) const;
  const std::string& save_dir() const { return save_; }
  static bool game_file(const std::string& name);  // read from the data dir: *.dat

 private:
  struct Split {
    bool module = true;
    std::vector<std::string> parts;  // below the area's root
    std::string root;                // "" for the module area, else "c", "d", ...
  };
  Split split(const std::string& win) const;
  std::string save_;
  std::string data_;
};

class FileIo : public Plugin {
 public:
  FileIo(PluginContext& ctx, FileTable& files);
  bool call(const std::string& name, Span<int16_t> args, int16_t& result) override;
  // RtLibInit: a new instance with no find block. The data path is
  // module data and stays while the library is loaded.
  void init() override { find_.reset(); }

  const std::string& data_path() const { return data_path_; }

 private:
  // Open a full script path with FILEOPEN's flag rules.
  int16_t open(const std::string& name, uint16_t flags);
  int16_t write_failed(const std::string& path);
  bool write_failed_traced_ = false;
  bool exists(const PathMap::Host& h) const;
  std::optional<std::string> get_string(uint16_t handle) const;  // RTGETSTRING; null = nullopt
  bool variable(uint16_t handle) const;                          // RTGETVARIABLESTRING != NULL
  std::vector<char> buffer(uint16_t handle) const;  // the 128-byte string buffer
  void store(uint16_t handle, const std::vector<char>& buf);

  int16_t get_items(int16_t h, uint16_t var, uint16_t n, int size);
  int16_t put_items(int16_t h, uint16_t var, uint16_t n, int size);
  int16_t find_first(uint16_t pattern, uint16_t out, bool default_path);
  int16_t find_next(uint16_t out);
  bool dir_create(const std::string& path);
  bool dir_remove(const std::string& path);
  int16_t temp_dir(uint16_t out);

  PluginContext& ctx_;
  FileTable& files_;
  PathMap paths_;
  std::string data_path_;  // "" = use the default path
  struct Find {
    std::vector<std::string> names;
    size_t next = 0;
  };
  std::optional<Find> find_;  // the instance's find block (+2)
};

}  // namespace tg
