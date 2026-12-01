#include "gfx/surface.h"

#include <algorithm>

namespace tg {

void Surface8::fill(uint8_t v) { std::fill(px.begin(), px.end(), v); }

}  // namespace tg
