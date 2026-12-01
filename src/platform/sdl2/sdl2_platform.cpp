// SDL2 implementation of IPlatform: resizable window, 800x600 logical size with
// letterboxing, one streaming ARGB texture filled through the palette on present.
#include <SDL.h>

#include <algorithm>
#include <cstdio>
#include <deque>
#include <vector>

#include "platform/platform.h"
#include "platform/sdl2/keymap.h"
#include "platform/sdl2/viewport.h"

namespace tg {

namespace {

class Sdl2Platform : public IPlatform {
 public:
  ~Sdl2Platform() override {
    if (texture_) SDL_DestroyTexture(texture_);
    if (renderer_) SDL_DestroyRenderer(renderer_);
    if (window_) SDL_DestroyWindow(window_);
    if (initialised_) SDL_Quit();
  }

  Status create_window(const char* title, int w, int h) override {
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_TIMER) != 0)
      return Status::fail(std::string("SDL_Init: ") + SDL_GetError());
    initialised_ = true;
    window_ = SDL_CreateWindow(title, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, w, h,
                               SDL_WINDOW_RESIZABLE);
    if (!window_) return Status::fail(std::string("SDL_CreateWindow: ") + SDL_GetError());
#ifdef _WIN32
    // SDL 2.32's direct3d (D3D9) renderer ignores SDL_SetTextureScaleMode changes after a switch
    // to desktop fullscreen, so F10 did nothing there; direct3d11 applies them. Default priority:
    // an SDL_RENDER_DRIVER environment variable still wins, and SDL falls back to other drivers
    // when D3D11 is unavailable.
    SDL_SetHintWithPriority(SDL_HINT_RENDER_DRIVER, "direct3d11", SDL_HINT_DEFAULT);
#endif
    renderer_ = SDL_CreateRenderer(window_, -1, SDL_RENDERER_PRESENTVSYNC);
    if (!renderer_) renderer_ = SDL_CreateRenderer(window_, -1, 0);
    if (!renderer_) return Status::fail(std::string("SDL_CreateRenderer: ") + SDL_GetError());
    SDL_RenderSetLogicalSize(renderer_, w, h);
    texture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, w, h);
    if (!texture_) return Status::fail(std::string("SDL_CreateTexture: ") + SDL_GetError());
    w_ = w;
    h_ = h;
    apply_filtering();
    // Text input stays on: characters typed right after a click that focuses a field are made
    // by SDL at the key press, before the click's script has run. The runtime ignores a Char
    // when no field has the focus, like the original's window procedure.
    SDL_StartTextInput();
    rgba_.resize(size_t(w) * size_t(h));
    return Status::success();
  }

  // Only the changed rectangles are converted and uploaded; the whole frame when there is no
  // list, the palette differs from the last present's, the frame size changed, or the renderer
  // was reset (the texture's contents may be gone).
  void present(const Surface8& frame, const Palette& pal, const std::vector<Rect>* changed) override {
    const bool whole = !changed || !have_last_ || pal != last_pal_ || frame.w != last_w_ ||
                       frame.h != last_h_ || texture_lost_;
    bool failed = !texture_;  // a failed upload: the next present sends the whole frame again
    if (whole || !changed->empty()) {
      uint32_t lut[256];
      for (int i = 0; i < 256; i++)
        lut[i] = 0xFF000000u | uint32_t(pal.c[i].r) << 16 | uint32_t(pal.c[i].g) << 8 | pal.c[i].b;
      const int w = std::min(w_, frame.w), h = std::min(h_, frame.h);
      const auto convert = [&](const Rect& r) {
        const int l = std::max(r.left, 0), t = std::max(r.top, 0);
        const int rr = std::min(r.right, w), b = std::min(r.bottom, h);
        if (l >= rr || t >= b) return;
        for (int y = t; y < b; y++) {
          const uint8_t* src = &frame.px[size_t(y) * size_t(frame.w)];
          uint32_t* dst = &rgba_[size_t(y) * size_t(w_)];
          for (int x = l; x < rr; x++) dst[x] = lut[src[x]];
        }
        const SDL_Rect sr{l, t, rr - l, b - t};
        if (SDL_UpdateTexture(texture_, &sr, &rgba_[size_t(t) * size_t(w_) + size_t(l)], w_ * 4) != 0) {
          failed = true;
          log_once("SDL_UpdateTexture", SDL_GetError());
        }
      };
      if (whole)
        convert(Rect{0, 0, w, h});
      else
        for (const Rect& r : *changed) convert(r);
    }
    last_pal_ = pal;
    last_w_ = frame.w;
    last_h_ = frame.h;
    have_last_ = true;
    texture_lost_ = failed;
    SDL_SetRenderDrawColor(renderer_, 0, 0, 0, 255);
    SDL_RenderClear(renderer_);
    if (texture_) SDL_RenderCopy(renderer_, texture_, nullptr, nullptr);
    SDL_RenderPresent(renderer_);
  }

  bool poll_event(Event& out) override {
    if (!pending_.empty()) {
      out = pending_.front();
      pending_.pop_front();
      return true;
    }
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
      out = Event{};
      const SDL_Keymod mod = SDL_GetModState();
      out.shift = mod & KMOD_SHIFT;
      out.ctrl = mod & KMOD_CTRL;
      switch (e.type) {
        case SDL_QUIT:
          out.type = Event::Quit;
          return true;
        case SDL_KEYDOWN:
        case SDL_KEYUP:
          out.type = e.type == SDL_KEYDOWN ? Event::KeyDown : Event::KeyUp;
          out.vk = sdl_key_to_vk(e.key.keysym.sym);
          if (!out.vk) break;
          if (e.type == SDL_KEYDOWN && drop_repeated_port_key(out.vk, e.key.repeat != 0)) break;
          // TranslateMessage: the WM_CHAR of a control key follows its WM_KEYDOWN (repeats too).
          if (out.type == Event::KeyDown) {
            if (const int c = vk_control_char(out.vk, out.ctrl)) pending_.push_back(char_event(c));
          }
          return true;
        case SDL_TEXTINPUT:
          for (const char c : text_input_chars(e.text.text)) pending_.push_back(char_event(uint8_t(c)));
          if (pending_.empty()) break;
          out = pending_.front();
          pending_.pop_front();
          return true;
        case SDL_MOUSEMOTION:
          out.type = Event::MouseMove;
          update_pointer();
          set_pos(out, e.motion.x, e.motion.y);
          return true;
        case SDL_MOUSEBUTTONDOWN:
        case SDL_MOUSEBUTTONUP:
          if (e.button.button != SDL_BUTTON_LEFT && e.button.button != SDL_BUTTON_RIGHT) break;
          out.type = e.type == SDL_MOUSEBUTTONDOWN ? Event::MouseDown : Event::MouseUp;
          out.button = e.button.button == SDL_BUTTON_LEFT ? 1 : 2;
          set_pos(out, e.button.x, e.button.y);
          return true;
        case SDL_RENDER_DEVICE_RESET:
          // The device is gone and the texture's driver data with it: make a new one.
          if (texture_) SDL_DestroyTexture(texture_);
          texture_ = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING,
                                       w_, h_);
          if (!texture_) log_once("SDL_CreateTexture after a device reset", SDL_GetError());
          apply_filtering();
          texture_lost_ = true;
          break;
        case SDL_RENDER_TARGETS_RESET:
          texture_lost_ = true;
          break;
        case SDL_WINDOWEVENT:
          switch (e.window.event) {
            case SDL_WINDOWEVENT_ENTER:
            case SDL_WINDOWEVENT_SIZE_CHANGED:  // also fullscreen toggles and resizes
            case SDL_WINDOWEVENT_EXPOSED:
              update_pointer();
              break;
            case SDL_WINDOWEVENT_LEAVE:
              apply_pointer(false);  // outside the window the system pointer is the desktop's
              break;
            default:
              break;
          }
          break;
        default:
          break;
      }
    }
    return false;
  }

  uint32_t ticks_ms() override { return SDL_GetTicks(); }
  void delay_ms(uint32_t ms) override { SDL_Delay(ms); }
  void set_title(const std::string& t) override {
    if (window_) SDL_SetWindowTitle(window_, t.c_str());
  }
  // The app's wish: visible = everywhere; hidden = only over the picture (the bars show the pointer).
  void set_cursor_visible(bool on) override {
    app_hides_cursor_ = !on;
    update_pointer();
  }
  bool set_fullscreen(bool on) override {
    if (!window_) return false;
    if (SDL_SetWindowFullscreen(window_, on ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0) != 0) {
      std::fprintf(stderr, "warning: fullscreen %s failed: %s\n", on ? "on" : "off", SDL_GetError());
      return false;
    }
    return true;
  }
  void set_filtering(bool on) override {
    filtering_ = on;
    apply_filtering();
  }
  void warp_mouse(int x, int y) override {
    if (!window_) return;
    int ww = 0, wh = 0;
    SDL_GetWindowSize(window_, &ww, &wh);
    const auto p = logical_to_window(x, y, ww, wh, w_, h_);
    SDL_WarpMouseInWindow(window_, p.first, p.second);
  }
  void show_error(const std::string& title, const std::string& text) override {
    std::fprintf(stderr, "%s: %s\n", title.c_str(), text.c_str());
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title.c_str(), text.c_str(), window_);
  }

 private:
  static Event char_event(int c) {
    Event e;
    e.type = Event::Char;
    e.ch = uint8_t(c);
    return e;
  }

  // A failing texture call fails again every frame; say so once.
  void log_once(const char* what, const char* err) {
    if (error_logged_) return;
    error_logged_ = true;
    std::fprintf(stderr, "warning: %s failed: %s\n", what, err);
  }

  // SDL_SetTextureScaleMode needs SDL 2.0.12; the texture is the one present() copies.
  void apply_filtering() {
#if SDL_VERSION_ATLEAST(2, 0, 12)
    if (texture_)
      SDL_SetTextureScaleMode(texture_, filtering_ ? SDL_ScaleModeLinear : SDL_ScaleModeNearest);
#endif
  }

  // The pointer is hidden only while the app wants it hidden and it is inside the picture.
  void update_pointer() {
    if (!window_ || !renderer_) return;
    int mx = 0, my = 0, ww = 0, wh = 0, ow = 0, oh = 0;
    SDL_GetMouseState(&mx, &my);  // window coordinates (events carry logical ones)
    SDL_GetWindowSize(window_, &ww, &wh);
    SDL_GetRendererOutputSize(renderer_, &ow, &oh);
    apply_pointer(point_in_picture(mx, my, ww, wh, ow, oh, w_, h_));
  }
  // Calls SDL_ShowCursor only when the state changes.
  void apply_pointer(bool inside_picture) {
    const bool hide = app_hides_cursor_ && inside_picture;
    if (hide == cursor_hidden_) return;
    cursor_hidden_ = hide;
    SDL_ShowCursor(hide ? SDL_DISABLE : SDL_ENABLE);
  }

  // With a logical size set, SDL already reports mouse coordinates in logical pixels.
  void set_pos(Event& e, int x, int y) const {
    e.x = std::clamp(x, 0, w_ - 1);
    e.y = std::clamp(y, 0, h_ - 1);
  }

  bool initialised_ = false;
  bool filtering_ = true;
  bool app_hides_cursor_ = false;  // set_cursor_visible(false)
  bool cursor_hidden_ = false;     // what SDL_ShowCursor was last given (SDL starts visible)
  SDL_Window* window_ = nullptr;
  SDL_Renderer* renderer_ = nullptr;
  SDL_Texture* texture_ = nullptr;
  int w_ = 0, h_ = 0;
  std::vector<uint32_t> rgba_;
  // The last present's palette and frame size: a different one converts the whole frame.
  Palette last_pal_;
  int last_w_ = 0, last_h_ = 0;
  bool have_last_ = false;
  bool error_logged_ = false;
  bool texture_lost_ = false;  // a failed upload, render target / device reset: upload everything next time
  std::deque<Event> pending_;  // WM_CHARs made from one SDL event, delivered one at a time
};

}  // namespace

std::unique_ptr<IPlatform> make_sdl2_platform() { return std::make_unique<Sdl2Platform>(); }

std::unique_ptr<IPlatform> make_platform() { return make_sdl2_platform(); }

std::string executable_dir() {
  char* b = SDL_GetBasePath();  // with a trailing separator
  if (!b) return ".";
  std::string s = b;
  SDL_free(b);
  while (s.size() > 1 && (s.back() == '/' || s.back() == '\\')) s.pop_back();
  return s.empty() ? "." : s;
}

}  // namespace tg
