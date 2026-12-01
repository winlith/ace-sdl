// Command record layouts (the opcode table of the reference script lister).
#pragma once

#include <cstddef>
#include <cstdint>

#include "core/result.h"

namespace tg {

struct OpLayout {
  const char* name;
  uint16_t size;  // bytes; 0 = variable length (see cmd_length)
};

// nullptr for opcodes the engine does not know.
const OpLayout* op_layout(uint16_t op);

// Length in bytes of the record at `p`, of which `avail` bytes are readable.
// Fails for unknown opcodes and for records that do not fit in `avail`.
Result<uint16_t> cmd_length(const uint8_t* p, size_t avail);

}  // namespace tg
