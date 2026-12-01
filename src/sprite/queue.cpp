#include "sprite/queue.h"

#include <initializer_list>
#include <vector>

#include "sprite/sprite_state.h"

namespace tg {

namespace {

constexpr size_t kIdle = SIZE_MAX;

// Record sizes by op; 0 = not a record. Ops 2 and 21
// are variable-length.
constexpr uint8_t kRecordSize[24] = {0, 10, 0, 2, 2, 30, 8, 10, 2, 24, 8, 6,
                                     8, 4,  4, 4, 8, 6,  4, 4,  2, 0, 18, 12};

// Op 6 loops whose bodies hold no other record would spin forever in the original.
constexpr int kMaxLoopJumps = 1 << 20;
// Chaining ops (7, 12, 13, 15, 16, 17) dispatch the next record recursively.
constexpr int kMaxChain = 1000;

uint16_t rd16(const uint8_t* p) { return uint16_t(p[0] | (p[1] << 8)); }

// One record of the sprite's queue. Word reads/writes outside it are ignored (read 0), and
// so is every access once the record stops being current: a callback may have emptied or
// replaced the queue, or moved pc.
class Rec {
 public:
  Rec(Sprite& s, size_t off, size_t len) : s_(s), off_(off), len_(len), gen_(s.queue_gen) {}
  bool valid() const {
    return s_.queue_gen == gen_ && s_.pc == off_ && off_ + len_ <= s_.queue.size();
  }
  uint16_t operator[](size_t i) const {
    return 2 * i + 2 <= len_ && valid() ? rd16(s_.queue.data() + off_ + 2 * i) : 0;
  }
  void set(size_t i, int v) {
    if (2 * i + 2 > len_ || !valid()) return;
    s_.queue[off_ + 2 * i] = uint8_t(v);
    s_.queue[off_ + 2 * i + 1] = uint8_t(uint16_t(v) >> 8);
  }

