// The script VM: command-stream run loop, flow control, calls and the data commands.
// Commands that need engine services (sprites,
// audio, timers, ...) are installed by the runtime through set_handler(); the VM itself only
// knows the commands that touch nothing but the data segment.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <ctime>
#include <functional>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "core/span.h"
#include "vm/cmd.h"
#include "vm/data_segment.h"
#include "vm/expr.h"

namespace tg {

class Vm;

// Code resource `index`; `type` receives its resource type. nullptr = no such resource.
// The buffer is writable (RANDOMRUN/SEQRUN keep their state in it) and must stay valid while
// the resource is loaded.
using CodeProvider = std::function<std::vector<uint8_t>*(uint16_t index, uint16_t& type)>;
// Returns the signed byte distance to the next command (0 = stop the script).
using CommandHandler = std::function<int32_t(Vm&, CmdView)>;
using BuiltinHandler = std::function<int16_t(Vm&, Span<int16_t> args)>;
using PluginCaller = std::function<int16_t(uint16_t fid, Span<int16_t> args)>;

struct FatalError {
  int code;
  std::string message;
  uint16_t res;  // resource and command offset executing when the error was raised
  uint16_t off;
};

class Vm : public ExprHost {
 public:
  static constexpr uint16_t kMaxDepth = 29;
  static constexpr uint32_t kMaxSteps = 5000000;  // commands per top-level run
  static constexpr size_t kNumSlots = 34;

  Vm(DataSegment& ds, CodeProvider code);

  // Runs a type-17 script. `args` become the callee's l0.. in a frame `frame_words` locals
  // below the current one. Returns false if the VM is (or became) aborted.
  bool run(uint16_t res, Span<const int16_t> args = {}, uint16_t frame_words = 0);
  // Runs the n-th command of a type-12 command list (its jump distance is ignored).
  // False when aborted or when the list has no such entry.
  bool run_list_entry(uint16_t list_res, uint16_t n);
  // Executes one command record found in resource `res`; returns the jump distance (0 = stop).
  int32_t exec_one(uint16_t res, const uint8_t* cmd, size_t avail);

  void set_handler(uint16_t op, CommandHandler h);
  void set_builtin(uint16_t id, BuiltinHandler h);
  void set_plugin_caller(PluginCaller f) { plugin_ = std::move(f); }
  void set_trace(std::function<void(uint16_t res, uint16_t off, uint16_t op)> t) { trace_ = std::move(t); }
  void set_rng(std::function<uint32_t()> r) { rng_ = std::move(r); }
  void set_clock(std::function<std::tm()> c) { clock_ = std::move(c); }
  uint32_t random() { return rng_(); }  // the injected generator (built-in random())

  // ExprHost
  int16_t call_builtin(uint16_t id, Span<int16_t> args, uint16_t frame_words) override;
  int16_t call_script(uint16_t res, Span<const int16_t> args, uint16_t frame_words) override;
  // RTRUNMSG: the return word is set to 1, the script runs like a CALL and the word
  // is returned without restoring the previous value (a RETURN in the callee overwrites it).
  int16_t run_message(uint16_t res, Span<const int16_t> args, uint16_t frame_words);
  void fatal(int code, std::string msg) override;
  // The same with an explicit location, for errors raised outside the command that caused them.
  void fatal_at(int code, std::string msg, uint16_t res, uint16_t off);
  // Unwinds every running script like a fatal error, but records none (the player quit).
  void stop_all() { aborted_ = true; }
  bool aborted() const override { return aborted_; }
  bool running() const { return depth_ > 0; }  // a script or list entry is executing

  const std::optional<FatalError>& error() const { return error_; }
  void clear_abort();  // also forgets the error and resets the depth counters

  int16_t return_value() const { return ret_; }
  DataSegment& ds() { return ds_; }
  uint16_t current_res() const { return cur_res_; }
  uint16_t current_off() const { return cur_off_; }

  // State written by the "stored only" commands.
  uint16_t reg1306() const { return reg1306_; }  // the pause script's operand word
  void set_reg1306(uint16_t w) { reg1306_ = w; }
  uint16_t debug_line() const { return dbg_line_; }
  uint16_t debug_file() const { return dbg_file_; }
  int16_t slot(size_t i) const { return i < kNumSlots ? slots_[i] : int16_t(0); }
  void clear_slots() { slots_.fill(0); }

 private:
  using Fn = int32_t (Vm::*)(CmdView);
  struct Scope;
  struct DepthGuard;

  void install(uint16_t op, Fn f);
  bool enter(uint16_t res, Span<const int16_t> args, uint16_t frame_words);
  bool run_script(uint16_t res);
  int32_t exec_cmd(uint16_t res, uint16_t off, const uint8_t* cmd, size_t avail);
  std::optional<int16_t> eval(const uint8_t* code, size_t len);
  std::vector<uint8_t>* resource(uint16_t res, uint16_t type);
  // Count of commands in a type-12 list (nullopt after a fatal error).
  std::optional<size_t> list_count(uint16_t res);
  void poke(size_t off, uint8_t v);  // writes into the executing command's record
  int32_t pick_target(const uint8_t* table, size_t count, int16_t value, int16_t deflt);
  int32_t switch_cmd(CmdView c, int16_t value, size_t table_off, size_t deflt_off, size_t count_off);

  int32_t op_call(CmdView c);
  int32_t op_goto(CmdView c);
  int32_t op_ifcmp(CmdView c);
  int32_t op_switch(CmdView c);
  int32_t op_switchx(CmdView c);
  int32_t op_stop(CmdView c);
  int32_t op_nop(CmdView c);
  int32_t op_expr(CmdView c);
  int32_t op_if(CmdView c);
  int32_t op_while(CmdView c);
  int32_t op_return(CmdView c);
  int32_t op_calc(CmdView c);
  int32_t op_ifcall(CmdView c);
  int32_t op_randomrun(CmdView c);
  int32_t op_seqrun(CmdView c);
  int32_t op_runlist(CmdView c);
  int32_t op_set1306(CmdView c);
  int32_t op_setslot(CmdView c);
  int32_t op_dbgline(CmdView c);
  int32_t op_dbgfile(CmdView c);
  int32_t op_random(CmdView c);
  int32_t op_getdate(CmdView c);
  int32_t op_gettime(CmdView c);

  DataSegment& ds_;
  CodeProvider code_;
  std::array<CommandHandler, 256> handlers_;
  std::map<uint16_t, BuiltinHandler> builtins_;
  PluginCaller plugin_;
  std::function<void(uint16_t, uint16_t, uint16_t)> trace_;
  std::function<uint32_t()> rng_;
  std::function<std::tm()> clock_;
  std::mt19937 default_rng_{1};

  bool aborted_ = false;
  std::optional<FatalError> error_;
  uint16_t depth_ = 0;
  uint32_t nest_ = 0;   // entries into the VM from outside or from handlers (resets steps_)
  uint32_t steps_ = 0;
  int16_t ret_ = 0;

  uint16_t cur_res_ = 0;
  uint16_t cur_off_ = 0;
  const uint8_t* cur_cmd_ = nullptr;
  size_t cur_avail_ = 0;

  bool have_last_random_ = false;
  int32_t last_random_ = 0;
  uint16_t reg1306_ = 0;
  uint16_t dbg_line_ = 0;
  uint16_t dbg_file_ = 0;
  std::array<int16_t, kNumSlots> slots_{};
};

}  // namespace tg
