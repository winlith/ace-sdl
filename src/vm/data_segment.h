// The script VM's 64 KiB data segment: globals, system variables, locals and the
// expression stack live at the addresses the original engine used,
// because scripts take and index raw addresses.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/vartable.h"

namespace tg {

class DataSegment : public VarTable {
 public:
  static constexpr uint16_t kGlobalsBase = 0x131A;
  static constexpr uint16_t kSysVarsBase = 0x3A2C;  // = g5001
  static constexpr uint16_t kFrameInit = 0x3E54;
  static constexpr uint16_t kStackBase = 0x06FE;
  static constexpr uint16_t kNumGlobals = 5118;
  static constexpr uint16_t kSceneVars = 5001;  // g0..g5000 are saved per scene

  DataSegment() : mem_(65536, 0) {}

  // Addresses wrap at 16 bits; a word at 0xFFFF spans bytes 0xFFFF and 0x0000.
  int16_t word(uint16_t addr) const {
    return int16_t(uint16_t(mem_[addr] | mem_[uint16_t(addr + 1)] << 8));
  }
  void set_word(uint16_t addr, int16_t v) {
    mem_[addr] = uint8_t(v);
    mem_[uint16_t(addr + 1)] = uint8_t(uint16_t(v) >> 8);
  }
  uint8_t byte(uint16_t addr) const { return mem_[addr]; }
  void set_byte(uint16_t addr, uint8_t v) { mem_[addr] = v; }

  uint16_t frame = kFrameInit;  // address of local 0; local k is at frame - 2k
  uint16_t sp = 0;              // expression stack depth in words (stack base kStackBase)

  // Command operand: global, local or constant.
  int16_t value(uint16_t w) const;
  // Address named by a reference field. Only the global and local bands are meaningful
  // for references; like the original, anything >= 0x13FE is resolved as a local.
  uint16_t ref_addr(uint16_t w) const;
  static uint16_t global_addr(uint16_t i) { return uint16_t(kGlobalsBase + 2 * i); }

  void clear();  // zero everything and reset the frame pointer

  int16_t get(uint16_t idx) const override { return idx < kNumGlobals ? word(global_addr(idx)) : 0; }
  void set(uint16_t idx, int16_t v) override {
    if (idx < kNumGlobals) set_word(global_addr(idx), v);
  }

 private:
  std::vector<uint8_t> mem_;
};

}  // namespace tg
