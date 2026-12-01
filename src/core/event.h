// Input events as the platform delivers them. Coordinates are surface pixels.
#pragma once

#include <cstdint>
#include <vector>

namespace tg {

struct Event {
  // Char is WM_CHAR: one Windows-1252 byte, after the KeyDown that made it.
  enum Type { None, Quit, KeyDown, KeyUp, MouseMove, MouseDown, MouseUp, Char } type = None;
  int vk = 0;  // Windows virtual-key code (scripts bind raw VK numbers)
  bool shift = false, ctrl = false;
  int x = 0, y = 0;  // surface pixels, clamped to the logical screen
  int button = 0;    // 1 = left, 2 = right
  uint8_t ch = 0;    // Char: the character code (cp1252; 8, 9, 10, 13, 27 for the control keys)
};

// Windows keeps at most one pending WM_MOUSEMOVE: consecutive moves collapse to the latest.
// Everything else keeps its order.
inline void coalesce_mouse_moves(std::vector<Event>& v) {
  std::vector<Event> out;
  out.reserve(v.size());
  for (const Event& e : v) {
    if (e.type == Event::MouseMove && !out.empty() && out.back().type == Event::MouseMove)
      out.back() = e;
    else
      out.push_back(e);
  }
  v.swap(out);
}

}  // namespace tg
