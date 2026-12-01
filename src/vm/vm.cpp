#include "vm/vm.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

#include "vm/layout.h"

namespace tg {

namespace {

constexpr size_t kNpos = size_t(-1);
constexpr size_t kRunSlots = 6;  // script slots in a RANDOMRUN/SEQRUN record

std::string hex2(const char* prefix, unsigned v) {
  char buf[16];
  std::snprintf(buf, sizeof buf, "0x%02X", v);
  return std::string(prefix) + buf;
}

// Command-list scan: number of commands and the offset of command `want` (kNpos if absent).
struct ListScan {
  size_t count = 0;
  size_t off = kNpos;
  bool bad = false;
};

ListScan scan_list(const std::vector<uint8_t>& v, size_t want) {
  ListScan s;
  size_t off = 0;
  while (off < v.size()) {
    Result<uint16_t> len = cmd_length(v.data() + off, v.size() - off);
    if (!len.ok()) {
      s.bad = true;
      return s;
    }
    if (s.count == want) s.off = off;
    off += len.value();
    s.count++;
  }
  return s;
}

// Condition bits: bit0 a==b, bit1 a>b, bit2 a<b, bit3 a|b, bit4 a&b, bit5 a%b, none a!=0; bit 7
// negates. The first set bit wins. `div0` is set for a%0.
bool compare(int16_t a, int16_t b, uint8_t cmp, bool& div0) {
  bool r;
  if (cmp & 0x01) {
    r = a == b;
  } else if (cmp & 0x02) {
    r = a > b;
  } else if (cmp & 0x04) {
    r = a < b;
  } else if (cmp & 0x08) {
    r = (a | b) != 0;
  } else if (cmp & 0x10) {
    r = (a & b) != 0;
  } else if (cmp & 0x20) {
    if (b == 0) {
      div0 = true;
      return false;
    }
    r = int32_t(a) % int32_t(b) != 0;
  } else {
    r = a != 0;
  }
  return (cmp & 0x80) ? !r : r;
}

}  // namespace

struct Vm::Scope {
  Vm& vm;
  explicit Scope(Vm& v) : vm(v) {
    if (vm.nest_++ == 0) vm.steps_ = 0;
  }
  ~Scope() { vm.nest_--; }
};

struct Vm::DepthGuard {
  Vm& vm;
  explicit DepthGuard(Vm& v) : vm(v) { vm.depth_++; }
  ~DepthGuard() { vm.depth_--; }
};

Vm::Vm(DataSegment& ds, CodeProvider code) : ds_(ds), code_(std::move(code)) {
  rng_ = [this] { return uint32_t(default_rng_()); };
  clock_ = [] {
    std::tm t{};  // fixed default: nothing in core reads a real clock
    t.tm_year = 96;
    t.tm_mday = 1;
    t.tm_wday = 1;
    return t;
  };
  install(0x01, &Vm::op_call);
  install(0x10, &Vm::op_calc);
  install(0x11, &Vm::op_ifcall);
  install(0x16, &Vm::op_randomrun);
  install(0x17, &Vm::op_seqrun);
  install(0x22, &Vm::op_runlist);
  install(0x23, &Vm::op_set1306);
  install(0x25, &Vm::op_goto);
  install(0x26, &Vm::op_ifcmp);
  install(0x2B, &Vm::op_switch);
  install(0x2C, &Vm::op_stop);
  install(0x2D, &Vm::op_nop);
  install(0x2E, &Vm::op_random);
  install(0x30, &Vm::op_getdate);
  install(0x46, &Vm::op_gettime);
  install(0x48, &Vm::op_setslot);
  install(0x4C, &Vm::op_expr);
  install(0x4D, &Vm::op_if);
  install(0x4E, &Vm::op_switchx);
  install(0x4F, &Vm::op_while);
  install(0x59, &Vm::op_return);
  install(0x6A, &Vm::op_dbgline);
  install(0x8D, &Vm::op_dbgfile);
  install(0x8F, &Vm::op_nop);
}

void Vm::install(uint16_t op, Fn f) {
  handlers_[op] = [f](Vm& vm, CmdView c) { return (vm.*f)(c); };
}

void Vm::set_handler(uint16_t op, CommandHandler h) {
  if (op < handlers_.size()) handlers_[op] = std::move(h);
}

void Vm::set_builtin(uint16_t id, BuiltinHandler h) { builtins_[id] = std::move(h); }

void Vm::fatal(int code, std::string msg) { fatal_at(code, std::move(msg), cur_res_, cur_off_); }

void Vm::fatal_at(int code, std::string msg, uint16_t res, uint16_t off) {
  if (aborted_) return;
  aborted_ = true;
  error_ = FatalError{code, std::move(msg), res, off};
}

void Vm::clear_abort() {
  aborted_ = false;
  error_.reset();
  depth_ = 0;
  nest_ = 0;
  steps_ = 0;
}

std::vector<uint8_t>* Vm::resource(uint16_t res, uint16_t type) {
  uint16_t actual = 0;
  std::vector<uint8_t>* v = code_ ? code_(res, actual) : nullptr;
  if (!v) {
    fatal(0x6C, "no such resource " + std::to_string(res));
    return nullptr;
  }
  if (actual != type) {
    fatal(0x6C, "resource " + std::to_string(res) + " has type " + std::to_string(actual) +
                    ", expected " + std::to_string(type));
    return nullptr;
  }
  return v;
}

std::optional<size_t> Vm::list_count(uint16_t res) {
  std::vector<uint8_t>* v = resource(res, 12);
  if (!v) return std::nullopt;
  ListScan s = scan_list(*v, kNpos);
  if (s.bad) {
    fatal(0x73, "bad command list " + std::to_string(res));
    return std::nullopt;
  }
  return s.count;
}

void Vm::poke(size_t off, uint8_t v) {
  // The provider's buffers are writable by contract; the record lives in one of them.
  if (cur_cmd_ && off < cur_avail_) const_cast<uint8_t*>(cur_cmd_)[off] = v;
}

std::optional<int16_t> Vm::eval(const uint8_t* code, size_t len) {
  Result<int16_t> r = eval_expr(ds_, code, len, *this);
  if (r.ok()) return r.value();
  if (!aborted_) fatal(0x73, r.error().message);
  return std::nullopt;
}

// ---- running -------------------------------------------------------------------------

bool Vm::enter(uint16_t res, Span<const int16_t> args, uint16_t frame_words) {
  if (aborted_) return false;
  const uint16_t saved = ds_.frame;
  const uint16_t frame = uint16_t(saved - 2 * frame_words);
  for (size_t k = 0; k < args.size(); k++) ds_.set_word(uint16_t(frame - 2 * k), args[k]);
  ds_.frame = frame;
  bool ok = run_script(res);
  ds_.frame = saved;
  return ok;
}

bool Vm::run(uint16_t res, Span<const int16_t> args, uint16_t frame_words) {
  return enter(res, args, frame_words);
}

bool Vm::run_script(uint16_t res) {
  if (aborted_) return false;
  std::vector<uint8_t>* code = resource(res, 17);
  if (!code) return false;
  if (depth_ >= kMaxDepth) {
    fatal(0x6A, "script call depth exceeded");
    return false;
  }
  Scope scope(*this);
  DepthGuard depth(*this);
  dbg_line_ = 0;

  const uint8_t* base = code->data();
  const size_t size = code->size();
  size_t pos = 0;
  while (pos < size && !aborted_) {
    int32_t d = exec_cmd(res, uint16_t(pos), base + pos, size - pos);
    if (aborted_ || d == 0) break;
    int64_t next = int64_t(pos) + d;
    if (next == int64_t(size)) break;  // ran off the end: the script is done
    if (next < 0 || next > int64_t(size)) {
      fatal_at(0x73, "jump out of script", res, uint16_t(pos));  // the jump, not the caller
      break;
    }
    pos = size_t(next);
  }
  return !aborted_;
}

bool Vm::run_list_entry(uint16_t list_res, uint16_t n) {
  if (aborted_) return false;
  std::vector<uint8_t>* v = resource(list_res, 12);
  if (!v) return false;
  ListScan s = scan_list(*v, n);
  if (s.bad) {
    fatal(0x73, "bad command list " + std::to_string(list_res));
    return false;
  }
  if (s.off == kNpos) return false;
  if (depth_ >= kMaxDepth) {
    fatal(0x6A, "script call depth exceeded");
    return false;
  }
  Scope scope(*this);
  DepthGuard depth(*this);
  exec_cmd(list_res, uint16_t(s.off), v->data() + s.off, v->size() - s.off);
  return !aborted_;
}

int32_t Vm::exec_one(uint16_t res, const uint8_t* cmd, size_t avail) {
  Scope scope(*this);
  uint16_t off = 0;
  if (trace_ && code_) {
    uint16_t type = 0;
    std::vector<uint8_t>* v = code_(res, type);
    if (v && cmd >= v->data() && cmd < v->data() + v->size()) off = uint16_t(cmd - v->data());
  }
  return exec_cmd(res, off, cmd, avail);
}

int32_t Vm::exec_cmd(uint16_t res, uint16_t off, const uint8_t* cmd, size_t avail) {
  if (aborted_) return 0;
  struct Ctx {
    Vm& vm;
    uint16_t res, off;
    const uint8_t* cmd;
    size_t avail;
    Ctx(Vm& v, uint16_t r, uint16_t o, const uint8_t* c, size_t a)
        : vm(v), res(v.cur_res_), off(v.cur_off_), cmd(v.cur_cmd_), avail(v.cur_avail_) {
      vm.cur_res_ = r;
      vm.cur_off_ = o;
      vm.cur_cmd_ = c;
      vm.cur_avail_ = a;
    }
    ~Ctx() {
      vm.cur_res_ = res;
      vm.cur_off_ = off;
      vm.cur_cmd_ = cmd;
      vm.cur_avail_ = avail;
    }
  } ctx(*this, res, off, cmd, avail);

  if (++steps_ > kMaxSteps) {
    fatal(0x73, "script did not finish");
    return 0;
  }
  if (avail < 2) {
    fatal(0x73, "truncated command");
    return 0;
  }
  const uint16_t op = uint16_t(cmd[0] | cmd[1] << 8);
  if (trace_) trace_(res, off, op);
  if (op >= handlers_.size() || !handlers_[op]) {
    fatal(0x73, hex2("unsupported command ", op));
    return 0;
  }
  Result<uint16_t> len = cmd_length(cmd, avail);
  if (!len.ok()) {
    fatal(0x73, hex2("bad command ", op) + ": " + len.error().message);
    return 0;
  }
  int32_t d = handlers_[op](*this, CmdView{cmd, len.value()});
  return aborted_ ? 0 : d;
}

// ---- ExprHost ------------------------------------------------------------------------

int16_t Vm::call_builtin(uint16_t id, Span<int16_t> args, uint16_t) {
  auto it = builtins_.find(id);
  if (it != builtins_.end() && it->second) return it->second(*this, args);
  if (id < 0xED) {
    fatal(0x73, hex2("unsupported built-in ", id));
    return 0;
  }
  return plugin_ ? plugin_(id, args) : int16_t(0);
}

int16_t Vm::call_script(uint16_t res, Span<const int16_t> args, uint16_t frame_words) {
  const int16_t saved = ret_;
  ret_ = 0;
  enter(res, args, frame_words);
  const int16_t r = ret_;
  ret_ = saved;
  return r;
}

// The return word is written even when the VM aborted during the run (a fatal error); harmless,
// the caller only sees the value of an already-dead run, and it matches the original RTRUNMSG.
int16_t Vm::run_message(uint16_t res, Span<const int16_t> args, uint16_t frame_words) {
  ret_ = 1;
  enter(res, args, frame_words);
  return ret_;
}

// ---- flow control --------------------------------------------------------------------

int32_t Vm::op_call(CmdView c) {
  const uint16_t script = uint16_t(ds_.value(c.w(2)));
  const uint16_t saved = ds_.frame;
  const uint16_t frame = uint16_t(saved - 2 * c.b(4));
  const size_t nargs = c.b(5);
  for (size_t k = 0; k < nargs; k++) ds_.set_word(uint16_t(frame - 2 * k), ds_.value(c.w(6 + 2 * k)));
  ds_.frame = frame;
  bool ok = run_script(script);
  ds_.frame = saved;
  return ok ? int32_t(c.len) : 0;
}

int32_t Vm::op_goto(CmdView c) { return c.s(2); }

int32_t Vm::op_ifcmp(CmdView c) {
  bool div0 = false;
  bool t = compare(ds_.value(c.w(4)), ds_.value(c.w(6)), c.b(8), div0);
  if (div0) {
    fatal(0x6F, "modulo by zero in IFCMP");
    return 0;
  }
  return t ? int32_t(c.len) : c.s(2);
}

int32_t Vm::pick_target(const uint8_t* table, size_t count, int16_t value, int16_t deflt) {
  for (size_t k = 0; k < count; k++) {
    const uint8_t* e = table + 6 * k;
    if (int16_t(e[2] | e[3] << 8) == value) return int16_t(e[4] | e[5] << 8);
  }
  return deflt;
}

int32_t Vm::switch_cmd(CmdView c, int16_t value, size_t table_off, size_t deflt_off, size_t count_off) {
  const size_t table = c.w(table_off);
  const size_t count = c.b(count_off);
  if (table > cur_avail_ || cur_avail_ - table < count * 6) {
    fatal(0x73, "switch table outside the script");
    return 0;
  }
  return pick_target(c.p + table, count, value, c.s(deflt_off));
}

int32_t Vm::op_switch(CmdView c) { return switch_cmd(c, ds_.value(c.w(2)), 4, 6, 8); }

int32_t Vm::op_switchx(CmdView c) {
  auto v = eval(c.p + 10, c.len - 10);
  return v ? switch_cmd(c, *v, 4, 6, 8) : 0;
}

int32_t Vm::op_stop(CmdView) { return 0; }

int32_t Vm::op_nop(CmdView c) { return int32_t(c.len); }

int32_t Vm::op_expr(CmdView c) { return eval(c.p + 4, c.len - 4) ? int32_t(c.len) : 0; }

int32_t Vm::op_if(CmdView c) {
  auto v = eval(c.p + 6, c.len - 6);
  if (!v) return 0;
  return *v == 0 ? c.s(2) : int32_t(c.len);
}

int32_t Vm::op_while(CmdView c) { return op_if(c); }

int32_t Vm::op_return(CmdView c) {
  auto v = eval(c.p + 4, c.len - 4);
  if (v) ret_ = *v;
  return 0;
}

int32_t Vm::op_ifcall(CmdView c) {
  bool div0 = false;
  bool t = compare(ds_.value(c.w(8)), ds_.value(c.w(10)), c.b(12), div0);
  if (div0) {
    fatal(0x6F, "modulo by zero in IFCALL");
    return 0;
  }
  uint16_t target;
  if (t) {
    target = c.w(2);
  } else if (c.b(6)) {
    target = c.w(4);
  } else {
    return int32_t(c.len);
  }
  if (target == 0) return 0;
  return run_script(uint16_t(ds_.value(target))) ? int32_t(c.len) : 0;
}

// ---- RANDOMRUN / SEQRUN / RUNLIST ----------------------------------------------------

int32_t Vm::op_randomrun(CmdView c) {
  const uint8_t state = c.b(3);
  if (c.b(16) == 0) {
    const size_t n = std::min<size_t>(c.b(2), kRunSlots);
    if (n == 0) return int32_t(c.len);
    size_t pick = rng_() % n;
    if (state == pick && ++pick >= n) pick = 0;
    poke(3, uint8_t(pick));
    return run_script(uint16_t(ds_.value(c.w(4 + 2 * pick)))) ? int32_t(c.len) : 0;
  }
  const uint16_t list = uint16_t(ds_.value(c.w(4)));
  auto n = list_count(list);
  if (!n || *n == 0) return 0;
  size_t pick = rng_() % *n;
  if (state == pick && ++pick >= *n) pick = 0;
  poke(3, uint8_t(pick));
  return run_list_entry(list, uint16_t(pick)) ? int32_t(c.len) : 0;
}

int32_t Vm::op_seqrun(CmdView c) {
  uint8_t state = c.b(3);
  if (c.b(16) == 0) {
    const size_t n = std::min<size_t>(c.b(2), kRunSlots);
    if (n <= state) {
      state = 0;
      poke(3, 0);
    }
    const uint16_t script = uint16_t(ds_.value(c.w(4 + 2 * state)));
    std::vector<uint8_t>* target = resource(script, 17);
    if (!target) return 0;
    // A nested SEQRUN only lets the parent move on once the child has played all entries.
    const std::vector<uint8_t>& t = *target;
    const bool child_seq = t.size() >= 4 && uint16_t(t[0] | t[1] << 8) == 0x17;
    if (!child_seq || t[2] == t[3]) poke(3, uint8_t(state + 1));
    return run_script(script) ? int32_t(c.len) : 0;
  }
  const uint16_t list = uint16_t(ds_.value(c.w(4)));
  auto n = list_count(list);
  if (!n || *n == 0) return 0;
  uint8_t next = uint8_t(state + 1);
  if (*n <= next) next = 0;
  poke(3, next);
  return run_list_entry(list, state) ? int32_t(c.len) : 0;
}

int32_t Vm::op_runlist(CmdView c) {
  const uint16_t list = uint16_t(ds_.value(c.w(2)));
  auto n = list_count(list);
  if (!n) return 0;
  if (*n == 0) return int32_t(c.len);
  const uint16_t index_addr = ds_.ref_addr(c.w(6));
  uint16_t index = uint16_t(ds_.word(index_addr));
  if (index < *n) {
    run_list_entry(list, index);
  } else if (c.b(8)) {
    run_script(uint16_t(ds_.value(c.w(4))));
  }
  if (aborted_) return 0;
  if (c.b(9)) {
    index = uint16_t(index + 1);
    if (index >= *n) index = 0;
    ds_.set_word(index_addr, int16_t(index));
  }
  return int32_t(c.len);
}

// ---- data commands -------------------------------------------------------------------

int32_t Vm::op_calc(CmdView c) {
  const uint16_t dest = ds_.ref_addr(c.w(2));
  int32_t acc = ds_.value(c.w(2));
  const size_t n = std::min<size_t>(c.w(4), 3);
  for (size_t k = 0; k < n; k++) {
    const size_t at = 6 + 6 * k;
    int32_t v = ds_.value(c.w(at));
    if (c.b(at + 4)) v = -v;
    int64_t r;
    switch (c.b(at + 2)) {
      case 0: r = v; break;
      case 1: r = int64_t(acc) + v; break;
      case 2: r = int64_t(acc) - v; break;
      case 3: r = int64_t(acc) * v; break;
      case 4:  // rounded division: (acc + |v|/2) / v, 0 when v == 0
        r = v == 0 ? 0 : (int64_t(acc) + std::abs(v) / 2) / v;
        break;
      case 5: r = acc | v; break;
      case 6: r = acc & v; break;
      case 7:
        if (v == 0) {
          fatal(0x6F, "modulo by zero in CALC");
          return 0;
        }
        r = acc % v;
        break;
      default: r = 0; break;
    }
    acc = int16_t(r);
  }
  ds_.set_word(dest, int16_t(acc));
  return int32_t(c.len);
}

int32_t Vm::op_random(CmdView c) {
  int32_t lo = ds_.value(c.w(4)), hi = ds_.value(c.w(6));
  if (lo > hi) std::swap(lo, hi);
  const uint32_t n = uint32_t(hi - lo) + 1;
  uint32_t r = rng_() % n;
  if (n > 1 && have_last_random_ && lo + int32_t(r) == last_random_) r = (r + 1) % n;
  last_random_ = lo + int32_t(r);
  have_last_random_ = true;
  ds_.set_word(ds_.ref_addr(c.w(2)), int16_t(last_random_));
  return int32_t(c.len);
}

int32_t Vm::op_getdate(CmdView c) {
  const std::tm t = clock_();
  const int16_t v[4] = {int16_t(t.tm_wday), int16_t(t.tm_mon + 1), int16_t(t.tm_mday),
                        int16_t(t.tm_year + 1900)};
  for (size_t k = 0; k < 4; k++)
    if (c.w(2 + 2 * k) != 0) ds_.set_word(ds_.ref_addr(c.w(2 + 2 * k)), v[k]);
  return int32_t(c.len);
}

int32_t Vm::op_gettime(CmdView c) {
  const std::tm t = clock_();
  const int16_t v[4] = {int16_t(t.tm_hour), int16_t(t.tm_min), int16_t(t.tm_sec), 0};
  for (size_t k = 0; k < 4; k++)
    if (c.w(2 + 2 * k) != 0) ds_.set_word(ds_.ref_addr(c.w(2 + 2 * k)), v[k]);
  return int32_t(c.len);
}

int32_t Vm::op_set1306(CmdView c) {
  reg1306_ = c.w(2);
  return int32_t(c.len);
}

int32_t Vm::op_setslot(CmdView c) {
  if (c.w(2) < kNumSlots) slots_[c.w(2)] = c.s(4);
  return int32_t(c.len);
}

int32_t Vm::op_dbgline(CmdView c) {
  dbg_line_ = c.w(2);
  return int32_t(c.len);
}

int32_t Vm::op_dbgfile(CmdView c) {
  dbg_file_ = c.w(2);
  return int32_t(c.len);
}

}  // namespace tg
