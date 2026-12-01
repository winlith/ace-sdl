// Type-18 sprite definitions.
#pragma once

#include <cstdint>
#include <vector>

#include "core/result.h"

namespace tg {

class ResFile;

struct CelRef {
  uint16_t index = 0;    // resource index of the cel (type 1, 13 or 19)
  bool is_text = false;  // type 19: rendered by the text system (stage 3)
};

struct SpriteDef {
  uint16_t own_index = 0;
  int16_t level = 0;
  // Global variable the level comes from (-1 = constant). Stage 1 resolves it to the
  // variable's initial value from key 3 (0 if none); the VM will supply live values later.
  int32_t level_var = -1;
  bool rect_pick = false;
  uint8_t pick_mode = 0;
  bool scrollable = false;
  std::vector<uint16_t> owned;  // every owned resource index, in order
  std::vector<CelRef> cels;     // owned refs of type 1, 13, 19, in order
};

Result<SpriteDef> parse_sprite_def(const ResFile& f, uint16_t index);

}  // namespace tg
