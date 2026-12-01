#include "app/run.h"

#include "app/game_clock.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string_view>
#include <system_error>
#include <vector>

#include "gfx/surface.h"
#include "host/runtime.h"
#include "host/trace.h"
#include "platform/platform.h"
#include "platform/sdl2/sdl2_sound.h"
#include "platform/sdl2/sdl2_text.h"
#include "res/resfile.h"
#include "services/audio_player.h"
#include "services/ini.h"
#include "sprite/render.h"
#include "sprite/world.h"

namespace tg {

bool parse_run_args(const std::vector<std::string>& args, RunOptions& out) {
  for (size_t i = 0; i < args.size(); i++) {
    const std::string& a = args[i];
    if (a == "--no-audio") {
      out.no_audio = true;
      continue;
    }
    if (a == "--check-render") {
      out.check_render = true;
      continue;
    }
    if (i + 1 >= args.size()) return false;
    if (a == "--data")
      out.data_dir = args[++i];
    else if (a == "--scene")
      out.scene = args[++i];
    else if (a == "--trace")
      out.trace_file = args[++i];
    else if (a == "--font")
      out.font_path = args[++i];
    else if (a == "--soundfont")
      out.soundfont_path = args[++i];
    else
      return false;
  }
  return true;
}

std::string fatal_text(const FatalError& e) {
  char buf[64];
  std::snprintf(buf, sizeof buf, " (resource #%u offset 0x%04X)", unsigned(e.res), unsigned(e.off));
  char code[16];
  std::snprintf(code, sizeof code, "0x%02X", unsigned(e.code));
  return std::string(code) + ": " + e.message + buf;
}

namespace {

namespace fs = std::filesystem;

std::string lower(std::string s) {
  for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::string strip_slashes(std::string s) {
  while (s.size() > 1 && s.back() == '/') s.pop_back();
  return s;
}

// The text for a first scene that cannot be loaded: the loader's message, except for a release on
// the newer engine, which the player is told about in plain words.
std::string start_error_text(const std::string& error) {
  const std::string_view mark = kUnsupportedReleaseError;
  if (error.size() >= mark.size() &&
      std::string_view(error).substr(error.size() - mark.size()) == mark)
    return "This release of the game uses a newer engine format that is not supported yet. "
           "The original English release is supported.";
  return error;
}

bool has_file_ci(const std::string& dir, const std::string& name) {
  std::error_code ec;
  for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
    std::error_code e2;
    if (lower(it->path().filename().string()) == lower(name) && it->is_regular_file(e2)) return true;
  }
  return false;
}

}  // namespace

Result<AppPaths> resolve_paths(const std::string& exe_dir, const std::optional<std::string>& data_opt,
                               bool require_game, bool require_font) {
  AppPaths p;
  const std::string exe = strip_slashes(exe_dir.empty() ? std::string(".") : exe_dir);
  p.data_dir = strip_slashes(data_opt && !data_opt->empty() ? *data_opt : exe);
  p.assets_dir = exe + "/assets";
  p.save_dir = p.data_dir + "/";
  p.ini_path = p.data_dir + "/7thlevel.ini";
  if (require_game && !has_file_ci(p.data_dir, "ACE.BIN"))
    return Error{"game data not found: expected " + p.data_dir + "/ACE.BIN (put the executable in "
                 "the game directory, or start it with --data DIR)"};
  const std::string font = p.assets_dir + "/fonts/LiberationSans-Regular.ttf";
  std::error_code ec;
  if (require_font && !fs::is_regular_file(font, ec))
    return Error{"assets not found: expected " + font + " (the assets directory must be next to "
                 "the executable)"};
  return Result<AppPaths>::ok(std::move(p));
}

std::string usage_text() { return "usage: ace [--data DIR]\n"; }

std::string find_soundfont(const std::string& assets_dir, const std::string& option, IniFile& ini) {
  if (!option.empty()) return option;
  const std::string configured = ini.get_string("audio", "SoundFont", "");
  if (!configured.empty()) return configured;
  return assets_dir + "/soundfonts/TimGM6mb.sf2";
}

namespace {

constexpr const char* kTitle = "Ace Ventura";
// A fade shows a frame at most this often: the renderer waits for vsync, so presenting every
// fade pass (1.33 ms) would make each pass take a whole refresh (16.7 ms at 60 Hz).
constexpr uint32_t kFadePresentMs = 16;
// Further behind than this (a stall), a fade's pacing starts again rather than rushing.
constexpr uint32_t kFadeMaxLagMs = 50;
// The port's own keys (Windows virtual-key codes): F10 smooth scaling, F11 fullscreen.
constexpr int kVkF10 = 0x79, kVkF11 = 0x7A;

class Game {
 public:
  Game(IPlatform& p, const RunOptions& o) : p_(p), opts_(o) {}

