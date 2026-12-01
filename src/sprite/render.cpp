#include "sprite/render.h"

#include <algorithm>

namespace tg {

namespace {

bool eq(const Rect& a, const Rect& b) {
  return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

bool eq(const std::optional<Rect>& a, const std::optional<Rect>& b) {
  return a.has_value() == b.has_value() && (!a || eq(*a, *b));
}

bool intersect(const Rect& a, const Rect& b, Rect& out) {
  out.left = std::max(a.left, b.left);
  out.top = std::max(a.top, b.top);
  out.right = std::min(a.right, b.right);
  out.bottom = std::min(a.bottom, b.bottom);
  return out.left < out.right && out.top < out.bottom;
}

bool contains(const Rect& outer, const Rect& inner) {
  return outer.left <= inner.left && outer.top <= inner.top && outer.right >= inner.right &&
         outer.bottom >= inner.bottom;
}

int64_t area(const Rect& r) { return int64_t(r.right - r.left) * int64_t(r.bottom - r.top); }

}  // namespace

bool Renderer::ViewRec::operator==(const ViewRec& o) const {
  return bmp == o.bmp && version == o.version && flags == o.flags && hot_x == o.hot_x &&
         hot_y == o.hot_y;
}

bool Renderer::PieceRec::operator==(const PieceRec& o) const { return view == o.view && eq(rect, o.rect); }

bool Renderer::SpriteRec::same_look(const SpriteRec& o) const {
  if (drawn != o.drawn) return false;
  if (!drawn) return true;
  return flip_x == o.flip_x && flip_y == o.flip_y && eq(clip, o.clip) && pieces == o.pieces;
}

bool Renderer::FrameRec::operator==(const FrameRec& o) const {
  return w == o.w && h == o.h && background_gen == o.background_gen &&
         has_background == o.has_background && background == o.background &&
         has_tile_map == o.has_tile_map && tile_w == o.tile_w && tile_h == o.tile_h &&
         cols == o.cols && rows == o.rows && tiles == o.tiles && scroll_x == o.scroll_x &&
         scroll_y == o.scroll_y && fill_index == o.fill_index && eq(clip_box, o.clip_box) &&
         eq(scroll_box, o.scroll_box) && eq(view_rect, o.view_rect) &&
         eq(scroll_visible_rect, o.scroll_visible_rect) && has_view == o.has_view &&
         eq(view, o.view);
}

// Whole-frame part of the record: what compose() reads outside the sprites (fill, view,
// background or tile buffer).
void Renderer::record_frame(const World& w, const Surface8& frame, FrameRec& out) const {
  auto rec = [](const BitmapView& v) {
    ViewRec r;
    r.bmp = v.bmp;
    r.version = v.bmp ? v.bmp->version : 0;
    r.flags = v.flags;
    r.hot_x = v.hot_x;
    r.hot_y = v.hot_y;
    return r;
  };
  out.w = frame.w;
  out.h = frame.h;
  out.background_gen = w.background_gen();
  out.has_background = w.background().has_value();
  out.background = out.has_background ? rec(*w.background()) : ViewRec{};
  const auto& tm = w.tile_map();
  out.has_tile_map = tm.has_value();
  out.tiles.clear();
  if (tm) {
    out.tile_w = tm->tile_w;
    out.tile_h = tm->tile_h;
    out.cols = tm->cols;
    out.rows = tm->rows;
    for (const BitmapView& t : tm->tiles) out.tiles.push_back(rec(t));
  } else {
    out.tile_w = out.tile_h = out.cols = out.rows = 0;
  }
  out.scroll_x = w.scroll_x;
  out.scroll_y = w.scroll_y;
  out.fill_index = w.fill_index;
  out.clip_box = w.clip_box;
  out.scroll_box = w.scroll_box;
  out.view_rect = w.view_rect();
  out.scroll_visible_rect = w.scroll_visible_rect();
  out.has_view = surface_view(w, frame.w, frame.h, out.view);
  if (!out.has_view) out.view = Rect{};
}

// Per-sprite part: the output of sprite_drawing(), the rule compose() draws sprites with.
void Renderer::record_sprites(const World& w, const Rect& view, std::vector<SpriteRec>& out) {
  const auto& list = w.sprites();
  out.resize(list.size());
  for (size_t i = 0; i < list.size(); i++) {
    const Sprite& s = *list[i];
    SpriteRec& r = out[i];
    r.serial = s.serial;
    r.order = i;
    r.flip_x = s.flip_x;
    r.flip_y = s.flip_y;
    r.pieces.clear();
    r.drawn = sprite_drawing(w, s, view, r.clip, scratch_);
    if (!r.drawn) continue;
    for (const DrawPiece& p : scratch_) {
      PieceRec pr;
      pr.view.bmp = p.view.bmp;
      pr.view.version = p.view.bmp ? p.view.bmp->version : 0;
      pr.view.flags = p.view.flags;
      pr.view.hot_x = p.view.hot_x;
      pr.view.hot_y = p.view.hot_y;
      pr.rect = p.rect;
      r.pieces.push_back(pr);
    }
  }
}

bool Renderer::add_rect(const Rect& r) {
  for (const Rect& e : rects_)
    if (contains(e, r)) return true;
  size_t k = 0;
  for (size_t i = 0; i < rects_.size(); i++) {
    if (contains(r, rects_[i])) {
      area_ -= area(rects_[i]);
      continue;
    }
    rects_[k++] = rects_[i];
  }
  rects_.resize(k);
  rects_.push_back(r);
  area_ += area(r);
  return rects_.size() <= kMaxRects && area_ <= max_area_;
}

bool Renderer::add_sprite(const SpriteRec& s) {
  if (!s.drawn) return true;
  for (const PieceRec& p : s.pieces) {
    Rect c;
    if (intersect(p.rect, s.clip, c) && !add_rect(c)) return false;
  }
  return true;
}

const std::vector<Rect>& Renderer::update(const World& w, Surface8& frame) {
  record_frame(w, frame, next_frame_);
  record_sprites(w, next_frame_.view, next_sprites_);
  bool full = !valid_ || !(next_frame_ == frame_);
  rects_.clear();
  area_ = 0;
  max_area_ = int64_t(frame.w) * int64_t(frame.h) / 2;
  if (!full) {
    by_serial_.clear();
    for (size_t i = 0; i < sprites_.size(); i++) by_serial_.push_back({sprites_[i].serial, i});
    std::sort(by_serial_.begin(), by_serial_.end());
    std::vector<bool> seen(sprites_.size(), false);
    // Unchanged sprites drawn in both frames, in the new order, as (old order, new index): an
    // order change among them is repainted by redrawing those outside a longest increasing run.
    std::vector<std::pair<size_t, size_t>> kept;
    for (size_t i = 0; i < next_sprites_.size() && !full; i++) {
      const SpriteRec& n = next_sprites_[i];
      auto it = std::lower_bound(by_serial_.begin(), by_serial_.end(),
                                 std::pair<uint64_t, size_t>{n.serial, 0});
      if (it == by_serial_.end() || it->first != n.serial) {
        full = !add_sprite(n);
        continue;
      }
      const SpriteRec& o = sprites_[it->second];
      seen[it->second] = true;
      if (!o.same_look(n))
        full = !add_sprite(o) || !add_sprite(n);
      else if (n.drawn)
        kept.push_back({o.order, i});
    }
    for (size_t i = 0; i < sprites_.size() && !full; i++)
      if (!seen[i]) full = !add_sprite(sprites_[i]);
    if (!full && !kept.empty()) {
      // Longest increasing subsequence of the old orders (patience sorting).
      std::vector<size_t> tails, prev(kept.size(), SIZE_MAX);  // indices into kept
      for (size_t k = 0; k < kept.size(); k++) {
        auto pos = std::lower_bound(tails.begin(), tails.end(), kept[k].first,
                                    [&](size_t t, size_t v) { return kept[t].first < v; });
        if (pos != tails.begin()) prev[k] = *(pos - 1);
        if (pos == tails.end()) tails.push_back(k);
        else *pos = k;
      }
      std::vector<bool> in_run(kept.size(), false);
      for (size_t k = tails.empty() ? SIZE_MAX : tails.back(); k != SIZE_MAX; k = prev[k]) in_run[k] = true;
      for (size_t k = 0; k < kept.size() && !full; k++)
        if (!in_run[k]) full = !add_sprite(next_sprites_[kept[k].second]);
    }
  }
  if (full) {
    rects_.assign(1, Rect{0, 0, frame.w, frame.h});
    compose(w, frame, rects_);
  } else if (!rects_.empty()) {
    compose(w, frame, rects_);
  }
  last_full_ = full;
  std::swap(frame_, next_frame_);
  std::swap(sprites_, next_sprites_);
  valid_ = true;
  return rects_;
}

}  // namespace tg
