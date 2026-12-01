// Platform interface: the only boundary between the engine and SDL.
#pragma once

#include <algorithm>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "core/event.h"
#include "core/result.h"
#include "gfx/blit.h"
#include "gfx/palette.h"
#include "gfx/surface.h"

namespace tg {

class IPlatform {
 public:
  virtual ~IPlatform() = default;
  virtual Status create_window(const char* title, int w, int h) = 0;
  // Shows `frame` through `pal`. `changed`: the rectangles of `frame` that differ from the
  // previous present's frame (surface coordinates, right/bottom exclusive); empty = the pixels are
  // unchanged (the palette may still differ); nullptr = take the whole frame. A list is only
  // meaningful when every present shows the same frame buffer.
  virtual void present(const Surface8& frame, const Palette& pal, const std::vector<Rect>* changed) = 0;
  virtual bool poll_event(Event& e) = 0;
  virtual uint32_t ticks_ms() = 0;
  virtual void delay_ms(uint32_t ms) = 0;
  virtual void set_title(const std::string& title) = 0;
  // The system cursor over the window: shown or hidden (the app hides it; the game draws its own).
  virtual void set_cursor_visible(bool on) = 0;
  // Borderless fullscreen at the desktop resolution (on) or the window (off); the logical size
  // keeps the 4:3 picture with black bars. False when the switch failed (the mode is unchanged).
  virtual bool set_fullscreen(bool on) = 0;
  // Smooth (linear) or sharp (nearest) scaling of the screen texture.
  virtual void set_filtering(bool on) = 0;
  // Typed characters arrive as Event::Char (SDL text input is on for the whole run); control keys
  // (Backspace, Tab, Enter, Escape) too. The runtime ignores them while no text field has focus.
  // Moves the system cursor to a point of the logical screen (SetCursorPos).
  virtual void warp_mouse(int x, int y) = 0;
  // A modal error box (MessageBox); also written to stderr, so it is seen without a display.
  virtual void show_error(const std::string& title, const std::string& text) = 0;
};

// A point of the logical screen (log_w x log_h) in a window of win_w x win_h, as the logical
// scaling shows it: the aspect kept, the picture centred, the rest letterboxed.
inline std::pair<int, int> logical_to_window(int x, int y, int win_w, int win_h, int log_w = 800,
                                             int log_h = 600) {
  const float s = std::min(float(win_w) / float(log_w), float(win_h) / float(log_h));
  const float ox = (float(win_w) - float(log_w) * s) / 2, oy = (float(win_h) - float(log_h) * s) / 2;
  return {int(ox + float(x) * s), int(oy + float(y) * s)};
}

std::unique_ptr<IPlatform> make_sdl2_platform();

// The build's platform (SDL2).
std::unique_ptr<IPlatform> make_platform();

// The directory of the executable, without a trailing separator; "." if unknown.
std::string executable_dir();

}  // namespace tg
