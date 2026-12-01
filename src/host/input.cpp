// The input half of the window procedure. Left out, with where each would
// hook in:
// - joystick and keyboard-as-joystick: ahead of the PAUSE test in
//   key_down() and of everything in key_up(); mouse-as-joystick and combo patterns
//   at the top of the three mouse handlers;
// - RTSETINPUTHOOK: ahead of those in key_down() and key_up(). No shipped plugin sets it;
// - the Ctrl+Shift rubber-band capture tool, dropped from the port;
// - app activation, which gates mouse_move().
// Text entry (TEXTFOCUS): WM_CHAR goes to the focused field only, and so does a
// VK_DELETE key-down instead of key_down(); other keys still reach key_down(), whose table is
// skipped while a field is focused (the key-up table is not).
#include <algorithm>
#include <array>
#include <string>

#include "core/span.h"
#include "host/runtime.h"
#include "sprite/sprite_state.h"

namespace tg {

namespace {

constexpr int kVarButton = 5001, kVarMouseX = 5005, kVarMouseY = 5006, kVarClickX = 5007,
              kVarClickY = 5008, kVarDropX = 5009, kVarDropY = 5010;
constexpr int kVkPause = 0x13, kVkDelete = 0x2E;
constexpr int16_t kFilterDown = 1, kFilterUp = 2, kFilterMove = 4;  // input filter arguments
constexpr int kCursorBusy = 3, kCursorHidden = 4;

constexpr uint16_t kWord0 = constant_word(0), kWord1 = constant_word(1);

bool contains(const BrowseEntry& e, int x, int y) {
  return e.l <= x && x < e.r && e.t <= y && y < e.b;
}

}  // namespace

// Argument 1 is always passed, a 0 too. Returns what the script returned.
int16_t Runtime::run_sync(uint16_t script, int16_t arg) {
  const std::array<int16_t, 1> args{arg};
  return vm_.call_script(uint16_t(ds_.value(script)), Span<const int16_t>(args.data(), 1), 0);
}

// The input filter script's gate.
bool Runtime::allow_input(int16_t event) {
  return reg_.input_filter == 0 || run_sync(reg_.input_filter, event) != 0;
}

// Scroll is only added while zoomed, which nothing here can turn on:
// World::is_picked applies it to scrollable sprites, click and browse rects never see it.
void Runtime::map_cursor(int& x, int& y) const {
  x = mouse_x_ - kOriginX;
  y = mouse_y_ - kOriginY;
}

void Runtime::on_event(const Event& e, uint32_t now) {
  if (fading_) {  // the original is inside a synchronous fade: the message waits in the queue
    // Windows keeps one pending WM_MOUSEMOVE (made from the current position): only the latest
    // of consecutive moves survives. Nothing else is merged, dropped or reordered.
    if (e.type == Event::MouseMove && !queued_input_.empty() &&
        queued_input_.back().first.type == Event::MouseMove)
      queued_input_.back() = {e, now};
    else
      queued_input_.emplace_back(e, now);
    return;
  }
  switch (e.type) {
    case Event::KeyDown:
    case Event::KeyUp:
      if (e.vk >= 0 && e.vk < int(held_.size())) held_[size_t(e.vk)] = e.type == Event::KeyDown;
      break;
    case Event::MouseDown:
    case Event::MouseUp:
      if (e.button == 1 || e.button == 2) held_[size_t(e.button)] = e.type == Event::MouseDown;
      [[fallthrough]];
    case Event::MouseMove:
      mouse_x_ = e.x;
      mouse_y_ = e.y;
      break;
    case Event::Char:
      break;
    default:
      return;
  }
  note_input(now);
  if (!slots_ || vm_.aborted()) return;

  switch (e.type) {
    case Event::KeyDown:
      if (texts_.focus() != 0 && e.vk == kVkDelete)
        text_delete();
      else
        key_down(e);
      break;
    case Event::Char:
      if (texts_.focus() != 0) text_char(e.ch);
      break;
    case Event::KeyUp:
      key_up(e.vk);
      break;
    case Event::MouseDown:
      mouse_down(e);
      break;
    case Event::MouseUp:
      mouse_up(e);
      break;
    default:
      mouse_move();
      break;
  }
}

// The plugins' Pause callback follows the toggle, and the pause flag is what stops
// joystick capture. A pause script that returns non-zero keeps the state as it is.
void Runtime::toggle_pause() {
  const uint16_t script = vm_.reg1306();
  const bool next = !paused_;
  if (script == 0) {
    if (services_.trace) services_.trace("svc audiopause " + std::to_string(next ? 1 : 0));
    audio().pause(next, now_);
    // No pause script: the port's own gate stops the ticks, so movies must not come back late.
    // (With a script, its built-in 0x6C does the shift, as the original does.)
    if (slots_) slots_->pause_movies(next, now_);
  } else {
    if (run_sync(script, next ? 1 : 0) != 0) return;
    world_.animate(now_);
  }
  paused_ = next;
  plugins_.pause(next);
}

// The key that ends a pause falls through to the gate and the table like any other.
void Runtime::key_down(const Event& e) {
  if (e.vk == kVkPause) toggle_pause();
  if (paused_) return;
  if (reg_.hotspot_filter != 0 && run_sync(reg_.hotspot_filter, int16_t(e.vk)) == 0) return;
  if (texts_.focus() != 0 || e.vk < 0 || e.vk >= int(reg_.keys.size())) return;
  const KeySlots& k = reg_.keys[size_t(e.vk)];
  if (k.disabled) return;
  const uint16_t script = e.shift ? k.shift : e.ctrl ? k.ctrl : k.normal;
  if (script != 0) run_sync(script, int16_t(e.vk));
}

// Neither the gate script nor the disabled flag applies here.
void Runtime::key_up(int vk) {
  if (paused_ || vk < 0 || vk >= int(reg_.keys.size())) return;
  const uint16_t script = reg_.keys[size_t(vk)].up;
  if (script != 0) run_sync(script, int16_t(vk));
}

// The window procedure calls it only with a field focused. Nothing while paused.
// Enter and Escape end the field; Backspace erases; '@', Tab and the control
// characters other than LF are dropped without a beep. A failed edit beeps.
void Runtime::text_char(uint8_t c) {
  if (paused_ || texts_.focus() == 0) return;
  bool ok = true;
  if (c == 0x1B || c == 0x0D) {
    end_text_entry(c == 0x1B);
    return;
  } else if (c == 0x08) {
    ok = texts_.entry_erase(false);
  } else if ((c == 0x0A || c >= 0x20) && c != '@') {
    ok = texts_.entry_insert(c);
  }
  if (!ok) trace("svc messagebeep");
}

// VK_DELETE empties the field.
void Runtime::text_delete() {
  if (paused_ || texts_.focus() == 0) return;
  texts_.entry_erase(true);
}

// Ends the field and posts its run message.
void Runtime::end_text_entry(bool escape) {
  const EntryEnd end = texts_.end_entry(escape);
  if (end.script != 0) post_raw(end.script, end.a1, 0);
}

// PeekMessage(PM_REMOVE, WM_CHAR) until none is left: here, the ones a fade kept back. When the
// script runs for an event taken from that queue, what is left in it arrived later: the original
// makes a WM_CHAR when its key-down is dequeued, after this script, so those characters stay.
void Runtime::drop_queued_chars() {
  if (from_queue_) return;
  queued_input_.erase(std::remove_if(queued_input_.begin(), queued_input_.end(),
                                     [](const auto& q) { return q.first.type == Event::Char; }),
                      queued_input_.end());
}

// The sysvars come after the gates, so an ignored press does not touch them.
void Runtime::mouse_down(const Event& e) {
  if (e.button != 1 && e.button != 2) return;
  if (paused_ || cursor_id_ == kCursorBusy || cursor_id_ == kCursorHidden || drag_ != 0) return;
  int x, y;
  map_cursor(x, y);
  ds_.set(kVarButton, int16_t(e.button));
  ds_.set(kVarClickX, int16_t(x));
  ds_.set(kVarClickY, int16_t(y));
  if (allow_input(kFilterDown)) click(x, y);
}

// A sprite's script, else the rects. A draggable sprite only starts a drag: its disabled flag and
// click script do not count, and without a drag-start script the rects are still tried.
void Runtime::click(int x, int y) {
  uint16_t script = 0, a1 = 0, a2 = 0;
  if (const Sprite* s = world_.pick(x, y)) {
    a1 = constant_word(int16_t(s->id));
    const SpriteHotspot* h = slots_->hotspot(s->id);
    if (h && h->draggable) {
      drag_ = a1;
      drag_x_ = x;
      drag_y_ = y;
      script = h->drag_start;
    } else if (h && !h->disabled) {
      script = h->click;
      a2 = h->param;
    }
  }
  if (script == 0) {
    a1 = kWord0;
    a2 = 0;
    const auto& rects = reg_.click_rects;
    for (auto it = rects.rbegin(); it != rects.rend() && script == 0; ++it) {
      if (it->disabled || x < it->l || x >= it->r || y < it->t || y >= it->b) continue;
      script = it->script;
      a2 = it->param;
    }
  }
  if (script != 0) post_raw(script, a1, a2);
}

void Runtime::mouse_up(const Event& e) {
  if (e.button != 1 && e.button != 2) return;
  if (paused_ || !allow_input(kFilterUp) || drag_ == 0) return;
  int x, y;
  map_cursor(x, y);
  end_drag(x, y);
}

void Runtime::end_drag(int x, int y) {
  ds_.set(kVarDropX, int16_t(x));
  ds_.set(kVarDropY, int16_t(y));
  const SpriteHotspot* h = slots_->hotspot(uint16_t(ds_.value(drag_)));
  if (h && h->drop != 0) post_raw(h->drop, drag_, 0);
  drag_ = 0;
}

void Runtime::mouse_move() {
  int x, y;
  map_cursor(x, y);
  ds_.set(kVarMouseX, int16_t(x));
  ds_.set(kVarMouseY, int16_t(y));
  if (paused_ || !allow_input(kFilterMove) || cursor_id_ == kCursorHidden) return;

  if (drag_ != 0) {
    if (Sprite* s = slots_->sprite(uint16_t(ds_.value(drag_)))) {  // SPRITEOFFSET
      set_position(*s, x - drag_x_, y - drag_y_, true);
      offset_path(*s, x - drag_x_, y - drag_y_, false);
    }
    drag_x_ = x;
    drag_y_ = y;
    return;
  }
  if (reg_.mouse_script != 0 && update_mouse_sprite(x, y)) return;
  if (!reg_.browse.empty()) update_browse(x, y);
}

// True while the cursor is on a sprite.
bool Runtime::update_mouse_sprite(int x, int y) {
  const Sprite* s = world_.pick(x, y);
  if (!s) {
    if (reg_.mouse_sprite != 0) leave_mouse_sprite();
    return false;
  }
  const uint16_t id = constant_word(int16_t(s->id));
  if (reg_.mouse_sprite != id) {
    if (reg_.mouse_sprite != 0) leave_mouse_sprite();
    reg_.mouse_sprite = id;
    post_raw(reg_.mouse_script, id, kWord1);
  }
  return true;
}

void Runtime::leave_mouse_sprite() {
  post_raw(reg_.mouse_script, reg_.mouse_sprite, kWord0);
  reg_.mouse_sprite = 0;
}

void Runtime::set_mouse_script(int16_t script) {
  if (script != 0 && slots_->type(uint16_t(script)) != 17) return;
  if (reg_.mouse_script != 0 && reg_.mouse_sprite != 0) leave_mouse_sprite();
  if (script == 0) {
    reg_.mouse_script = 0;
    return;
  }
  reg_.mouse_script = constant_word(script);
  int x, y;
  map_cursor(x, y);
  update_mouse_sprite(x, y);
}

// The last entry that holds the point is current. Leave and enter both get 0 or 1
// as argument 1 and the entry's param as argument 2.
void Runtime::update_browse(int x, int y) {
  int hit = int(reg_.browse.size()) - 1;
  for (; hit >= 0; hit--) {
    const BrowseEntry& e = reg_.browse[size_t(hit)];
    if (e.sprite == 0) {
      if (contains(e, x, y)) break;
    } else if (const Sprite* s = slots_->sprite(uint16_t(ds_.value(e.sprite)))) {
      if (world_.is_picked(*s, x, y)) break;
    }
  }
  const int old = int(reg_.browse_current) - 1;
  if (hit == old) return;
  if (old >= 0 && reg_.browse[size_t(old)].leave != 0) {
    post_raw(reg_.browse[size_t(old)].leave, kWord0, reg_.browse[size_t(old)].leave_param);
    if (vm_.aborted()) return;
  }
  reg_.browse_current = 0;
  if (hit < 0) return;
  const BrowseEntry& e = reg_.browse[size_t(hit)];
  if (e.enter != 0) {
    post_raw(e.enter, kWord1, e.enter_param);
    if (vm_.aborted()) return;
  }
  reg_.browse_current = uint16_t(hit + 1);
}

void Runtime::update_browse_at_cursor() {
  int x, y;
  map_cursor(x, y);
  update_browse(x, y);
}

// The real cursor is not moved here, nor does the move message Windows would send follow: the app
// takes the warp (take_cursor_warp) and moves the system cursor.
void Runtime::set_cursor_pos(int x, int y) {
  ds_.set(kVarMouseX, int16_t(x));
  ds_.set(kVarMouseY, int16_t(y));
  mouse_x_ = x + kOriginX;
  mouse_y_ = y + kOriginY;
  cursor_warp_ = std::make_pair(mouse_x_, mouse_y_);
  if (services_.trace)
    services_.trace("svc setcursorpos " + std::to_string(x) + ' ' + std::to_string(y));
}

}  // namespace tg
