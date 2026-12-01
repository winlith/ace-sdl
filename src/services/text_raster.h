// Text rasterizer interface: turns cp1252 text into an 8-bit glyph mask (no SDL here).
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "core/result.h"

namespace tg {

struct TextStyle {
  std::string face;
  int height = 0;
  uint8_t colour = 0;
  uint16_t flags = 0;       // 1 centre, 2 right, 4 vcentre, 8 bottom
  int box_w = 0, box_h = 0; // 0: auto size
};

// Top-down, pitch = w; glyph pixels = the style's colour, all others 0.
struct TextImage {
  int w = 0, h = 0;
  std::vector<uint8_t> px;
};

class ITextRasterizer {
 public:
  virtual ~ITextRasterizer() = default;
  virtual Result<TextImage> render(std::string_view cp1252, const TextStyle& style) = 0;
};

}  // namespace tg