  int run() {
    auto paths = resolve_paths(opts_.exe_dir, opts_.data_dir, !opts_.scene, opts_.font_path.empty());
    if (!paths) return fail(paths.error().message);
    paths_ = paths.take();
    const std::string font = opts_.font_path.empty()
                                 ? paths_.assets_dir + "/fonts/LiberationSans-Regular.ttf"
                                 : opts_.font_path;
    auto raster = make_sdl2_text_rasterizer(font);
    if (!raster) return fail("cannot load the font " + font + ": " + raster.error().message);
    raster_ = raster.take();
    svc_.text = raster_.get();
    if (opts_.trace_file) {
      trace_out_ = std::make_unique<std::ofstream>(*opts_.trace_file, std::ios::trunc);
      if (!*trace_out_) {
        std::fprintf(stderr, "error: cannot write %s\n", opts_.trace_file->c_str());
        return 1;
      }
      trace_ = std::make_unique<TraceWriter>(*trace_out_);
      svc_.trace = [this](std::string_view s) { trace_->service(s); };
    }
    if (Status s = p_.create_window(kTitle, kScreenW, kScreenH); !s) {
      std::fprintf(stderr, "error: %s\n", s.error().message.c_str());
      return 1;
    }
    p_.set_cursor_visible(false);  // the game draws its own cursor
    // [Ace Ventura] / [Input] keys: the original reads 7thlevel.ini from the Windows directory;
    // here it sits in the game directory, with the saves (the original's module directory).
    ini_ = std::make_unique<IniFile>(paths_.ini_path);
    svc_.ini = ini_.get();
    // [Port] Fullscreen (default 0) and Filtering (default 1): any non-zero number is on.
    fullscreen_ = ini_->get_int("Port", "Fullscreen", 0) != 0;
    filtering_ = ini_->get_int("Port", "Filtering", 1) != 0;
    if (!p_.set_fullscreen(fullscreen_)) fullscreen_ = false;  // refused: stay windowed
    p_.set_filtering(filtering_);
    svc_.save_dir = paths_.save_dir;
    start_audio();
    svc_.fade_step = [this](uint32_t now) { fade_step(now); };

    rt_ = std::make_unique<Runtime>(svc_, paths_.data_dir);
    if (trace_)
      rt_->vm().set_trace(
          [this](uint16_t r, uint16_t o, uint16_t op) { trace_->command(r, o, op); });

    rt_->set_time(game_now());
    const std::string scene = opts_.scene ? *opts_.scene : "ACE.BIN";
    if (Status s = rt_->start_scene(scene); !s)
      return fail(rt_->error() ? fatal_text(*rt_->error()) : start_error_text(s.error().message));

    while (!quit_) {
      std::vector<Event> batch;
      Event e;
      while (p_.poll_event(e)) {
        if (e.type == Event::Quit) {  // window close / Alt+F4 (WM_CLOSE); ESC is the scripts'
          quit_ = true;
          rt_->request_quit();  // the scripts stop at once, whatever the batch still holds
          break;
        }
        if (port_key(e)) continue;
        batch.push_back(e);
      }
      coalesce_mouse_moves(batch);  // Windows keeps one pending WM_MOUSEMOVE
      // The original runs RTSERVICE after every message, so a click's script (a TEXTFOCUS, say)
      // has run before the next event is delivered: one event, then a service.
      // The batch waits in pending_: a fade inside a service (fade_step) hands what is left to
      // the runtime before the events it polls itself, so the order of arrival is kept.
      pending_.assign(batch.begin(), batch.end());
      while (!pending_.empty()) {
        const Event ev = pending_.front();
        pending_.pop_front();
        rt_->on_event(ev, game_now());
        if (!service()) return finish();
      }
      // What a fade left in the runtime's queue: one event per service, as above.
      while (rt_->has_queued_input())
        if (!service()) return finish();
      if (quit_) break;
      if (!service()) return finish();  // the idle pass: animation, timers, the run queue
      present();
      p_.delay_ms(1);
    }
    return finish();
  }

 private:
  // Every time the runtime or the audio player gets: the real clock without its long stalls.
  uint32_t game_now() { return clock_.now(p_.ticks_ms()); }

