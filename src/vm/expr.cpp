#include "vm/expr.h"

#include <vector>

namespace tg {

namespace {

constexpr uint16_t kMaxStackWords = 512;  // safety cap only; not derived from the original

uint16_t slot_addr(uint16_t index) { return uint16_t(DataSegment::kStackBase + 2 * index); }

// RAII: ds.sp is restored to its entry value on every exit path.
struct SpGuard {
  DataSegment& ds;
  uint16_t base;
  explicit SpGuard(DataSegment& d) : ds(d), base(d.sp) {}
  ~SpGuard() { ds.sp = base; }
};

}  // namespace

Result<int16_t> eval_expr(DataSegment& ds, const uint8_t* code, size_t len, ExprHost& host) {
  SpGuard guard(ds);
  const uint16_t base = guard.base;
  size_t pc = 0;

  auto overrun = [] { return Error{"expression overrun"}; };
  auto have = [&](size_t n) { return pc <= len && len - pc >= n; };
  auto depth = [&]() { return size_t(ds.sp) - base; };
  auto need = [&](size_t n) { return depth() >= n; };
  auto push = [&](int16_t v) {
    if (ds.sp >= kMaxStackWords) return false;
    ds.set_word(slot_addr(ds.sp), v);
    ds.sp++;
    return true;
  };
  auto top = [&](size_t i = 0) { return ds.word(slot_addr(uint16_t(ds.sp - 1 - i))); };
  auto set_top = [&](int16_t v, size_t i = 0) { ds.set_word(slot_addr(uint16_t(ds.sp - 1 - i)), v); };
  auto underflow = [] { return Error{"expression stack underflow"}; };
  auto overflow = [] { return Error{"expression stack overflow"}; };
  auto rd16 = [&]() {
    uint16_t v = uint16_t(code[pc] | code[pc + 1] << 8);
    pc += 2;
    return v;
  };

  for (;;) {
    if (!have(1)) return overrun();
    const uint8_t op = code[pc++];
    switch (op) {
      case 0x00: {
        if (depth() == 0) return Error{"expression produced no value"};
        return Result<int16_t>::ok(ds.word(slot_addr(base)));
      }
      case 0x01:
        if (!have(2)) return overrun();
        if (!push(int16_t(rd16()))) return overflow();
        break;
      case 0x02:
        if (!have(2)) return overrun();
        if (!push(ds.word(ds.ref_addr(rd16())))) return overflow();
        break;
      case 0x04:
        if (!have(2)) return overrun();
        if (!push(int16_t(ds.ref_addr(rd16())))) return overflow();
        break;
      case 0x03:  // INDEX
      case 0x06:  // INDEXA
      {
        if (!need(2)) return underflow();
        uint16_t addr = uint16_t(uint16_t(top(1)) + 2 * uint16_t(top(0)));
        ds.sp--;
        set_top(op == 0x03 ? ds.word(addr) : int16_t(addr));
        break;
      }
      case 0x05:
        if (!need(1)) return underflow();
        set_top(ds.word(uint16_t(top())));
        break;
      case 0x08: {
        if (!need(2)) return underflow();
        int16_t v = top(0);
        ds.set_word(uint16_t(top(1)), v);
        ds.sp--;
        set_top(v);
        break;
      }
      case 0x0D:
      case 0x0E: {
        if (!have(4)) return overrun();
        const uint16_t frame_words = rd16();
        const uint16_t argc = rd16();
        if (!need(size_t(argc) + 1)) return underflow();
        const uint16_t id_slot = uint16_t(ds.sp - 1 - argc);
        const uint16_t id = uint16_t(ds.word(slot_addr(id_slot)));
        std::vector<int16_t> args(argc);
        for (uint16_t k = 0; k < argc; k++) args[k] = ds.word(slot_addr(uint16_t(id_slot + 1 + k)));
        int16_t r;
        if (op == 0x0D) {
          r = host.call_builtin(id, Span<int16_t>(args.data(), args.size()), frame_words);
          for (uint16_t k = 0; k < argc; k++) ds.set_word(slot_addr(uint16_t(id_slot + 1 + k)), args[k]);
        } else {
          r = host.call_script(id, Span<const int16_t>(args.data(), args.size()), frame_words);
        }
        if (host.aborted()) return Error{"aborted"};
        ds.sp = uint16_t(id_slot + 1);
        set_top(r);
        break;
      }
      case 0x0F:
        if (!need(1)) return underflow();
        set_top(int16_t(-int32_t(top())));
        break;
      case 0x10:
        if (!need(1)) return underflow();
        set_top(top() == 0 ? 1 : 0);
        break;
      case 0x11:
        if (!need(1)) return underflow();
        set_top(int16_t(~top()));
        break;
      case 0x12: case 0x13: case 0x14: case 0x15: case 0x16:
      case 0x17: case 0x18: case 0x19: case 0x1A: case 0x1B: case 0x1C:
      case 0x1D: case 0x1E: case 0x1F: case 0x20: case 0x21: {
        if (!need(2)) return underflow();
        const int32_t a = top(1), b = top(0);
        int32_t r = 0;
        switch (op) {
          case 0x12: r = a + b; break;
          case 0x13: r = a - b; break;
          case 0x14: r = a * b; break;
          case 0x15:
          case 0x16:
            if (b == 0) {
              host.fatal(0x6F, "divide by zero in expression");
              return Error{"divide by zero"};
            }
            r = op == 0x15 ? a / b : a % b;  // int32: -32768 / -1 wraps below instead of trapping
            break;
          case 0x17: r = a == b; break;
          case 0x18: r = a <= b; break;
          case 0x19: r = a < b; break;
          case 0x1A: r = a >= b; break;
          case 0x1B: r = a > b; break;
          case 0x1C: r = a != b; break;
          case 0x1D: r = a != 0 && b != 0; break;
          case 0x1E: r = a != 0 || b != 0; break;
          case 0x1F: r = a & b; break;
          case 0x20: r = a | b; break;
          case 0x21: r = a ^ b; break;
        }
        ds.sp--;
        set_top(int16_t(r));
        break;
      }
      case 0x22: case 0x23: case 0x24: case 0x25: {
        if (!need(1)) return underflow();
        const uint16_t addr = uint16_t(top());
        const int16_t old = ds.word(addr);
        const int16_t nv = int16_t(old + ((op == 0x22 || op == 0x23) ? 1 : -1));
        ds.set_word(addr, nv);
        set_top((op == 0x22 || op == 0x24) ? nv : old);
        break;
      }
      case 0x26:
      case 0x27: {
        if (!have(2)) return overrun();
        const size_t operand_pos = pc;
        const int16_t rel = int16_t(rd16());
        if (!need(1)) return underflow();
        const bool taken = op == 0x26 ? top() != 0 : top() == 0;
        if (taken) {
          if (!push(op == 0x26 ? 1 : 0)) return overflow();
          const int64_t target = int64_t(operand_pos) + rel;
          if (target < int64_t(pc) || target > int64_t(len)) return Error{"expression overrun (bad jump)"};
          pc = size_t(target);
        }
        break;
      }
      case 0x28:
        if (!need(1)) return underflow();
        if (!push(ds.word(uint16_t(top())))) return overflow();
        break;
      default:  // 0x07, 0x09..0x0C, >= 0x29: one-byte no-ops
        break;
    }
  }
}

}  // namespace tg
