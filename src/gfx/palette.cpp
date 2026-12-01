#include "gfx/palette.h"

namespace tg {

namespace {
// Windows default static colours (same values as the local reference tool res7l.py WIN_STATIC_LO/HI).
const Rgb kStaticLo[10] = {{0, 0, 0},       {128, 0, 0},     {0, 128, 0},     {128, 128, 0},
                           {0, 0, 128},     {128, 0, 128},   {0, 128, 128},   {192, 192, 192},
                           {192, 220, 192}, {166, 202, 240}};
const Rgb kStaticHi[10] = {{255, 251, 240}, {160, 160, 164}, {128, 128, 128}, {255, 0, 0},
                           {0, 255, 0},     {255, 255, 0},   {0, 0, 255},     {255, 0, 255},
                           {0, 255, 255},   {255, 255, 255}};
}  // namespace

Palette Palette::windows_default() {
  Palette p;
  for (int i = 0; i < 10; i++) {
    p.c[i] = kStaticLo[i];
    p.c[246 + i] = kStaticHi[i];
  }
  return p;
}

void Palette::load_entries(const uint8_t* rgbx, size_t n, int first) {
  for (size_t i = 0; i + 4 <= n; i += 4) {
    const size_t idx = size_t(first) + i / 4;
    if (idx > 255) break;
    c[idx] = {rgbx[i], rgbx[i + 1], rgbx[i + 2]};
  }
}

}  // namespace tg
