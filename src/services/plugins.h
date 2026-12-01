// Script plugins: the .r16 libraries a scene names in key
// 10, the functions of keys 11/12 (built-in id 0xED + k) and native versions of the libraries.
// ace1util, dynalloc, fileio (services/fileio.h) and pathfind (services/pathfind.h) are emulated;
// other libraries' functions return 0 and are traced.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "core/span.h"

namespace tg {

class DataSegment;
class FileTable;
class ResFile;
class Runtime;
class SceneStrings;

// What a plugin may touch: script variables through DS addresses (RTGETVARPTR), and the runtime.
// The trace hook receives "svc <name> <args...>" for every stubbed call.
struct PluginContext {
  DataSegment& ds;
  Runtime* rt = nullptr;
  std::function<void(std::string_view)> trace;
  SceneStrings* strings = nullptr;  // RTGETSTRING / RTGETVARIABLESTRING; null: no strings
  // fileio's module directory: written files go to save_dir (empty: nothing can be written),
  // the game's own files are read from data_dir when save_dir has no copy.
  std::string save_dir;
  std::string data_dir;
  // RTRUNMSG: runs script `script` with `args` as its l0.. in a frame 0x20 locals below the
  // caller's; returns the script's RETURN value, 1 if it has none. Null: no runtime (treat as 1).
  std::function<int16_t(uint16_t script, Span<const int16_t> args)> run_msg;
  // True once the VM is aborted (fatal error or quit). Null: never aborted.
  std::function<bool()> aborted;
};

// A loaded library. `call` gets the upper-case export name; false = no such export.
class Plugin {
 public:
  virtual ~Plugin() = default;
  virtual bool call(const std::string& name, Span<int16_t> args, int16_t& result) = 0;
  virtual void init() {}  // RtLibInit: a new instance (the library itself may stay loaded)
};

// ACE1UTIL.R16: the walk tables and the three path arrays, as the words of the
// library's data block from 0x24 to 0x4CC. Like the original nothing is range-checked within that
// region, so an index past one table reaches the next one; outside it reads 0 and writes nothing.
class Ace1Util : public Plugin {
 public:
  static constexpr uint16_t kIncX = 0x024, kIncY = 0x084, kDelay = 0x0E4, kWalkQ = 0x144,
                            kBegCel = 0x1A4, kEndCel = 0x204, kPathX = 0x264, kPathY = 0x32C,
                            kPathDir = 0x3F4, kWalkNdx = 0x4BC, kEnd = 0x4CC;
  Ace1Util();
  bool call(const std::string& name, Span<int16_t> args, int16_t& result) override;
  void init() override;  // refills the walk tables
  int16_t get(uint16_t table, int16_t i) const;
  void set(uint16_t table, int16_t i, int16_t v);

 private:
  std::array<int16_t, (kEnd - kIncX) / 2> words_{};
};

// DYNALLOC.R16. A buffer is a 64 KiB segment whose first `size` bytes were
// allocated; offsets wrap at 16 bits as near pointers do. A slot is in use while its size word is
// non-zero.
class DynAlloc : public Plugin {
 public:
  static constexpr size_t kMaxBuffers = 256;  // WINMALLOC failing, for runaway scripts
  // `files`: fileio's handles for DYNREADFILE/DYNWRITEFILE (null: every file call fails).
  explicit DynAlloc(PluginContext& ctx, FileTable* files = nullptr) : ctx_(ctx), files_(files) {}
  bool call(const std::string& name, Span<int16_t> args, int16_t& result) override;
  void init() override { slots_.clear(); }  // a new instance has an empty table

  int16_t alloc(uint16_t size);
  void free(int16_t h);
  void free_system() { slots_.clear(); }
  // Accessors: `var` is the DS address of the first variable, `n` the count.
  void get_byte(int16_t h, uint16_t off, uint16_t var, uint16_t n);
  void get_short(int16_t h, uint16_t idx, uint16_t var, uint16_t n);
  void get_long(int16_t h, uint16_t idx, uint16_t var, uint16_t n);
  void put_byte(int16_t h, uint16_t off, uint16_t var, uint16_t n);
  void put_short(int16_t h, uint16_t idx, uint16_t var, uint16_t n);  // the original bug, kept
  void put_long(int16_t h, uint16_t idx, uint16_t var, uint16_t n);
  // DYNREADFILE / DYNWRITEFILE: mmioRead/mmioWrite of `count` bytes at byte
  // `off` of buffer h; 0 if the slot is empty, else the low word of the mmio result.
  int16_t read_file(int16_t hfile, int16_t h, uint16_t off, uint16_t count);
  int16_t write_file(int16_t hfile, int16_t h, uint16_t off, uint16_t count);
  // Byte `off` of buffer h, nullptr if the slot is empty.
  const uint8_t* data(int16_t h) const;

 private:
  struct Slot {
    uint16_t size = 0;
    std::vector<uint8_t> mem;  // 65536 bytes while in use
  };
  Slot* slot(int16_t h);

  PluginContext& ctx_;
  FileTable* files_;
  std::vector<Slot> slots_;
};

// pathfind / anything unknown: every export returns 0 and is traced.
class StubPlugin : public Plugin {
 public:
  explicit StubPlugin(PluginContext& ctx) : ctx_(ctx) {}
  bool call(const std::string& name, Span<int16_t> args, int16_t& result) override;

 private:
  PluginContext& ctx_;
};

class PluginRegistry {
 public:
  static constexpr uint16_t kFirstId = 0xED;

  explicit PluginRegistry(PluginContext ctx);
  ~PluginRegistry();
  PluginRegistry(const PluginRegistry&) = delete;
  PluginRegistry& operator=(const PluginRegistry&) = delete;

  // Loading the libraries for a new scene. A library the previous scene also used stays
  // loaded (the old scene's FreeLibrary runs after the new LoadLibrary), so its module state is
  // kept and only RtLibInit runs again; the others are dropped.
  void load_scene(const ResFile& file);
  // Built-in id 0xED + k: the k-th function of key 11. An id past the table returns 0 (traced).
  int16_t call(uint16_t fid, Span<int16_t> args);

  // The optional RTLIBINFO callbacks (service, activate, pause,
  // scene notify). None of the four Ace libraries sets them, so these do nothing.
  void service() {}
  void activate(bool) {}
  void pause(bool) {}
  void scene_notify(int, std::string_view) {}

  Plugin* library(const std::string& name);  // lower-case name, nullptr if not loaded
  size_t function_count() const { return funcs_.size(); }
  FileTable& files() { return *files_; }
  PluginContext& context() { return ctx_; }
  const std::string& function_name(size_t k) const { return funcs_[k].name; }

 private:
  struct Library {
    std::string name;
    std::unique_ptr<Plugin> impl;
  };
  struct Function {
    std::string name;  // upper case, as GetProcAddress matches it
    Plugin* lib = nullptr;
  };

  std::unique_ptr<Plugin> make(const std::string& name);

  PluginContext ctx_;
  std::unique_ptr<FileTable> files_;  // before libs_: the libraries use it
  std::vector<Library> libs_;
  std::vector<Function> funcs_;
};

}  // namespace tg