  // F10 / F11 belong to the port: every key-down toggles the setting and saves it (the platform
  // drops the auto-repeat of a held key); the key-up is swallowed too. True when the event was
  // consumed, so the scripts never see these keys.
  bool port_key(const Event& e) {
    if (e.type != Event::KeyDown && e.type != Event::KeyUp) return false;
    if (e.vk != kVkF10 && e.vk != kVkF11) return false;
    if (e.type == Event::KeyUp) return true;
    if (e.vk == kVkF11) {
      // A refused switch keeps the old state and saves nothing; the next F11 tries again.
      if (p_.set_fullscreen(!fullscreen_)) {
        fullscreen_ = !fullscreen_;
        save_port("Fullscreen", fullscreen_);
      }
    } else {
      filtering_ = !filtering_;
      p_.set_filtering(filtering_);
      save_port("Filtering", filtering_);
    }
    return true;
  }

  // IniFile::set writes the file at once (a read-only game directory just keeps it in memory).
  void save_port(const char* key, bool on) { ini_->set("Port", key, on ? "1" : "0"); }

  // One RTSERVICE pass. False when the game is over (an error, or a script asked to quit).
  bool service() {
    in_fade_ = false;  // a fade inside this service paces from its own start
    rt_->service(game_now());
    apply_cursor();
    return !rt_->error() && !rt_->quit_requested();
  }

  int finish() {
    if (rt_->error()) return fail(fatal_text(*rt_->error()));
    return 0;
  }

  int fail(const std::string& text) {
    if (trace_out_) trace_out_->flush();
    p_.show_error(kTitle, text);
    return 1;
  }

  // A sound device and the player over it; any failure leaves the Runtime's silent clock.
  void start_audio() {
    if (opts_.no_audio) return;
    const auto warn = [](const std::string& w) { std::fprintf(stderr, "warning: %s\n", w.c_str()); };
    const std::string soundfont = find_soundfont(paths_.assets_dir, opts_.soundfont_path, *ini_);
    auto out = make_sdl2_sound_output(soundfont, warn);
    if (!out) {
      std::fprintf(stderr, "warning: no sound: %s\n", out.error().message.c_str());
      return;
    }
    sound_ = out.take();
    player_ = std::make_unique<AudioPlayer>(*sound_, ini_.get(), game_now());
    // Decode/load failures: to stderr (a wave that fails is otherwise just silent), and into the
    // runtime trace when there is one.
    player_->set_warn([this](const std::string& w) {
      if (svc_.trace) svc_.trace("warning: " + w);
      std::fprintf(stderr, "warning: %s\n", w.c_str());
    });
    svc_.audio = player_.get();
  }

  // frame_ is written only here, by the Renderer (its assumption: the same surface every time and
  // no other writer), so the changed rectangles describe what differs from the previous present.
  void present() {
    const std::vector<Rect>& changed = renderer_.update(rt_->world(), frame_);
    if (opts_.check_render) check_render(changed);
    p_.present(frame_, rt_->shown_palette(), &changed);
    last_present_ = p_.ticks_ms();  // after the vsync wait: the next refresh is ~16.7 ms on
    presented_ = true;
    if (trace_out_) trace_out_->flush();
  }

  // --check-render: the frame the Renderer keeps must equal a full redraw. The first mismatch in
  // each scene is reported with the first differing pixel and the changed rectangle around it
  // (or the bounds of this update's rectangles when the pixel is outside them all).
  void check_render(const std::vector<Rect>& changed) {
    const std::string& scene = rt_->scene_name();
    if (checked_mismatch_ && scene == mismatch_scene_) return;
    render(rt_->world(), check_frame_);
    for (int y = 0; y < frame_.h; y++)
      for (int x = 0; x < frame_.w; x++) {
        if (frame_.at(x, y) == check_frame_.at(x, y)) continue;
        Rect r{x, y, x + 1, y + 1};
        bool inside = false;
        for (const Rect& c : changed)
          if (x >= c.left && x < c.right && y >= c.top && y < c.bottom) {
            r = c;
            inside = true;
            break;
          }
        if (!inside && !changed.empty()) {
          r = changed.front();
          for (const Rect& c : changed) {
            r.left = std::min(r.left, c.left);
            r.top = std::min(r.top, c.top);
            r.right = std::max(r.right, c.right);
            r.bottom = std::max(r.bottom, c.bottom);
          }
        }
        const char* where = inside            ? ""
                            : changed.empty() ? " (no rectangle changed)"
                                              : " (outside the rectangles)";
        std::fprintf(stderr, "check-render: mismatch in %s at t=%u (rect %d,%d-%d,%d) first pixel %d,%d%s\n",
                     scene.c_str(), unsigned(rt_->now()), r.left, r.top, r.right, r.bottom, x, y, where);
        checked_mismatch_ = true;
        mismatch_scene_ = scene;
        return;
      }
  }

  // The game draws its own cursor as a sprite, so the system one stays hidden; SETCURSORPOS
  // moves the pointer.
  void apply_cursor() {
    if (auto w = rt_->take_cursor_warp()) p_.warp_mouse(w->first, w->second);
  }

