// 8-bit indexed framebuffer, top-down rows, pitch == width.
#pragma once

#include <cstdint>
#include <vector>

namespace tg {

struct Surface8 {
  int w, h;
  std::vector<uint8_t> px;

  Surface8(int w_, int h_) : w(w_), h(h_), px(size_t(w_) * size_t(h_), 0) {}
  uint8_t& at(int x, int y) { return px[size_t(y) * size_t(w) + size_t(x)]; }
  uint8_t at(int x, int y) const { return px[size_t(y) * size_t(w) + size_t(x)]; }
  void fill(uint8_t v);
};

}  // namespace tg
