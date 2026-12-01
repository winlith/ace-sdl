// The runtime host: owns the VM, the sprite world and the current scene,
// and drives them from service(now). Nothing here reads a real clock.
#pragma once

#include <array>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/clock.h"
#include "core/event.h"
#include "core/result.h"
#include "gfx/palette.h"
#include "host/registries.h"
#include "host/slots.h"
#include "res/cache.h"
#include "res/resfile.h"
#include "services/audio.h"
#include "services/ini.h"
#include "services/plugins.h"
#include "services/text.h"
#include "services/text_raster.h"
#include "sprite/world.h"
#include "vm/data_segment.h"
#include "vm/strings.h"
#include "vm/vm.h"

namespace tg {

// Time of one fade pass. The original's fade loop is untimed; 1330 µs makes a
// speed-100 fade (100 passes) last 133 ms, matching it on the user's Pentium II 300 (86Box),
// chosen by eye. The core's clock and the app's pacing both use it (via Services::fade_pass_us).
constexpr uint32_t kFadePassUs = 1330;

struct Services {
  IAudio* audio = nullptr;  // null: a SilentAudio of the Runtime
  IniFile* ini = nullptr;  // null: an in-memory profile
  // Renders text objects (type 19) into cel bitmaps; null: text objects have no pixels.
  ITextRasterizer* text = nullptr;
  std::function<void(std::string_view)> trace;
  // fileio's module directory for the files scripts write (saves, "save\", "c:\temp"); the
  // game's own files stay readable from the data dir. Empty: scripts cannot write files.
  std::string save_dir;
  // Time one fade pass takes, in microseconds; tests override it. The runtime's clock moves on by
  // this per pass, the microseconds accumulated within a fade so they do not drift.
  uint32_t fade_pass_us = kFadePassUs;
  // Called after each step of a fade (the original fades synchronously), with the
  // runtime's time. The app paces the step (fade_pass_us) and shows the frame when a refresh has
  // passed; the runtime then moves its own time on by fade_pass_us for the next step. Input events the
  // hook passes to on_event during a fade are queued until it ends. The hook may call
  // request_quit(), which ends the fade; it must not call service().
  std::function<void(uint32_t now)> fade_step;
};

// NEWSCENE / EXIT, waiting for the host to perform it.
struct SceneRequest {
  std::string file;
  bool destroy_top = false;  // +0x12: drop the topmost sprite and the cached wave and MIDI
  uint16_t res = 0, off = 0;  // the requesting command, where a failed change is reported
};

// One scene's cache record: g0..g5000 and the string
// variables, saved when the scene is left and restored when it is entered again.
struct SceneContext {
  std::array<int16_t, DataSegment::kSceneVars> vars{};
  std::vector<std::string> strings;
};

// A palette fade in progress: `steps` is the speed.
struct Fade {
  bool in = false;
  int step = 0, steps = 0;
};

class Runtime {
 public:
  // `services` must outlive the Runtime.
  Runtime(Services& services, std::string data_dir);
  ~Runtime();
  Runtime(const Runtime&) = delete;
  Runtime& operator=(const Runtime&) = delete;

  // RTSCENEIN: the first scene. Resets the system variables, the scene cache and
  // the host state, loads the file (case-insensitive, in the data dir), runs resource #0 and
  // starts the fade-in. No script may be running. A fatal script error is also returned here.
  Status start_scene(const std::string& file);
  // The deferred scene change: performs the pending NEWSCENE/EXIT at once: saves this scene's
  // context, fades out, unloads everything, loads the new scene and fades in. service() calls it
  // in posting order after the tick. It does nothing while a script runs.
  void perform_scene_change();

  // FADEIN/FADEOUT: speed 0 or above 100 means 100. During a scene's
  // start script a fade-out only cancels the automatic fade-in. The fade is synchronous, as in
  // the original: each step moves the runtime's time on by Services::fade_pass_us, animates the sprites, polls
  // the audio and calls Services::fade_step; the caller continues when the fade is done.
  void fade_in(uint16_t speed);
  void fade_out(uint16_t speed);
  bool fading() const { return fading_; }
  // The master palette (SPRITESETPALETTE) and what the display shows: indices 10..245 multiplied
  // by the fade level, the Windows colours unchanged.
  const Palette& scene_palette() const { return world_.palette; }
  Palette shown_palette() const;