 private:
  Sprite& s_;
  size_t off_, len_;
  uint32_t gen_;
};

size_t size_at(const Sprite& s, size_t off) {
  if (off >= s.queue.size()) return 0;
  return record_size(s.queue.data() + off, s.queue.size() - off);
}

uint16_t encode(int16_t v) { return uint16_t(v - 0x7531); }

// The original's repaint, without painting: the sprite is only invalidated.
void repaint(Sprite& s) {
  s.queue_moved = false;
  invalidate(s);
}

// SPRITESETMOTION / SPRITESETSPEED: store the period, restart both deadlines from now.
void set_motion(Sprite& s, uint32_t period, uint32_t now) {
  s.motion_period = period;
  s.next_speed = now + s.speed_period;
  s.next_motion = now + period;
}

void set_speed(Sprite& s, uint32_t period, uint32_t now) {
  s.speed_period = period;
  s.next_speed = now + period;
  s.next_motion = now + s.motion_period;
}

// The next record of the queue.
size_t next_record(Sprite& s) {
  size_t p = 0;
  if (s.pc != kIdle) {
    const size_t sz = size_at(s, s.pc);
    if (sz == 0) return kIdle;
    p = s.pc + sz;
  }
  // Op 6 = {6, remaining, count, target}: w[1] counts down and is reloaded from w[2].
  for (int jumps = 0;;) {
    const size_t sz = size_at(s, p);
    if (sz == 0) return kIdle;  // past the end, truncated or unknown
    uint8_t* r = s.queue.data() + p;
    if (rd16(r) != 6) return p;
    const uint16_t remaining = rd16(r + 2);
    if (s.break_loops || remaining == 1) {
      r[2] = r[4];
      r[3] = r[5];
      p += sz;
      continue;
    }
    if (remaining != 0) {
      r[2] = uint8_t(remaining - 1);
      r[3] = uint8_t((remaining - 1) >> 8);
    }
    if (++jumps > kMaxLoopJumps) return kIdle;
    p = rd16(r + 6);
  }
}

// Pixel mode, nsteps = ceil(max(|dx|, |dy|) / max(1, nsteps)).
void pixel_steps(Rec& r) {
  const int16_t x0 = int16_t(r[6]), y0 = int16_t(r[7]), tx = int16_t(r[8]), ty = int16_t(r[9]);
  const uint16_t dx = uint16_t(x0 < tx ? tx - x0 : x0 - tx);
  const uint16_t dy = uint16_t(y0 < ty ? ty - y0 : y0 - ty);
  const uint16_t m = dx > dy ? dx : dy;
  const uint16_t div = r[11] ? r[11] : 1;
  r.set(11, m / div + (m % div != 0));
}

// Returns the dispatch result: true only without a message proc.
bool call_message_proc(World& w, Sprite& s, size_t len, uint32_t now) {
  if (!w.message_proc()) return true;
  if (!w.messages_enabled() || w.in_message_proc) return false;
  const std::vector<uint8_t> copy(s.queue.begin() + std::ptrdiff_t(s.pc),
                                  s.queue.begin() + std::ptrdiff_t(s.pc + len));
  w.in_message_proc = true;
  s.enabled = false;
  s.in_callback = true;
  s.pending_advance = true;
  const World::MessageProc proc = w.message_proc();  // the proc may replace itself
  proc(s, copy.data(), copy.size());
  w.in_message_proc = false;
  if (!s.removed && s.in_callback) {
    s.enabled = true;
    s.in_callback = false;
    if (s.pending_advance) advance(w, s, now);
    s.pending_advance = false;
  }
  return false;
}

// After the proc: the frame becomes the sprite's single bitmap, the bounds are
// recomputed (the size and hot spot change from frame to frame), the sprite is shown and repainted.
void deliver_frame(Sprite& s, const Bitmap& f) {
  const BitmapView v{&f, f.hdr.flags, f.hdr.hot_x, f.hdr.hot_y};
  s.parts.assign(1, Part{v, 0, 0});
  s.parts_valid = true;
  s.bounds = compute_bounds(s);
  s.visible = true;
  s.update_pending = false;
  repaint(s);
}

// Word 1 of the record is the movie resource, word 2 the "claimed" mark
// the original keeps in the record's handle field.
bool call_movie_proc(World& w, Sprite& s, Rec& r, uint32_t now) {
  if (!w.movie_proc) return true;
  const uint16_t ref = uint16_t(decode_value(w, r[1]));
  s.enabled = false;
  s.in_callback = true;
  MovieDelivery d;
  bool claimed = true;
  if (r[2] == 0) {
    r.set(2, 1);
    claimed = !w.movie_claim || w.movie_claim(s, ref);
  }
  if (claimed) d = w.movie_proc(s, ref, now);
  if (s.removed || !s.in_callback) return false;
  s.enabled = true;
  s.in_callback = false;
  if (!d.playing) return true;
  if (d.frame) deliver_frame(s, *d.frame);
  return false;
}

bool play_cels(World& w, Sprite& s, Rec& r, uint32_t now) {
  if (now < s.next_motion) return false;  // assumes no 32-bit ms wrap (49.7 days of uptime)
  if (r[3] != 0) {
    if (r[4] != 0xFFFF) s.motion_period = uint16_t(decode_value(w, r[4]));
    reschedule(s.next_motion, s.motion_period, s.fixed_rate, now);
    s.parts_valid = false;
    s.update_pending = true;
    s.visible = true;
    repaint(s);  // may fire the cel callback
    if (s.removed || !r.valid()) return false;
    r.set(3, r[3] - 1);
    if (r[3] != 0 || s.motion_period != 0) return false;
  }
  return true;
}

bool frame(World& w, Sprite& s, Rec& r, uint32_t now) {
  if (now < s.next_motion) return false;
  if (r[2] != 0) return true;
  if (r[1] != 0xFFFF) s.motion_period = uint16_t(decode_value(w, r[1]));
  reschedule(s.next_motion, s.motion_period, s.fixed_rate, now);
  std::vector<Part> parts;
  for (size_t i = 0; i < r[3]; i++) {
    const uint16_t cel = uint16_t(decode_value(w, r[4 + i]));
    if (cel == 0xFFFF) continue;
    if (cel >= s.cels.size() || cel >= s.views.size() || !s.views[cel].bmp) return true;
    if (parts.size() < 10) parts.push_back(Part{s.views[cel], 0, 0});
  }
  s.parts = std::move(parts);
  s.parts_valid = true;
  s.bounds = compute_bounds(s);
  s.visible = true;
  r.set(2, 1);
  s.update_pending = false;
  if (!fire_cel_callback(s) || !r.valid()) return false;
  repaint(s);
  if (s.removed || !r.valid()) return false;
  return s.motion_period == 0;
}

bool move_step(World& w, Sprite& s, Rec& r, uint32_t now) {
  bool cycled = false;
  if (s.animating && now >= s.next_motion) {
    s.update_pending = true;
    reschedule(s.next_motion, s.motion_period, s.fixed_rate, now);
    cycled = true;
  }
  if (now < s.next_speed) {
    if (cycled) repaint(s);
    return false;
  }
  reschedule(s.next_speed, s.speed_period, s.fixed_rate, now);
  set_position(s, decode_value(w, r[2]), decode_value(w, r[3]), r[1] != 0);
  if (s.removed || !r.valid()) return false;
  repaint(s);
  return !s.removed && r.valid();
}

// Straight and curved paths, one step per tick.
bool path_tick(Sprite& s, Rec& r, bool curve, uint32_t now) {
  if (now < s.next_speed) {
    if (s.animating && now >= s.next_motion) {
      s.update_pending = true;
      reschedule(s.next_motion, s.motion_period, s.fixed_rate, now);
      repaint(s);
    }
    return false;
  }
  reschedule(s.next_speed, s.speed_period, s.fixed_rate, now);
  if (s.animating && now >= s.next_motion) {
    s.update_pending = true;
    reschedule(s.next_motion, s.motion_period, s.fixed_rate, now);
  }
  const size_t step_i = curve ? 13 : 10, n_i = curve ? 14 : 11;
  r.set(step_i, r[step_i] + 1);
  const uint16_t step = r[step_i], n = r[n_i];
  if (step <= n) {
    const Point p = curve ? curve_step({int16_t(r[7]), int16_t(r[8])}, {int16_t(r[9]), int16_t(r[10])},
                                       {int16_t(r[11]), int16_t(r[12])}, step, n)
                          : line_step({int16_t(r[6]), int16_t(r[7])}, {int16_t(r[8]), int16_t(r[9])}, step, n);
    set_position(s, p.x, p.y);
    if (s.removed || !r.valid()) return false;
    repaint(s);
    if (s.removed || !r.valid()) return false;
  }
  return step >= n;
}

// Flips (live or shadow) and an optional relative move.
void flip(World& w, Sprite& s, const Rec& r) {
  bool& fx = s.live ? s.flip_x : s.shadow_flip_x;
  bool& fy = s.live ? s.flip_y : s.shadow_flip_y;
  const bool ox = fx, oy = fy;
  fx = decode_value(w, r[1]) != 0;
  fy = decode_value(w, r[2]) != 0;
  const int16_t dx = decode_value(w, r[3]), dy = decode_value(w, r[4]);
  if (dx == 0 && dy == 0) {
    if (fx == ox && fy == oy) return;
  } else {
    set_position(s, dx, dy, true);
  }
  if (s.live) s.bounds = compute_bounds(s);
  s.queue_moved = true;
}

bool dispatch_at(World& w, Sprite& s, uint32_t now, int depth);

// The tail shared by ops 13, 16 and 17: advance, then run the next record now.
bool chain(World& w, Sprite& s, uint32_t now, int depth) {
  if (!advance(w, s, now)) return true;
  if (depth >= kMaxChain) return false;
  return dispatch_at(w, s, now, depth + 1);
}

// The tail of ops 7 and 12: a moved sprite repaints and waits for the next tick.
bool chain_moved(World& w, Sprite& s, uint32_t now, int depth) {
  advance(w, s, now);
  if (s.queue_moved) {
    repaint(s);
    return false;
  }
  if (s.pc == kIdle) return false;
  s.next_motion = 0;
  if (depth >= kMaxChain) return false;
  return dispatch_at(w, s, now, depth + 1);
}

bool dispatch_at(World& w, Sprite& s, uint32_t now, int depth) {
  if (s.removed || s.pc == kIdle) return false;
  const size_t sz = size_at(s, s.pc);
  if (sz == 0) {
    empty_queue(s);
    return false;
  }
  Rec r(s, s.pc, sz);
  switch (r[0]) {
    case 1:
      set_live(s, true);
      return play_cels(w, s, r, now);
    case 2:
      if (!s.live) s.parts_valid = false;
      set_live(s, true);
      return frame(w, s, r, now);
    case 4:
      comp_to_background(w, s, false);
      return !s.removed;
    case 5:
      set_live(s, true);
      return path_tick(s, r, true, now);
    case 7:
      flip(w, s, r);
      return chain_moved(w, s, now, depth);
    case 8:
      hide(s);
      return true;
    case 9:
      set_live(s, true);
      return path_tick(s, r, false, now);
    case 10:
      set_live(s, true);
      return move_step(w, s, r, now);
    case 11:
      if (r[2] == 0) {
        r.set(2, 1);
        reschedule(s.next_motion, uint16_t(decode_value(w, r[1])), s.fixed_rate, now);
        return false;
      }
      return now >= s.next_motion;
    case 12:
      set_position(s, decode_value(w, r[1]), decode_value(w, r[2]), r[3] != 0);
      if (s.removed) return false;
      s.queue_moved = true;
      return chain_moved(w, s, now, depth);
    case 13:
      s.fixed_rate = (r[1] & 1) != 0;
      s.next_speed = s.next_motion = 0;
      return chain(w, s, now, depth);
    case 14:
      set_live(s, (r[1] & 1) != 0);
      repaint(s);
      return true;
    case 15:
      set_motion(s, uint16_t(decode_value(w, r[1])), now);
      return chain(w, s, now, depth);
    case 16:
      set_range(s, uint16_t(decode_value(w, r[3])), uint16_t(decode_value(w, r[2])),
                uint16_t(decode_value(w, r[1])));
      return chain(w, s, now, depth);
    case 17:
      set_speed(s, uint16_t(decode_value(w, r[1])), now);
      if (r[2] != 0) set_motion(s, uint16_t(decode_value(w, r[2])), now);
      return chain(w, s, now, depth);
    case 18:
      show(s, r[1]);
      repaint(s);
      return true;
    case 20:
    case 22:
      if (!w.in_message_proc) call_message_proc(w, s, sz, now);
      return false;
    case 21:
      return call_message_proc(w, s, sz, now);
    case 23:
      set_live(s, true);
      return call_movie_proc(w, s, r, now);
    default:  // 3, 6, 19
      return true;
  }
}

// Drop the records but keep the timers.
void reset_queue(Sprite& s) {
  s.queue.clear();
  s.queue_gen++;
  s.pc = kIdle;
  s.break_loops = false;
  s.pending_advance = false;
}

// Append a record of `words` (padded to `bytes`); returns its offset.
size_t append(Sprite& s, std::initializer_list<uint16_t> words, size_t bytes = 0) {
  const size_t off = s.queue.size();
  const size_t op = *words.begin();
  if (bytes == 0) bytes = op < 24 ? kRecordSize[op] : 0;
  s.queue.resize(off + bytes, 0);
  size_t i = 0;
  for (uint16_t v : words) {
    if (2 * i + 2 > bytes) break;
    s.queue[off + 2 * i] = uint8_t(v);
    s.queue[off + 2 * i + 1] = uint8_t(v >> 8);
    i++;
  }
  return off;
}

void put(Sprite& s, size_t off, size_t i, int v) {
  s.queue[off + 2 * i] = uint8_t(v);
  s.queue[off + 2 * i + 1] = uint8_t(uint16_t(v) >> 8);
}

// Post: start an idle queue (the new record is its first).
void start_if_idle(World& w, Sprite& s, uint32_t now) {
  if (s.pc == kIdle) advance(w, s, now);
}

// Run the record at `off` now; empty the queue if it completes.
void run_now(World& w, Sprite& s, size_t off, uint32_t now) {
  s.pc = off;
  if (dispatch_at(w, s, now, 0) && !s.removed) empty_queue(s);
}

void message(World& w, Sprite& s, Span<const int16_t> m, bool send, uint32_t now) {
  if (m.empty()) return;
  World::Hold hold(w);
  const size_t count = m.size() + 1;  // the original counts the sprite too
  auto a = [&](size_t i) -> int16_t { return i + 1 < m.size() ? m[i + 1] : 0; };
  auto has = [&](size_t i) { return i + 1 < m.size(); };
  switch (m[0]) {
    case 1: {
      if (send) reset_queue(s);
      if (!send) {
        append(s, {1, encode(a(0)), encode(a(1)), 0, encode(a(2))});
        start_if_idle(w, s, now);
      } else {
        const size_t off = append(s, {1, uint16_t(a(0)), uint16_t(a(1)), 0, uint16_t(a(2))});
        put(s, off, 3, set_range(s, uint16_t(a(1)), uint16_t(a(0)), uint16_t(a(0))));
        run_now(w, s, off, now);
      }
      break;
    }
    case 2: {
      if (count < 5 || count > 13) break;
      if (send) reset_queue(s);
      const size_t n = count - 3;
      const size_t off = append(s, {2}, (count + 1) * 2);
      for (size_t i = 0; i < n; i++) put(s, off, 4 + i, encode(a(i)));
      put(s, off, 1, encode(a(n)));
      put(s, off, 3, int(n & 0xFF));
      if (send)
        run_now(w, s, off, now);
      else
        start_if_idle(w, s, now);
      break;
    }
    case 3:
      if (!send) s.loop_target = uint32_t(s.queue.size());
      break;
    case 4:
      if (!send) {
        append(s, {4});
        start_if_idle(w, s, now);
      } else {
        comp_to_background(w, s, false);
      }
      break;
    case 5: {
      if (send) reset_queue(s);
      const size_t off = append(s, {5});
      if (!send) {
        for (size_t i = 0; i < 4; i++) put(s, off, 3 + i, encode(a(i)));
        put(s, off, 1, encode(a(4)));
        put(s, off, 2, a(5) != 0);
        start_if_idle(w, s, now);
      } else {
        const int dx = a(5) != 0 ? s.x : 0, dy = a(5) != 0 ? s.y : 0;
        put(s, off, 7, s.x);
        put(s, off, 8, s.y);
        put(s, off, 9, a(0) + dx);
        put(s, off, 10, a(1) + dy);
        put(s, off, 11, a(2) + dx);
        put(s, off, 12, a(3) + dy);
        put(s, off, 14, a(4));
        put(s, off, 13, 0);
        run_now(w, s, off, now);
      }
      break;
    }
    case 6:
      if (!send) {
        append(s, {6, uint16_t(a(0)), uint16_t(a(0)), uint16_t(s.loop_target)});
        start_if_idle(w, s, now);
      }
      break;
    case 7:
      if (!send) {
        append(s, {7, encode(a(0) != 0), encode(a(1) != 0), encode(0), encode(0)});
        start_if_idle(w, s, now);
      } else {
        const bool cx = s.flip_x, cy = s.flip_y;  // compared against the live flags
        bool& fx = s.live ? s.flip_x : s.shadow_flip_x;
        bool& fy = s.live ? s.flip_y : s.shadow_flip_y;
        fx = a(0) != 0;
        fy = a(1) != 0;
        if (fx != cx || fy != cy) {
          if (s.live) s.bounds = compute_bounds(s);
          repaint(s);
        }
      }
      break;
    case 8:
      if (!send) {
        append(s, {8});
        start_if_idle(w, s, now);
      } else {
        hide(s);
      }
      break;
    case 9: {
      if (send) reset_queue(s);
      const size_t off = append(s, {9});
      if (!send) {
        put(s, off, 4, encode(a(0)));
        put(s, off, 5, encode(a(1)));
        put(s, off, 1, encode(a(2)));
        put(s, off, 2, a(3) != 0);
        put(s, off, 3, a(4) != 0);
        start_if_idle(w, s, now);
      } else {
        put(s, off, 6, s.x);
        put(s, off, 7, s.y);
        put(s, off, 8, a(0) + (a(4) != 0 ? s.x : 0));
        put(s, off, 9, a(1) + (a(4) != 0 ? s.y : 0));
        put(s, off, 11, a(2));
        s.pc = off;  // run_now's record; Rec only touches the current one
        Rec r(s, off, kRecordSize[9]);
        if (a(3) != 0) pixel_steps(r);
        put(s, off, 10, 0);
        run_now(w, s, off, now);
      }
      break;
    }
    case 10: {
      if (count != 5) break;
      if (send) reset_queue(s);
      if (!send) {
        append(s, {10, uint16_t(a(2) != 0), encode(a(0)), encode(a(1))});
        start_if_idle(w, s, now);
      } else {
        // Raw values that dispatch decodes again (as the original does).
        const size_t off = append(s, {10, uint16_t(a(2) != 0), uint16_t(a(0)), uint16_t(a(1))});
        run_now(w, s, off, now);
      }
      break;
    }
    case 11:
      if (!send) {
        append(s, {11, encode(a(0)), 0});
        start_if_idle(w, s, now);
      }
      break;
    case 12: {
      if (count < 4) break;
      const int16_t rel = count < 5 ? 0 : a(2);
      if (!send) {
        append(s, {12, encode(a(0)), encode(a(1)), uint16_t(rel != 0)});
        start_if_idle(w, s, now);
      } else {
        set_position(s, a(0), a(1), rel != 0);
        if (!s.removed) repaint(s);
      }
      break;
    }
    case 13:
      if (!send) {
        append(s, {13, uint16_t(a(0) != 0)});
        start_if_idle(w, s, now);
      } else {
        s.fixed_rate = a(0) != 0;
        s.next_speed = s.next_motion = 0;
      }
      break;
    case 14:
      if (!send) {
        append(s, {14, uint16_t(a(0) != 0)});
        start_if_idle(w, s, now);
      } else {
        set_live(s, (a(0) & 1) != 0);
        repaint(s);
      }
      break;
    case 15:
    case 17: {
      const bool speed = m[0] == 17;
      if (!send) {
        if (speed)
          append(s, {17, encode(a(0)), has(1) ? encode(a(1)) : uint16_t(0)});
        else
          append(s, {15, encode(a(0))});
        start_if_idle(w, s, now);
        break;
      }
      // With a queue the new period keeps the current deadline's phase.
      auto apply = [&](bool is_speed, int16_t v) {
        const uint32_t p = uint32_t(int32_t(v));  // sign-extended, as the original stores it
        if (s.queue.empty()) {
          if (is_speed)
            set_speed(s, p, now);
          else
            set_motion(s, p, now);
        } else if (is_speed) {
          s.next_speed = s.next_speed - s.speed_period + p;
          s.speed_period = p;
        } else {
          s.next_motion = s.next_motion - s.motion_period + p;
          s.motion_period = p;
        }
      };
      apply(speed, a(0));
      if (speed && has(1)) apply(false, a(1));
      break;
    }
    case 16:
      if (!send) {
        append(s, {16, encode(a(0)), encode(a(1)), encode(a(2))});
        start_if_idle(w, s, now);
      } else {
        set_range(s, uint16_t(a(2)), uint16_t(a(1)), uint16_t(a(0)));
      }
      break;
    case 18: {
      const uint16_t cel = has(0) ? uint16_t(a(0)) : 0xFFFF;
      if (!send) {
        append(s, {18, cel});
        start_if_idle(w, s, now);
      } else {
        show(s, cel);
        repaint(s);
      }
      break;
    }
    case 22: {
      if (count < 3 || count > 9) break;
      if (send) reset_queue(s);
      const size_t off = append(s, {22, encode(a(0)), uint16_t(count - 3)});
      for (size_t i = 0; i + 3 < count; i++) put(s, off, 3 + i, encode(a(1 + i)));
      start_if_idle(w, s, now);
      break;
    }
    default:
      break;
  }
}

}  // namespace

size_t record_size(const uint8_t* p, size_t avail) {
  if (!p || avail < 2) return 0;
  const uint16_t op = rd16(p);
  size_t n;
  if (op == 2) {
    if (avail < 8) return 0;
    n = (size_t(rd16(p + 6)) + 4) * 2;
  } else if (op == 21) {
    if (avail < 4) return 0;
    n = rd16(p + 2);
    if (n < 4) return 0;
  } else {
    n = op < 24 ? kRecordSize[op] : 0;
  }
  return n != 0 && n <= avail ? n : 0;
}

int16_t decode_value(const World& w, uint16_t v) {
  const VarTable* vars = w.var_table();
  if (!vars) return int16_t(v);
  if (v < 0x159F) return vars->get(v);
  return int16_t(uint16_t(v + 0x7531));
}

void empty_queue(Sprite& s) {
  s.queue.clear();
  s.queue_gen++;
  s.queue.shrink_to_fit();
  s.pc = kIdle;
  s.live = true;  // the bit only: the shadow position is not restored (as in the original)
  s.next_speed = s.next_motion = s.speed_period = s.motion_period = 0;
  s.break_loops = s.pending_advance = s.fixed_rate = false;
}

void comp_to_background(World& w, Sprite& s, bool keep) {
  if (w.tile_map()) {  // the command path's no-op, here too (traced by the host)
    if (w.on_comp_tile_map) w.on_comp_tile_map();
    return;
  }
  const auto& bg = w.background();
  if (!bg || !bg->bmp || !s.visible) return;
  if (w.on_comp_to_background) w.on_comp_to_background(s);
  if (keep || s.removed) return;
  hide(s);
  empty_queue(s);
}

void set_queue(World& w, Sprite& s, const uint8_t* data, size_t n, uint32_t now) {
  if (!data || n == 0) return;
  empty_queue(s);
  s.queue.assign(data, data + n);
  advance(w, s, now);
}

bool advance(World& w, Sprite& s, uint32_t) {
  s.pc = next_record(s);
  if (s.pc == kIdle) {
    empty_queue(s);
    return false;
  }
  Rec r(s, s.pc, size_at(s, s.pc));
  auto E = [&](size_t i) { return decode_value(w, r[i]); };
  switch (r[0]) {
    case 1: {
      const uint16_t start = uint16_t(E(1));
      r.set(3, set_range(s, uint16_t(E(2)), start, start));
      s.queue_moved = false;
      break;
    }
    case 2:
      r.set(2, 0);
      s.queue_moved = false;
      break;
    case 5: {
      r.set(7, s.x);
      r.set(8, s.y);
      for (size_t i = 0; i < 4; i++) r.set(9 + i, E(3 + i) + (r[2] != 0 ? (i % 2 ? s.y : s.x) : 0));
      r.set(13, 0);
      r.set(14, E(1));
      break;
    }
    case 9:
      r.set(6, s.x);
      r.set(7, s.y);
      r.set(8, E(4) + (r[3] != 0 ? s.x : 0));
      r.set(9, E(5) + (r[3] != 0 ? s.y : 0));
      r.set(10, 0);
      r.set(11, E(1));
      if (r[2] != 0) pixel_steps(r);
      break;
    case 11:
    case 23:
      r.set(2, 0);
      break;
    default:
      break;
  }
  return true;
}

bool dispatch(World& w, Sprite& s, uint32_t now) {
  World::Hold hold(w);
  return dispatch_at(w, s, now, 0);
}

void post_message(World& w, Sprite& s, Span<const int16_t> m, uint32_t now) { message(w, s, m, false, now); }

void send_message(World& w, Sprite& s, Span<const int16_t> m, uint32_t now) { message(w, s, m, true, now); }

Point line_step(Point p0, Point target, uint16_t step, uint16_t n) {
  if (n == 0) return p0;
  auto axis = [&](int from, int to) {
    const int16_t d = int16_t(uint16_t(to - from));
    int32_t q;
    if (d < 0)
      q = (int32_t(d) * int32_t(int16_t(step)) - int32_t(n >> 1)) / int32_t(int16_t(n));
    else
      q = int32_t((uint32_t(uint16_t(d)) * step + (n >> 1)) / n);
    return int(int16_t(uint16_t(q + from)));
  };
  return {axis(p0.x, target.x), axis(p0.y, target.y)};
}

Point curve_step(Point p0, Point mid, Point end, uint16_t step, uint16_t n) {
  if (n == 0) return p0;
  const uint16_t t = uint16_t((uint32_t(step) * 0x400 + (n >> 1)) / n);
  const int64_t tt = int32_t(uint32_t(t) * t);
  const int64_t u = int32_t(uint32_t(t) * uint16_t(0x400 - t));
  auto axis = [&](int from, int m, int e) {
    const int16_t de = int16_t(uint16_t(e - from));
    const int16_t k = int16_t(uint16_t((m - from) * 4 - de));
    const int64_t v = tt * de + u * k;
    return int(int16_t(uint16_t(uint64_t(v) >> 20) + uint16_t(from)));
  };
  return {axis(p0.x, mid.x, end.x), axis(p0.y, mid.y, end.y)};
}

}  // namespace tg