  // A synchronous fade step (the runtime's time `now` moved on by one pass, fade_pass_us).
  // Each pass takes that long in real time from the fade's start (counted in microseconds), and
  // a frame is shown when a refresh has passed since the last one.
  // Input: the events still waiting in pending_ (the main loop's batch) go to the runtime first,
  // then the ones polled here; the runtime queues them until the fade ends and the main loop
  // drains them one service each. Closing the window stops the fade and the scripts.
  void fade_step(uint32_t now) {
    std::vector<Event> batch;
    Event e;
    while (!quit_ && p_.poll_event(e)) {
      if (e.type == Event::Quit) {
        quit_ = true;
        rt_->request_quit();
      } else if (!port_key(e)) {
        batch.push_back(e);
      }
    }
    // One sample of the game clock per step: the runtime's time moves on by the fade's passes, and
    // the game clock must follow it (a stall inside a fade is still capped to 100 ms).
    const uint32_t game_t = game_now();
    if (!quit_) {
      coalesce_mouse_moves(batch);
      // Older events, still waiting in the main loop's batch, come first.
      for (; !pending_.empty(); pending_.pop_front()) rt_->on_event(pending_.front(), game_t);
      for (const Event& ev : batch) rt_->on_event(ev, game_t);
    }
    if (quit_) {  // the window was closed in the batch the fade came from, or just now
      rt_->request_quit();
      return;  // no present: it may block, and nothing is shown any more
    }
    uint32_t t = p_.ticks_ms();
    // The clock moves on by the pass time in whole ms: floor or floor + 1 (the carried remainder).
    const uint32_t pass_us = svc_.fade_pass_us;
    const uint32_t delta = now - last_now_;
    if (!in_fade_ || delta < pass_us / 1000 || delta > pass_us / 1000 + 1) {
      in_fade_ = true;  // a new fade: this step starts now
      anchor_t_ = t;
      passes_ = 0;
    }
    last_now_ = now;
    passes_++;
    // ticks_ms wraps at 2^32: only differences of unsigned values, taken as signed, are used.
    if (!presented_ || int32_t(t - last_present_) >= int32_t(kFadePresentMs)) {
      present();
      t = p_.ticks_ms();
    }
    // The step after this one is due one pass of real time later, counted from the anchor:
    // lag > 0 is behind, lag < 0 ahead (µs).
    const int64_t lag_us =
        int64_t(int32_t(t - anchor_t_)) * 1000 - int64_t(passes_) * int64_t(pass_us);
    if (lag_us < 0) {
      // Backstop: never sleep more than a present interval (or a pass, if that is longer).
      const uint32_t cap = std::max(kFadePresentMs, (pass_us + 999) / 1000);
      p_.delay_ms(uint32_t(std::min<int64_t>((-lag_us + 999) / 1000, cap)));
    } else if (lag_us > int64_t(kFadeMaxLagMs) * 1000) {  // stalled: go on from here
      anchor_t_ = t;
      passes_ = 0;
    }
  }

  IPlatform& p_;
  const RunOptions& opts_;
  AppPaths paths_;
  Services svc_;
  std::unique_ptr<ITextRasterizer> raster_;  // outlives rt_ (declared before it)
  std::unique_ptr<std::ofstream> trace_out_;
  std::unique_ptr<TraceWriter> trace_;
  std::unique_ptr<IniFile> ini_;
  // The runtime uses the player, which uses the output (closes the mixer last): this order.
  std::unique_ptr<ISoundOutput> sound_;
  std::unique_ptr<AudioPlayer> player_;
  std::unique_ptr<Runtime> rt_;
  Surface8 frame_{kScreenW, kScreenH};  // only the Renderer writes into it (present())
  Renderer renderer_;
  Surface8 check_frame_{kScreenW, kScreenH};  // --check-render's full redraw
  bool checked_mismatch_ = false;
  std::string mismatch_scene_;  // the scene of the last reported mismatch
  bool quit_ = false;
  bool fullscreen_ = false, filtering_ = true;
  std::deque<Event> pending_;  // the main loop's gathered events not yet delivered
  // Fade pacing: real time (ms ticks) of the anchor, the passes counted since it, and the last
  // step's runtime time.
  bool in_fade_ = false;
  uint32_t anchor_t_ = 0, last_now_ = 0;
  uint64_t passes_ = 0;
  bool presented_ = false;
  uint32_t last_present_ = 0;
  GameClock clock_;
};

}  // namespace

int run_game(IPlatform& platform, const RunOptions& opts) {
  Game g(platform, opts);
  return g.run();
}

int run_game(const RunOptions& opts) {
  auto platform = make_platform();
  return run_game(*platform, opts);
}

}  // namespace tg