  // One RTSERVICE tick, gated on running and not paused, then the messages the original would
  // handle right after it. Those go through the window procedure, so the gate does not stop them.
  // A `now` behind the runtime's time (after a fade) leaves the time as it is.
  // At most one event a fade left in the queue is delivered first: call it again while
  // has_queued_input() to drain them, as the original services after every message.
  void service(uint32_t now);
  // Events from a fade are waiting and service() would deliver one.
  bool has_queued_input() const;
  // What scripts read as the time until the next service() (before the first one, for example).
  void set_time(uint32_t now) { now_ = now; }
  uint32_t now() const { return now_; }
  // The current scene's file name, as NEWSCENE/start_scene gave it; empty before one.
  const std::string& scene_name() const { return scene_name_; }

  // Queues a run message with argument values, as POST does: a value of 0 is an argument. Fatal
  // 0x70 when the queue is full.
  void post(uint16_t script, int16_t a1, int16_t a2);
  // The same with operand words, where 0 is no argument.
  void post_raw(uint16_t script, uint16_t a1, uint16_t a2);
  // RTLINK: stores the script and asks for the deferred run. 0 = none.
  void post_link(uint16_t script);
  // LINK: stores the operand word. It asks for the run only while the last NEWSCENE's +0x12 byte
  // is set; otherwise the script waits for a sprite's message 0x14.
  void link(uint16_t word);
  // WM 0x4C8 alone, which is what sprite message 0x14 posts: runs what LINK stored, if anything.
  void request_link() { post_message(kMsgLink); }
  // Any mouse or keyboard input pushes the idle deadline back.
  void note_input(uint32_t now);

  // One window message: mouse and key events, in the port's surface coordinates (input.cpp).
  void on_event(const Event& e, uint32_t now);
  // What the system cursor shows. Ids 3 and 4 block clicks.
  int cursor_id() const { return cursor_id_; }
  void set_cursor_id(int id) { cursor_id_ = id; }
  // GetKeyState(vk) < 0: keys and the mouse buttons (VK 1 and 2).
  bool key_held(int vk) const { return vk >= 0 && vk < 256 && held_[size_t(vk)]; }
  // A TEXTFOCUS field is being edited.
  bool text_input_active() const { return texts_.focus() != 0; }

  // Built-in 0x6F: leaves the sprite the old script entered, then checks the
  // sprite under the cursor. A value that is neither 0 nor a script changes nothing.
  void set_mouse_script(int16_t script);
  // What adding a browse entry does last: checks the entries against the cursor.
  void update_browse_at_cursor();
  // SETCURSORPOS: the cursor is at this script position from now on.
  void set_cursor_pos(int x, int y);
  // Where SETCURSORPOS asked the system cursor to go (client coordinates), once.
  std::optional<std::pair<int, int>> take_cursor_warp();

  bool dragging() const { return drag_ != 0; }
  uint16_t drag_word() const { return drag_; }  // the dragged sprite's id word
  void start_drag(uint16_t word) { drag_ = word; }  // the mouse position is the anchor as it is
  // SPRCURSOR on the dragged sprite, with the cursor as unmapped client coordinates.
  void drop_at_cursor() { end_drag(mouse_x_, mouse_y_); }

  // RTSERVICE's gate. start_scene sets running; a scene change does not.
  bool running() const { return running_; }
  void set_running(bool on) { running_ = on; }
  bool paused() const { return paused_; }
  void set_paused(bool on) { paused_ = on; }

  // NEWSCENE: `go_back` replaces `file` with the previous scene, or quits if there is none.
  void request_scene(const std::string& file, bool destroy_top, bool go_back);
  // EXIT: the SETNEXTSCENE file, else quit.
  void request_exit();
  void set_next_scene(std::string file) { next_scene_ = std::move(file); }
  const std::optional<SceneRequest>& pending_scene() const { return pending_scene_; }

