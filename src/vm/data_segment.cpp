#include "vm/data_segment.h"

#include <algorithm>

#include "core/value.h"

namespace tg {

int16_t DataSegment::value(uint16_t w) const {
  if (w < kLocalBase) return word(global_addr(w));
  if (w < kConstantBase) return word(ref_addr(w));
  return int16_t(uint16_t(w + kConstantBias));
}

uint16_t DataSegment::ref_addr(uint16_t w) const {
  if (w < kLocalBase) return global_addr(w);
  // frame + 0x27FC - 2*w == frame - 2*(w - 0x13FE)
  return uint16_t(frame + 0x27FC - 2 * w);
}

void DataSegment::clear() {
  std::fill(mem_.begin(), mem_.end(), uint8_t(0));
  frame = kFrameInit;
  sp = 0;
}

}  // namespace tg
