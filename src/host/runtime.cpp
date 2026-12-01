#include "host/runtime.h"

#include <array>
#include <cctype>
#include <string>
#include <utility>
#include <vector>

#include "core/span.h"
#include "host/commands_input.h"
#include "host/commands_runtime.h"
#include "host/commands_sound.h"

namespace tg {

namespace {

std::string lower_name(std::string s) {
  for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

}  // namespace

Runtime::Runtime(Services& services, std::string data_dir)
    : services_(services),
      data_dir_(std::move(data_dir)),
      vm_(ds_,
          [this](uint16_t i, uint16_t& type) -> std::vector<uint8_t>* {
            return slots_ ? slots_->code(i, type) : nullptr;
          }),
      texts_(strings_, ds_),
      plugins_(PluginContext{ds_, this, [this](std::string_view t) { trace(t); }, &strings_,
                             services_.save_dir, data_dir_, {}, {}}) {
  plugins_.context().run_msg = [this](uint16_t script, Span<const int16_t> args) {
    return vm_.run_message(script, args, 0x20);
  };
  plugins_.context().aborted = [this] { return vm_.aborted(); };
  clock_.now = [this] { return now_; };
  texts_.set_rasterizer(services_.text);
  install_string_commands(vm_, strings_, services_.ini ? *services_.ini : own_ini_);
  install_core_builtins(vm_, strings_);
  install_runtime_commands(vm_, *this);
  install_input_commands(vm_, *this);
  install_sound_commands(vm_, *this);
  vm_.set_plugin_caller(
      [this](uint16_t fid, Span<int16_t> args) { return plugins_.call(fid, args); });
}

Runtime::~Runtime() { close_scene(); }

void Runtime::run_word(uint16_t script) { vm_.run(uint16_t(ds_.value(script))); }

// A script call with frame byte 0: the arguments overwrite the base frame's first locals.
void Runtime::run_message(const RunMessage& m) {
  const std::array<int16_t, 2> args{ds_.value(m.a1), ds_.value(m.a2)};
  vm_.run(uint16_t(ds_.value(m.script)), Span<const int16_t>(args.data(), m.argc()), 0);
}

// SPRITEHITDETECT(same_level, hidden, hidden, ...): always the pixel test.
bool Runtime::contact_hit(const Contact& c) {
  const Sprite* a = slots_->sprite(uint16_t(ds_.value(c.a)));
  const Sprite* b = slots_->sprite(uint16_t(ds_.value(c.b)));
  if (!a || !b) return false;
  if (c.same_level && a->level != b->level) return false;
  if (!a->visible && !c.hidden_a) return false;
  if (!b->visible && !c.hidden_b) return false;
  return world_.hit_detect(*a, *b, true);
}

// The app's clock can be behind the runtime's after a synchronous fade, which moves now_ on by
// one fade pass (kFadePassUs) a step. The time never goes back (TimerList and SilentAudio
// subtract pause times).
void Runtime::advance_time(uint32_t now) {
  if (int32_t(now - now_) > 0) now_ = now;
}

void Runtime::service(uint32_t now) {
  from_queue_ = false;
  advance_time(now);
  if (vm_.aborted() || !slots_ || fading_) return;
  deliver_input();  // one event a fade left in the queue
  if (vm_.aborted() || !slots_) return;
  if (running_ && !paused_) tick(now_);
  deliver_audio();
  // The messages posted until now, from the window procedure: the running/paused gate does not
  // apply. Later posts (made while handling these) wait for the next service.
  handle_posted();
}

// WM 0x4C8 (LINK) and WM 0x4C9 (scene change) in the order they were posted.
void Runtime::handle_posted() {
  const uint32_t end = post_seq_;
  while (!posted_.empty() && int32_t(posted_.front().second - end) < 0) {
    if (vm_.aborted() || !slots_) return;
    const uint16_t msg = posted_.front().first;
    posted_.pop_front();
    if (msg == kMsgLink) {
      if (reg_.link != 0) {
        run_word(reg_.link);
        world_.animate(now_);
        reg_.link = 0;  // only now: a LINK made by the linked script is lost
      }
    } else if (pending_scene_) {
      perform_scene_change();
    }
  }
}

// The original keeps the messages in the Windows queue during a fade and, once it is over, runs
// RTSERVICE after each one: so one event per service. A script an event starts (a TEXTFOCUS, a
// click rect) has run before the next event is delivered, and the run queue never takes a burst.
void Runtime::deliver_input() {
  if (queued_input_.empty()) return;
  const auto [e, t] = queued_input_.front();
  queued_input_.erase(queued_input_.begin());
  from_queue_ = true;  // what is still queued came after this event
  on_event(e, t);
}

bool Runtime::has_queued_input() const {
  return !queued_input_.empty() && !fading_ && slots_ && !vm_.aborted();
}

// WM 0x52C (in the window procedure): lParam 0 releases the resource, else
// it queues the target with the wave's handle as raw words (script 0, wParam, lParam).
void Runtime::deliver_audio() {
  std::vector<Completion> done;
  done.swap(completions_);
  for (const Completion& c : done) {
    if (vm_.aborted() || !slots_) return;
    if (c.target == 0)
      slots_->unload(c.res);
    else
      post_raw(c.target, constant_word(int16_t(c.res)), 0);
  }
}

void Runtime::tick(uint32_t now) {
  world_.animate(now);
  // SPRITEANIMATE calls AUDIOSERVICE (its service proc); the 0x52C messages it posts reach the
  // window procedure after RTSERVICE, so their run messages wait for the next tick's drain.
  audio().poll(now, completions_);
  plugins_.service();

  if (reg_.idle.due(now)) {
    post_raw(reg_.idle.script, 0, 0);
    reg_.idle.script = 0;
  }
  reg_.timers.service(now, [this](uint16_t script) { run_word(script); });
  reg_.contacts.service([this](const Contact& c) { return contact_hit(c); },
                        [this](const Contact& c) {
                          post_raw(c.script, c.a1, c.a2);
                          return !vm_.aborted();
                        });

  reg_.queue.drain([this](const RunMessage& m) { run_message(m); });
}

void Runtime::post(uint16_t script, int16_t a1, int16_t a2) {
  post_raw(constant_word(int16_t(script)), constant_word(a1), constant_word(a2));
}

void Runtime::post_raw(uint16_t script, uint16_t a1, uint16_t a2) {
  if (!reg_.queue.post(script, a1, a2)) vm_.fatal(0x70, "too many run messages");
}

void Runtime::post_link(uint16_t script) {
  link(script ? constant_word(int16_t(script)) : uint16_t(0));
}

void Runtime::link(uint16_t word) {
  if (link_posts_) request_link();
  reg_.link = word;
}

void Runtime::note_input(uint32_t now) {
  advance_time(now);
  reg_.idle.note_input(now);  // from the event's own time, which may be behind
}

// With +0x12 set the original also destroys the
// topmost sprite and its wave and MIDI. Only a sprite def with the palette
// flag +0x14 becomes that sprite, and none in the data has it, so there is nothing to destroy.
void Runtime::request_scene(const std::string& file, bool destroy_top, bool go_back) {
  if (go_back && lower_name(scene_name_) == lower_name(prev_scene_name_)) {
    quit_ = true;
    return;
  }
  pending_scene_ = SceneRequest{go_back ? prev_scene_name_ : file, destroy_top, vm_.current_res(),
                                vm_.current_off()};
  post_message(kMsgScene);
  audio().clear_notifications();
  link_posts_ = destroy_top;
  reg_.keys.fill(KeySlots{});
  reg_.on_activate = 0;
  drag_ = 0;
}

void Runtime::request_exit() {
  if (next_scene_.empty())
    quit_ = true;
  else
    request_scene(next_scene_, true, false);
}

}  // namespace tg
