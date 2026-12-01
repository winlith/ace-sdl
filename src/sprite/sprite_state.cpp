#include "sprite/sprite_state.h"

#include <algorithm>

namespace tg {

uint16_t set_range(Sprite& s, uint16_t end, uint16_t start, uint16_t cur) {
  const size_t n = s.cels.size();
  if (start >= n || end >= n) return 0;
  s.range_start = start;
  s.range_end = end;
  s.animating = start != end;
  s.forward = start <= end;
  s.update_pending = true;
  const bool in_range = s.forward ? (cur >= start && cur <= end) : (cur >= end && cur <= start);
  s.next_cel = in_range ? cur : start;
  return uint16_t((s.forward ? end - start : start - end) + 1);
}

const BitmapView* current_view(const Sprite& s) {
  if (s.bitmap_taken || s.cur_cel < 0 || size_t(s.cur_cel) >= s.views.size()) return nullptr;
  const BitmapView& v = s.views[size_t(s.cur_cel)];
  return v.bmp ? &v : nullptr;
}

Rect compute_bounds(const Sprite& s) {
  if (s.parts_valid && !s.parts.empty()) {
    Rect u;
    bool first = true;
    for (const Part& p : s.parts) {
      if (!p.view.bmp) continue;
      const Rect r = place_bitmap(p.view, s.x, s.y, p.off_x, p.off_y, s.flip_x, s.flip_y);
      if (first) {
        u = r;
        first = false;
      } else {
        u.left = std::min(u.left, r.left);
        u.top = std::min(u.top, r.top);
        u.right = std::max(u.right, r.right);
        u.bottom = std::max(u.bottom, r.bottom);
      }
    }
    return u;
  }
  if (s.bitmap_taken) return s.bounds;
  const BitmapView* v = current_view(s);
  return v ? place_bitmap(*v, s.x, s.y, 0, 0, s.flip_x, s.flip_y) : Rect{};
}

bool fire_cel_callback(Sprite& s) {
  if (!s.cel_callback || !s.world || !s.world->on_cel_change) return true;
  s.cel_callback = false;  // one-shot: only `enabled` is restored
  s.enabled = false;
  s.in_callback = true;
  s.world->on_cel_change(s);
  if (s.removed) return false;
  if (s.in_callback) {
    s.enabled = true;
    s.in_callback = false;
  }
  return true;
}

void advance_cel(Sprite& s) {
  fire_cel_callback(s);
  s.parts.clear();
  s.parts_valid = false;
  s.cur_cel = s.next_cel;
  s.bitmap_taken = false;
  if (s.forward) {
    const int n = int(s.next_cel) + 1;
    s.next_cel = n > s.range_end ? s.range_start : uint16_t(n);
  } else {
    const int n = int(s.next_cel) - 1;  // signed: stepping below 0 always wraps
    s.next_cel = n >= int(s.range_end) ? uint16_t(n) : s.range_start;
  }
  s.bounds = compute_bounds(s);
  s.update_pending = false;
}

void set_live(Sprite& s, bool live) {
  if (s.live == live) return;
  s.live = live;
  if (!live) {
    s.shadow_x = s.x;
    s.shadow_y = s.y;
    s.shadow_flip_x = s.flip_x;
    s.shadow_flip_y = s.flip_y;
  } else {
    s.x = s.shadow_x;
    s.y = s.shadow_y;
    s.flip_x = s.shadow_flip_x;
    s.flip_y = s.shadow_flip_y;
    s.bounds = compute_bounds(s);
  }
}

void show(Sprite& s, uint16_t cel) {
  if (s.visible && s.cur_cel == int(cel)) return;
  set_live(s, true);
  s.visible = !s.cels.empty();
  s.parts_valid = false;
  if (cel < s.cels.size()) {
    s.next_cel = cel;
  } else {
    if (current_view(s)) return;
    s.next_cel = uint16_t(s.cur_cel);
  }
  s.update_pending = true;
}

void hide(Sprite& s) {
  s.visible = false;
  s.parts_valid = false;
}

void set_position(Sprite& s, int x, int y, bool relative) {
  if (s.live && s.update_pending) advance_cel(s);
  int& px = s.live ? s.x : s.shadow_x;
  int& py = s.live ? s.y : s.shadow_y;
  px = relative ? px + x : x;
  py = relative ? py + y : y;
  if (s.live) s.bounds = compute_bounds(s);
}

void reschedule(uint32_t& next, uint32_t period, bool fixed_rate, uint32_t now) {
  if (!fixed_rate || next == 0) next = now;
  next += period;
}

void pause(Sprite& s, bool on, uint32_t now) {
  if (s.paused == on) return;
  if (on)
    s.pause_started = now;
  else
    s.next_motion += now - s.pause_started;
  s.paused = on;
}

void invalidate(Sprite& s) {
  if (!s.visible || !s.live) return;
  if (s.update_pending) advance_cel(s);
}

bool replace_bitmap(Sprite& s, const Bitmap* old, const BitmapView& now) {
  if (!old) return false;
  const bool was_current = current_view(s) && current_view(s)->bmp == old;
  bool cel = false;
  for (BitmapView& v : s.views)
    if (v.bmp == old) {
      v = now;
      cel = true;
    }
  bool part = false;
  for (Part& p : s.parts)
    if (p.view.bmp == old) {
      p.view = now;
      part = true;
    }
  if (!cel) return false;
  // nparts == 0: only the current bitmap counts; otherwise only the parts.
  const bool drawn = (s.parts_valid && !s.parts.empty()) ? part : was_current;
  if (!drawn) return true;
  s.bounds = compute_bounds(s);
  // The update flag is cleared. The original then repaints, which with no update pending only
  // repaints; the port draws whole frames, so there is nothing to call.
  s.update_pending = false;
  return true;
}

void transfer_display(Sprite& dst, Sprite& src, std::vector<Part> shown) {
  dst.parts = std::move(shown);
  dst.parts_valid = !dst.parts.empty();
  dst.visible = src.visible;
  dst.x = src.x;
  dst.y = src.y;
  dst.bounds = compute_bounds(dst);
  dst.update_pending = false;
  src.bounds = compute_bounds(src);
  src.bitmap_taken = true;
  src.parts.clear();
  src.parts_valid = false;
  src.visible = false;
  src.update_pending = false;
}

void offset_path(Sprite& s, int dx, int dy, bool start_too) {
  if (s.pc == SIZE_MAX || s.pc + 2 > s.queue.size()) return;
  auto add = [&](size_t word, int d) {
    const size_t off = s.pc + 2 * word;
    if (off + 2 > s.queue.size()) return;
    const uint16_t v = uint16_t(s.queue[off] | s.queue[off + 1] << 8);
    const uint16_t r = uint16_t(v + d);
    s.queue[off] = uint8_t(r);
    s.queue[off + 1] = uint8_t(r >> 8);
  };
  const uint16_t op = uint16_t(s.queue[s.pc] | s.queue[s.pc + 1] << 8);
  size_t first;  // word index of the first stored x,y pair after the start point
  if (op == 5)
    first = 9;
  else if (op == 9)
    first = 8;
  else
    return;
  if (start_too) {
    add(first - 2, dx);
    add(first - 1, dy);
  }
  const size_t pairs = op == 5 ? 2 : 1;
  for (size_t i = 0; i < pairs; i++) {
    add(first + 2 * i, dx);
    add(first + 2 * i + 1, dy);
  }
}

void scroll_world(World& w, int dx, int dy) {
  const auto& bg = w.background();
  if ((bg && bg->bmp) || w.tile_map()) {
    // The area that must stay covered is the bitmap's rect or the map rect.
    const Rect b = w.tile_map() ? w.tile_map()->rect() : w.background_rect();
    const Rect v = w.scroll_visible_rect();
    if (v.left < dx + w.scroll_x + b.left)
      dx = v.left - b.left - w.scroll_x;
    else if (dx + w.scroll_x + b.right < v.right)
      dx = v.right - b.right - w.scroll_x;
    if (v.top < dy + w.scroll_y + b.top)
      dy = v.top - b.top - w.scroll_y;
    else if (dy + w.scroll_y + b.bottom < v.bottom)
      dy = v.bottom - b.bottom - w.scroll_y;
  }
  if (dx == 0 && dy == 0) return;
  w.scroll_x += dx;
  w.scroll_y += dy;
  for (const auto& s : w.sprites())
    if (s->scrollable) offset_path(*s, dx, dy, true);
}

uint8_t bitmap_pixel(const BitmapView& v, int x, int y, bool flip_x, bool flip_y) {
  if (!v.bmp) return 0;
  const Bitmap& b = *v.bmp;
  const int w = b.hdr.width, h = b.hdr.height;
  if (x < 0 || y < 0 || x >= w || y >= h) return 0;
  const int col = flip_x ? w - 1 - x : x;
  const int row = flip_y ? h - 1 - y : y;
  if (!(b.hdr.flags & BMP_RLE)) {
    const int src_row = (b.hdr.flags & BMP_TOPDOWN) ? row : h - 1 - row;
    const size_t i = size_t(src_row) * b.hdr.stride + size_t(col);
    return i < b.data.size() ? b.data[i] : 0;
  }
  if (size_t(row) >= b.row_offsets.size()) return 0;
  const std::vector<uint8_t>& d = b.data;
  size_t p = b.row_offsets[size_t(row)];
  int pos = 0;
  while (p < d.size()) {
    const uint8_t c = d[p++];
    if (c == 0) return 0;
    if (c < 0x80) {
      if (p >= d.size()) return 0;
      const uint8_t val = d[p++];
      if (col < pos + c) return val;
      pos += c;
    } else {
      int count = c ^ 0xFF;
      if (c == 0xFF) {
        if (p >= d.size()) return 0;
        count = d[p++];
      }
      if (col < pos + count) {
        const size_t i = p + size_t(col - pos);
        return i < d.size() ? d[i] : 0;
      }
      pos += count;
      p += size_t(count);
    }
  }
  return 0;
}

}  // namespace tg
