#pragma once

namespace tg {

// Is a window point (window coordinates, as SDL_GetMouseState gives them) inside the picture, i.e.
// not over a letterbox bar the port adds around the log_w x log_h picture?
//   win_w x win_h  the window size (SDL_GetWindowSize)
//   out_w x out_h  the drawable size in pixels (SDL_GetRendererOutputSize); differs from the window
//                  size on high-DPI displays, where the window point is scaled to drawable pixels.
// The viewport follows SDL 2.32's SDL_RenderSetLogicalSize (integer scaling off): the aspect is
// kept, the picture fills the window in one direction and is centred in the other; the picture's
// size is truncated to whole pixels, the offset is the integer half of the rest.
inline bool point_in_picture(int x, int y, int win_w, int win_h, int out_w, int out_h, int log_w = 800,
                             int log_h = 600) {
  if (win_w <= 0 || win_h <= 0 || out_w <= 0 || out_h <= 0) return false;
  const double px = double(x) * out_w / win_w, py = double(y) * out_h / win_h;
  int vx = 0, vy = 0, vw = out_w, vh = out_h;
  const float want = float(log_w) / float(log_h), real = float(out_w) / float(out_h);
  const float diff = want > real ? want - real : real - want;
  if (diff >= 0.0001f) {
    if (want > real) {  // bars above and below
      vh = int(float(log_h) * (float(out_w) / float(log_w)));
      vy = (out_h - vh) / 2;
    } else {  // bars left and right
      vw = int(float(log_w) * (float(out_h) / float(log_h)));
      vx = (out_w - vw) / 2;
    }
  }
  return px >= vx && px < vx + vw && py >= vy && py < vy + vh;
}

}  // namespace tg
