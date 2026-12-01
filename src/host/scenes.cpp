// Scene lifecycle, per-scene variables and palette fades.
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>
#include <system_error>
#include <utility>

#include "host/commands_sprite.h"
#include "host/runtime.h"
#include "res/palette_res.h"

namespace tg {

namespace {

constexpr uint16_t kVarLoMem = 5002, kVarScreenW = 5003, kVarScreenH = 5004, kVarMouseX = 5005,
                   kVarMouseY = 5006, kVarRunMode = 5011, kVarCpu = 5013, kVarTrueColour = 5014,
                   kVarInteractive = 5015, kVarJoysticks = 5016;
constexpr int16_t kScreenWidth = 800, kScreenHeight = 600;
constexpr int16_t kCpuPentium = 5;  // 3/4/5 = 386/486/Pentium, no slow path
constexpr int kFadeFirst = 10, kFadeLast = 245;  // RESGETMAXFADECOLORS is 236 in every file
constexpr int kSceneFade = 100;
constexpr int kErrorCantOpen = 0x66;  // string 102 "Can't open file '%s'."

std::string lower(std::string s) {
  for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

// SKIPPATH: the file name part.
std::string skip_path(const std::string& s) {
  const size_t p = s.find_last_of("\\/:");
  return p == std::string::npos ? s : s.substr(p + 1);
}

uint16_t clamp_speed(uint16_t speed) { return speed == 0 || speed > 100 ? 100 : speed; }

}  // namespace

std::string Runtime::resolve(const std::string& name) const {
  namespace fs = std::filesystem;
  std::error_code ec;
  const fs::path exact = fs::path(data_dir_) / name;
  if (fs::is_regular_file(exact, ec)) return exact.string();
  const std::string want = lower(name);
  for (fs::directory_iterator it(data_dir_, ec), end; !ec && it != end; it.increment(ec)) {
    if (lower(it->path().filename().string()) == want && it->is_regular_file(ec))
      return it->path().string();
  }
  return {};
}

void Runtime::close_scene() {
  if (slots_) slots_->unload_all();
  // The message proc and the hooks install_sprite_commands set hold the slots about to go.
  world_.set_message_proc({});
  world_.on_cel_change = nullptr;
  world_.on_comp_to_background = nullptr;
  world_.on_comp_tile_map = nullptr;
  world_.movie_proc = nullptr;  // op 23 hooks (install_movie_proc) hold the slots too
  world_.movie_claim = nullptr;
  slots_.reset();
  cache_.reset();
  file_.reset();
}

// The system-variable reset, the part the port has state for.
void Runtime::init_sysvars() {
  IniFile& ini = services_.ini ? *services_.ini : own_ini_;
  ds_.set(kVarLoMem, int16_t(ini.get_int("Ace Ventura", "LoMem", 0)));
  ds_.set(kVarScreenW, kScreenWidth);
  ds_.set(kVarScreenH, kScreenHeight);
  ds_.set(kVarRunMode, 0);
  ds_.set(kVarCpu, kCpuPentium);
  ds_.set(kVarTrueColour, 0);  // a palette device
  ds_.set(kVarInteractive, 1);
  ds_.set(kVarJoysticks, 0);
  ds_.set(kVarMouseX, int16_t(mouse_x_ - kOriginX));
  ds_.set(kVarMouseY, int16_t(mouse_y_ - kOriginY));
  link_posts_ = true;
  cursor_id_ = 1;
  reg_.link = 0;
  drag_ = 0;
  faded_out_ = true;   // the window starts black
  running_ = true;
}

Status Runtime::start_scene(const std::string& file) {
  const std::string name = skip_path(file);
  if (resolve(name).empty()) return Status::fail("scene file not found: " + name);

  // No next scene, no request, g5001..g5117 zero; then the system-variable reset, which also
  // empties the scene cache and resets the expression stack.
  next_scene_.clear();
  pending_scene_.reset();
  for (uint16_t i = DataSegment::kSceneVars; i < DataSegment::kNumGlobals; i++) ds_.set(i, 0);
  init_sysvars();
  close_scene();
  contexts_.clear();
  scene_name_.clear();
  fade_num_ = 0;
  fade_den_ = 1;
  posted_.clear();
  queued_input_.clear();
  completions_.clear();
  ds_.sp = 0;

  const Status st = load_scene(name);
  if (!st.ok()) return st;
  prev_scene_name_ = scene_name_;  // no previous scene, this scene's record: "back" quits
  plugins_.scene_notify(1, name);
  if (auto_fade_in_) run_fade(true, kSceneFade);  // the speed-1 fade-in flag is never set
  if (vm_.error()) return Status::fail(name + ": " + vm_.error()->message);
  return Status::success();
}

// Opens the file, sets up the resource table, enters the scene's context, runs the start script.
Status Runtime::load_scene(const std::string& name) {
  trace("scene " + name);  // a marker for the --trace log, not a service call
  reg_.clear();
  ds_.frame = DataSegment::kFrameInit;
  vm_.clear_slots();
  vm_.set_reg1306(0);

  const std::string path = resolve(name);
  if (path.empty()) return Status::fail("scene file not found: " + name);
  auto opened = ResFile::open_path(path);
  if (!opened) return Status::fail(name + ": " + opened.error().message);
  file_ = opened.take();
  cache_ = std::make_unique<ResourceCache>(*file_);
  slots_ = std::make_unique<ResourceSlots>(*file_, *cache_, world_, texts_, ds_);
  slots_->on_sprite_unload = [this](uint16_t index) {
    if (drag_ == constant_word(int16_t(index))) drag_ = 0;
  };
  // The original destroys a wave or MIDI on scene exit too, unless it belongs to the
  // topmost sprite, which no sprite in the data is (see request_scene).
  slots_->on_audio_unload = [this](uint16_t index) { audio().release(index); };
  slots_->set_audio(&audio());  // a movie's sound goes through the same seam
  slots_->set_trace(services_.trace);
  slots_->install_movie_proc();  // op 23
  plugins_.load_scene(*file_);
  enter_context(name);

  world_.palette = tg::scene_palette(*file_);
  fade_num_ = 0;  // SPRITEFADEPALETTE(maxFade, 10, 0, 0): black until the fade-in
  fade_den_ = 1;

  SpriteCommandHooks hooks;
  hooks.post_link = [this](uint16_t) { request_link(); };
  hooks.trace = services_.trace;
  hooks.post_raw = [this](uint16_t script, uint16_t a1, uint16_t a2) { post_raw(script, a1, a2); };
  hooks.drop_chars = [this] { drop_queued_chars(); };
  install_sprite_commands(vm_, *slots_, world_, clock_, std::move(hooks));

  in_start_script_ = true;
  auto_fade_in_ = true;
  const bool ok = vm_.run(0) || !vm_.error();
  in_start_script_ = false;
  if (!ok) return Status::fail(name + ": " + vm_.error()->message);
  return Status::success();
}

// Find the record by name (lstrcmpi), else make one from key 3 and an empty
// string table; then the live table becomes the record's.
void Runtime::enter_context(const std::string& name) {
  strings_.reset(*file_);
  auto it = contexts_.find(lower(name));
  if (it == contexts_.end()) {
    SceneContext c;
    const std::vector<uint8_t>& init = file_->key_data(3);  // (variable, value) pairs
    for (size_t p = 0; p + 4 <= init.size(); p += 4) {
      const uint16_t var = uint16_t(init[p] | init[p + 1] << 8);
      const int16_t value = int16_t(uint16_t(init[p + 2] | init[p + 3] << 8));
      if (var < c.vars.size()) c.vars[var] = value;  // the original does not check
    }
    c.strings = strings_.vars();
    it = contexts_.emplace(lower(name), std::move(c)).first;
  }
  for (uint16_t i = 0; i < DataSegment::kSceneVars; i++) ds_.set(i, it->second.vars[i]);
  strings_.restore(it->second.strings);
  scene_name_ = name;
}

void Runtime::save_context() {
  SceneContext& c = contexts_[lower(scene_name_)];
  for (uint16_t i = 0; i < DataSegment::kSceneVars; i++) c.vars[i] = ds_.get(i);
  c.strings = strings_.vars();
}

// The deferred scene change.
void Runtime::perform_scene_change() {
  if (!pending_scene_ || !slots_ || vm_.running() || vm_.aborted()) return;
  const std::string name = skip_path(pending_scene_->file);
  const uint16_t req_res = pending_scene_->res, req_off = pending_scene_->off;
  plugins_.scene_notify(2, name);
  save_context();
  prev_scene_name_ = scene_name_;
  // SPRITESETTOPMOST, the clip and scroll boxes, SPRITESETSENDMSG(0).
  world_.clip_box.reset();
  world_.scroll_box.reset();
  world_.scroll_x = world_.scroll_y = 0;
  world_.set_messages_enabled(false);
  run_fade(false, kSceneFade);

  close_scene();  // SPRITERESETLIBRARY, AUDIORESETLIBRARY, RESCLOSEFILE
  completions_.clear();  // the queued completion messages
  pending_scene_.reset();  // the queued scene-change message
  posted_.erase(std::remove_if(posted_.begin(), posted_.end(),
                               [](const auto& m) { return m.first == kMsgScene; }),
                posted_.end());
  world_.set_messages_enabled(true);
  const Status st = load_scene(name);
  if (!st.ok()) {
    // At the NEWSCENE that asked for it: no script runs now. A no-op when the start script failed.
    vm_.fatal_at(kErrorCantOpen, st.error().message, req_res, req_off);
    return;
  }
  if (auto_fade_in_) run_fade(true, kSceneFade);
  flush_click_and_key_input();
}

// Drops the queued WM_LBUTTONDOWN and WM_KEYDOWN messages.
void Runtime::flush_click_and_key_input() {
  queued_input_.erase(std::remove_if(queued_input_.begin(), queued_input_.end(),
                                     [](const auto& q) {
                                       const Event& e = q.first;
                                       return e.type == Event::KeyDown ||
                                              (e.type == Event::MouseDown && e.button == 1);
                                     }),
                      queued_input_.end());
}

void Runtime::fade_in(uint16_t speed) { run_fade(true, clamp_speed(speed)); }

void Runtime::fade_out(uint16_t speed) {
  const uint16_t s = clamp_speed(speed);
  if (in_start_script_) {  // the scene is still black: just no fade-in afterwards
    auto_fade_in_ = false;
    return;
  }
  run_fade(false, s);
}

namespace {

// One pass of the fade loop's SPRITEFADEPALETTE(maxFade, 10, steps, num): a fade-out starts at
// step 2, so it takes steps - 1 passes, and its num -1 for speed 1 is refused (num > den).
bool fade_pass(Fade& f, int& num, int& den) {
  const int n = f.in ? f.step : f.steps - f.step;
  const int d = f.steps == 0 ? 1 : f.steps;
  if (n >= 0 && n <= d && d < 256) {
    num = n;
    den = d;
  }
  f.step++;
  return f.step > f.steps;
}

}  // namespace

// FADEIN/FADEOUT on a palette device: a fade only starts from the other state,
// and runs to its end before returning, with sprite messages off.
void Runtime::run_fade(bool in, int speed) {
  if (in == !faded_out_ || fading_) return;
  auto_fade_in_ = in;
  const bool messages = world_.messages_enabled();
  world_.set_messages_enabled(false);
  fading_ = true;
  Fade f{in, in ? 1 : 2, speed};
  uint32_t rem_us = 0;  // microseconds not yet in the millisecond clock
  for (bool done = false; !done && !vm_.aborted();) {
    rem_us += services_.fade_pass_us;
    now_ += rem_us / 1000;
    rem_us %= 1000;
    world_.animate(now_);
    audio().poll(now_, completions_);  // AUDIOSERVICE runs inside SPRITEANIMATE
    done = fade_pass(f, fade_num_, fade_den_);
    if (services_.fade_step) services_.fade_step(now_);
  }
  fading_ = false;
  faded_out_ = !in;
  world_.set_messages_enabled(messages);
}

Palette Runtime::shown_palette() const {
  Palette p = world_.palette;
  for (int i = kFadeFirst; i <= kFadeLast; i++) {
    Rgb& c = p.c[size_t(i)];
    auto scale = [this](uint8_t v) { return uint8_t((v * fade_num_ + fade_den_ / 2) / fade_den_); };
    c = Rgb{scale(c.r), scale(c.g), scale(c.b)};
  }
  return p;
}

std::optional<std::pair<int, int>> Runtime::take_cursor_warp() {
  auto w = cursor_warp_;
  cursor_warp_.reset();
  return w;
}

}  // namespace tg
