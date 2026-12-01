// Decoding of the engine's 16-bit operand words.
#pragma once

#include <cstdint>

namespace tg {

enum class ValueKind { Global, Local, Constant };

struct Value {
  ValueKind kind;
  int32_t v;  // variable index (Global), local slot (Local) or the constant itself
};

constexpr uint16_t kLocalBase = 0x13FE;     // first frame-local operand
constexpr uint16_t kConstantBase = 0x159F;  // first constant operand
constexpr uint16_t kConstantBias = 0x7531;  // constant = int16(w + bias)

Value decode_value(uint16_t w);
uint16_t ref_to_index(uint16_t w);       // resource reference -> index-table position
uint16_t index_to_ref(uint16_t index);   // inverse

}  // namespace tg