  Vm& vm() { return vm_; }
  World& world() { return world_; }
  DataSegment& ds() { return ds_; }
  ResourceSlots& slots() { return *slots_; }  // needs a started scene
  Registries& registries() { return reg_; }
  IAudio& audio() { return services_.audio ? *services_.audio : own_audio_; }
  PluginRegistry& plugins() { return plugins_; }
  SceneStrings& strings() { return strings_; }
  ResFile& file() { return *file_; }  // needs a started scene
  // "svc <name> <args...>" to the trace hook.
  void trace(std::string_view line) const {
    if (services_.trace) services_.trace(line);
  }
  const std::optional<FatalError>& error() const { return vm_.error(); }
  bool quit_requested() const { return quit_ || vm_.aborted(); }
  // The player closed the window: every running script and a fade in progress stop at their
  // next command or step, and nothing runs afterwards. No fatal error is recorded.
  void request_quit() {
    quit_ = true;
    vm_.stop_all();
  }

 private:
  // scenes.cpp
  void close_scene();
  Status load_scene(const std::string& name);
  void enter_context(const std::string& name);
  void save_context();
  std::string resolve(const std::string& name) const;  // "" when missing
  void init_sysvars();
  void run_fade(bool in, int speed);
  void flush_click_and_key_input();

  // Window messages 0x4C8 (LINK) and 0x4C9 (scene change), handled in posting order.
  static constexpr uint16_t kMsgLink = 0x4C8, kMsgScene = 0x4C9;
  void post_message(uint16_t msg) { posted_.push_back({msg, post_seq_++}); }
  void handle_posted();
  void deliver_input();

  void advance_time(uint32_t now);  // now_ = max(now_, now), wrap-aware
  void tick(uint32_t now);
  void run_word(uint16_t script);
  void run_message(const RunMessage& m);
  void deliver_audio();
  bool contact_hit(const Contact& c);

  // input.cpp
  int16_t run_sync(uint16_t script, int16_t arg);
  bool allow_input(int16_t event);
  void map_cursor(int& x, int& y) const;
  void toggle_pause();
  void key_down(const Event& e);
  void key_up(int vk);
  void mouse_down(const Event& e);
  void mouse_up(const Event& e);
  void mouse_move();
  void click(int x, int y);
  void end_drag(int x, int y);
  bool update_mouse_sprite(int x, int y);
  void leave_mouse_sprite();
  void update_browse(int x, int y);
  void text_char(uint8_t c);
  void text_delete();         // VK_DELETE
  void end_text_entry(bool escape);
  void drop_queued_chars();   // drops the queued WM_CHAR messages

  Services& services_;
  std::string data_dir_;
  IniFile own_ini_{""};
  SilentAudio own_audio_;

  uint32_t now_ = 0;
  Clock clock_;
  DataSegment ds_;
  Vm vm_;
  World world_;
  SceneStrings strings_;
  TextObjects texts_;
  Registries reg_;
  PluginRegistry plugins_;
  std::vector<Completion> completions_;  // 0x52C messages waiting for the window procedure

  // The current scene; the slots point at the file and the cache.
  std::unique_ptr<ResFile> file_;
  std::unique_ptr<ResourceCache> cache_;
  std::unique_ptr<ResourceSlots> slots_;
  std::string scene_name_, prev_scene_name_;  // the current and the previous scene, as names
  std::map<std::string, SceneContext> contexts_;  // by lower-case name

  // Fades: faded out, fade in after the start script, in the start script.
  int fade_num_ = 0, fade_den_ = 1;  // the level last given to SPRITEFADEPALETTE
  bool faded_out_ = true;
  bool auto_fade_in_ = false;
  bool in_start_script_ = false;
  bool fading_ = false;
  // Input that arrived during a fade: it stays in the Windows queue until the fade is over.
  std::vector<std::pair<Event, uint32_t>> queued_input_;
  bool from_queue_ = false;  // this service pass delivered an event from queued_input_

  std::string next_scene_;  // kept across scenes
  std::optional<SceneRequest> pending_scene_;
  std::deque<std::pair<uint16_t, uint32_t>> posted_;  // message, sequence number
  uint32_t post_seq_ = 0;
  bool link_posts_ = true;  // kept across scenes
  bool quit_ = false;
  bool running_ = false;
  bool paused_ = false;

  int cursor_id_ = 1;
  int mouse_x_ = kOriginX, mouse_y_ = kOriginY;  // client coordinates; GetCursorPos reads these
  uint16_t drag_ = 0;
  int drag_x_ = 0, drag_y_ = 0;
  std::optional<std::pair<int, int>> cursor_warp_;
  std::array<bool, 256> held_{};
};

}  // namespace tg
