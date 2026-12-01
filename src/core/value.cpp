#include "core/value.h"

namespace tg {

Value decode_value(uint16_t w) {
  if (w < kLocalBase) return {ValueKind::Global, w};
  if (w < kConstantBase) return {ValueKind::Local, w - kLocalBase};
  return {ValueKind::Constant, int16_t(uint16_t(w + kConstantBias))};
}

uint16_t ref_to_index(uint16_t w) { return uint16_t(w + kConstantBias); }

uint16_t index_to_ref(uint16_t index) { return uint16_t(index - kConstantBias); }

}  // namespace tg
