// The lists scripts register with the host.
// Script references are kept as raw operand words, as in the original: they are decoded when
// used, so a variable operand is read at that moment and word 0 means "none" or, where the
// original decodes it blindly, g0.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace tg {

// A value as an immediate operand word; values beyond +-30000 land in the variable bands.
constexpr uint16_t constant_word(int16_t v) { return uint16_t(v - 0x7531); }

struct ScriptTimer {
  uint16_t id = 0;
  uint16_t script = 0;  // operand word
  uint32_t due = 0, interval = 0;
  bool repeat = false;
};

// The script timers.
class TimerList {
 public:
  static constexpr size_t kMax = 20;

  // Replaces the timer with this id in place, or appends. False when the list is full.
  bool set(uint16_t id, uint16_t script, uint32_t delay, bool repeat, uint32_t now);
  void kill(uint16_t id);
  void clear();  // KILLTIMER all: the pause stays
  // Loading a scene: no timers, no pause, but the pause stamp stays.
  void reset_for_scene();
  void pause_shift(uint32_t dt);
  // pausetimers: resuming shifts by the time since the last pause, paused or not.
  void set_paused(bool on, uint32_t now);
  bool paused() const { return paused_; }

  // Fires due timers in list order. `run` may change the list: removals before or at the running
  // entry do not skip the next one, entries added now are reached in this pass.
  void service(uint32_t now, const std::function<void(uint16_t script)>& run);

  const std::vector<ScriptTimer>& entries() const { return timers_; }

 private:
  void remove(size_t i);

  std::vector<ScriptTimer> timers_;
  int cursor_ = 0;
  bool paused_ = false;
  uint32_t paused_at_ = 0;
};

// All three fields are operand words. A word of 0 is no argument and is not counted, so an a2
// behind a missing a1 is lost and a1 decodes as g0.
struct RunMessage {
  uint16_t script = 0, a1 = 0, a2 = 0;
  size_t argc() const { return size_t(a1 != 0) + size_t(a2 != 0); }
};

// The queue of posted script runs.
class RunQueue {
 public:
  static constexpr size_t kMax = 40;

  bool post(uint16_t script, uint16_t a1, uint16_t a2);  // false when full
  // Runs the records present now. They keep their slots until it ends, so posts made meanwhile
  // can overflow earlier than the count of waiting records suggests.
  void drain(const std::function<void(const RunMessage&)>& run);
  void clear() { msgs_.clear(); }
  size_t size() const { return msgs_.size(); }

 private:
  std::vector<RunMessage> msgs_;
};

// The idle timer (built-in 0x93).
struct IdleTimer {
  uint16_t script = 0;  // operand word, 0 = not armed
  uint32_t ms = 0, deadline = 0;

  void arm(uint16_t script_word, uint16_t period_ms, uint32_t now);
  void note_input(uint32_t now);
  // A plain compare: assumes no 32-bit ms wraparound (49.7 days of uptime).
  bool due(uint32_t now) const { return script != 0 && now >= deadline; }
};

struct Contact {
  uint16_t a = 0, b = 0;                // operand words, a <= b once listed
  uint16_t script = 0, a1 = 0, a2 = 0;  // operand words, see RunMessage
  bool keep = false;
  uint8_t hidden_a = 0, hidden_b = 0;  // the sprite may be hidden
  uint8_t same_level = 0;
};

// The contact list: an array that grows up to kMax.
class ContactList {
 public:
  static constexpr size_t kMax = 4640;  // the next 10-entry step would exceed 0xFDE8 bytes

  // Adds or updates the pair, in either order. False when the list cannot grow.
  bool set(Contact c);
  void remove(uint16_t a, uint16_t b);
  void clear();
  size_t size() const { return count_; }
  const Contact& at(size_t i) const { return store_[i]; }

  // Posts every hit; a non-keep entry is removed first. False from `post` ends the pass.
  // As in the original, a removal steps the index back but not the walking pointer: the entry
  // moved into the hole is skipped, the stale copy past the end is read, and a further removal
  // in that pass hits whatever the index names.
  void service(const std::function<bool(const Contact&)>& hit,
               const std::function<bool(const Contact&)>& post);

 private:
  int erase(int i);  // returns the index to continue from

  std::vector<Contact> store_;  // past count_: bytes of removed entries
  size_t count_ = 0;
};

// 13-byte records. `script` and `param` are operand words.
struct ClickRect {
  int16_t l = 0, t = 0, r = 0, b = 0;
  uint16_t script = 0, param = 0;
  bool disabled = false;
};

// 18-byte records; all but the rectangle are operand words, 0 = none.
struct BrowseEntry {
  int16_t l = 0, t = 0, r = 0, b = 0;
  uint16_t enter = 0, enter_param = 0, leave = 0, leave_param = 0;
  uint16_t sprite = 0;  // not 0: the sprite's pick test replaces the rectangle
};

// 11-byte records. Operand words, 0 = none.
struct KeySlots {
  uint16_t normal = 0, shift = 0, ctrl = 0, up = 0;
  bool disabled = false;
};

struct Registries {
  static constexpr size_t kMaxClickRects = 5000;  // the next record would exceed 0xFDE8 bytes
  static constexpr size_t kMaxBrowse = 80;

  TimerList timers;
  RunQueue queue;
  IdleTimer idle;
  ContactList contacts;
  uint16_t link = 0;             // LINK
  uint16_t on_activate = 0;      // ONACTIVATE
  uint16_t activate_script = 0;  // built-in 0x8E: called with -30000 + !active
  uint16_t mouse_script = 0;     // built-in 0x6F: the sprite browse script
  uint16_t hotspot_filter = 0;   // built-in 0x69: gates key-down, not hotspots
  uint16_t input_filter = 0;     // SETINPUTFILTER
  uint16_t mouse_sprite = 0;     // id word of the sprite the mouse script last entered
  uint16_t browse_current = 0;   // entry the cursor is in + 1
  uint16_t wave_hook = 0;        // built-in 0x97: posted (wave) after every PLAYWAVE
  std::vector<ClickRect> click_rects;
  std::vector<BrowseEntry> browse;
  std::array<KeySlots, 256> keys{};

  // What loading a scene resets. `link` and the timers' pause stamp stay.
  void clear();
};

}  // namespace tg
