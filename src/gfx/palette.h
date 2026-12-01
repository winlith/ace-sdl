// 256-colour palette. The scene palette fills 10..245; 0..9 and 246..255 are the Windows
// static colours.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace tg {

struct Rgb {
  uint8_t r = 0, g = 0, b = 0;
  bool operator==(const Rgb& o) const { return r == o.r && g == o.g && b == o.b; }
  bool operator!=(const Rgb& o) const { return !(*this == o); }
};

class Palette {
 public:
  std::array<Rgb, 256> c{};

  static Palette windows_default();
  // Loads n/4 {R,G,B,flags} entries starting at index `first`, stopping at 255.
  void load_entries(const uint8_t* rgbx, size_t n, int first = 10);

  bool operator==(const Palette& o) const { return c == o.c; }
  bool operator!=(const Palette& o) const { return !(*this == o); }
};

}  // namespace tg
