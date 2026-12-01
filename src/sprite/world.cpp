#include "sprite/world.h"

#include <algorithm>

#include "gfx/blit.h"
#include "res/cache.h"
#include "sprite/queue.h"
#include "sprite/sprite_state.h"

namespace tg {

namespace {

bool intersect(const Rect& a, const Rect& b, Rect& out) {
  out.left = std::max(a.left, b.left);
  out.top = std::max(a.top, b.top);
  out.right = std::min(a.right, b.right);
  out.bottom = std::min(a.bottom, b.bottom);
  return out.left < out.right && out.top < out.bottom;
}

Rect shifted(Rect r, int dx, int dy) {
  r.left += dx;
  r.right += dx;
  r.top += dy;
  r.bottom += dy;
  return r;
}

// A bitmap with its rectangle in world coordinates.
struct Piece {
  BitmapView view;
  Rect rect;
};

// The bitmaps a sprite draws (its parts or its current cel), moved by (dx, dy).
std::vector<Piece> pieces_of(const Sprite& s, int dx, int dy) {
  std::vector<Piece> out;
  if (s.parts_valid && !s.parts.empty()) {
    for (const Part& p : s.parts)
      if (p.view.bmp)
        out.push_back({p.view, shifted(place_bitmap(p.view, s.x, s.y, p.off_x, p.off_y, s.flip_x, s.flip_y), dx, dy)});
  } else if (const BitmapView* v = current_view(s)) {
    out.push_back({*v, shifted(place_bitmap(*v, s.x, s.y, 0, 0, s.flip_x, s.flip_y), dx, dy)});
  }
  return out;
}

// Draws through a clip rectangle (surface coordinates).
void draw(Surface8& dst, const BitmapView& v, int left, int top, bool flip_x, bool flip_y,
          bool transparent, const Rect& clip) {
  blit(dst, v, left, top, flip_x, flip_y, transparent, clip);
}

}  // namespace

Result<Sprite*> World::create(const SpriteDef& def, ResourceCache& cache) {
  if (sprites_.size() >= size_t(kMaxSprites)) return Error{"sprite limit (400) reached"};
  auto s = std::make_unique<Sprite>();
  s->serial = next_serial_++;
  s->id = def.own_index;
  s->level = def.level;
  s->scrollable = def.scrollable;
  s->rect_pick = def.rect_pick;
  s->pick_mode = def.pick_mode;
  s->world = this;
  s->cels = def.cels;
  for (const CelRef& c : def.cels) {
    if (c.is_text) {
      s->views.push_back(BitmapView{});
      continue;
    }
    auto v = cache.acquire_bitmap(c.index);
    if (!v) {
      release_cels(*s, cache);
      return v.error();
    }
    s->views.push_back(v.value());
  }
  if (!s->cels.empty()) {
    s->range_end = uint16_t(s->cels.size() - 1);
    s->animating = s->cels.size() > 1;
  }
  Sprite* p = s.get();
  auto pos = std::upper_bound(sprites_.begin(), sprites_.end(), def.level,
                              [](int16_t lvl, const std::unique_ptr<Sprite>& o) { return lvl < o->level; });
  sprites_.insert(pos, std::move(s));
  return Result<Sprite*>::ok(p);
}

void World::release_cels(Sprite& s, ResourceCache& cache) {
  for (size_t i = 0; i < s.views.size(); i++)
    if (s.views[i].bmp && i < s.cels.size() && !s.cels[i].is_text)  // text images are not cached
      cache.release(s.cels[i].index);
  s.views.clear();
}

void World::retire(std::unique_ptr<Sprite> s) {
  s->removed = true;
  s->world = nullptr;
  if (traversals_ > 0) graveyard_.push_back(std::move(s));
}

void World::destroy(Sprite* s, ResourceCache& cache) {
  auto it = std::find_if(sprites_.begin(), sprites_.end(),
                         [s](const std::unique_ptr<Sprite>& p) { return p.get() == s; });
  if (it == sprites_.end()) return;
  release_cels(**it, cache);
  std::unique_ptr<Sprite> owned = std::move(*it);
  sprites_.erase(it);
  retire(std::move(owned));
}

void World::clear(ResourceCache& cache) {
  for (auto& s : sprites_) {
    release_cels(*s, cache);
    retire(std::move(s));
  }
  sprites_.clear();
}

void World::set_level(Sprite* s, int16_t level) {
  auto it = std::find_if(sprites_.begin(), sprites_.end(),
                         [s](const std::unique_ptr<Sprite>& p) { return p.get() == s; });
  if (it == sprites_.end()) return;
  std::unique_ptr<Sprite> owned = std::move(*it);
  sprites_.erase(it);
  owned->level = level;
  auto pos = std::upper_bound(sprites_.begin(), sprites_.end(), level,
                              [](int16_t lvl, const std::unique_ptr<Sprite>& o) { return lvl < o->level; });
  sprites_.insert(pos, std::move(owned));
}

bool World::swap_order(Sprite* upper, Sprite* lower) {
  auto find = [&](Sprite* p) {
    return std::find_if(sprites_.begin(), sprites_.end(),
                        [p](const std::unique_ptr<Sprite>& o) { return o.get() == p; });
  };
  auto u = find(upper), l = find(lower);
  if (u == sprites_.end() || l == sprites_.end()) return false;
  if ((*u)->level != (*l)->level || u <= l) return false;
  std::iter_swap(u, l);
  return true;
}

void World::for_each_animating(const std::function<void(Sprite&)>& fn) {
  traversals_++;
  std::vector<Sprite*> snapshot;
  snapshot.reserve(sprites_.size());
  for (const auto& s : sprites_) snapshot.push_back(s.get());
  for (Sprite* s : snapshot) {
    if (s->removed || !s->enabled || s->paused) continue;
    fn(*s);
  }
  if (--traversals_ == 0) graveyard_.clear();
}

void World::animate(uint32_t now) {
  for_each_animating([&](Sprite& s) {
    if (s.pc == SIZE_MAX) return;
    if (dispatch(*this, s, now) && !s.removed) advance(*this, s, now);
  });
}

bool World::is_picked(const Sprite& s, int x, int y) const {
  if (s.pick_mode == 2 || (!s.visible && s.pick_mode != 1)) return false;
  const int dx = s.scrollable ? scroll_x : 0, dy = s.scrollable ? scroll_y : 0;
  const Rect b = shifted(compute_bounds(s), dx, dy);
  if (x < b.left || x >= b.right || y < b.top || y >= b.bottom) return false;
  if (s.rect_pick) return true;
  for (const Piece& p : pieces_of(s, dx, dy)) {
    if (x < p.rect.left || x >= p.rect.right || y < p.rect.top || y >= p.rect.bottom) continue;
    if (bitmap_pixel(p.view, x - p.rect.left, y - p.rect.top, s.flip_x, s.flip_y)) return true;
  }
  return false;
}

Sprite* World::pick(int x, int y) const {
  Rect view{-kOriginX, -kOriginY, kScreenW - kOriginX, kScreenH - kOriginY};
  if (clip_box && !intersect(view, *clip_box, view)) return nullptr;
  if (x < view.left || x >= view.right || y < view.top || y >= view.bottom) return nullptr;
  for (auto it = sprites_.rbegin(); it != sprites_.rend(); ++it)
    if (is_picked(**it, x, y)) return it->get();
  return nullptr;
}

Rect World::background_rect() const {
  const Rect screen{-kOriginX, -kOriginY, kScreenW - kOriginX, kScreenH - kOriginY};
  if (!background_ || !background_->bmp) return screen;
  const int w = background_->bmp->hdr.width, h = background_->bmp->hdr.height;
  // SPRITESETBACKGROUND: the box is offset by -(w - 1) / 2, -(h - 1) / 2 (C truncation).
  const int left = -((w - 1) / 2), top = -((h - 1) / 2);
  return {left, top, left + w, top + h};
}

Rect World::view_rect() const {
  Rect r = background_rect();
  if (clip_box && !intersect(r, *clip_box, r)) return Rect{};
  return r;
}

Rect World::scroll_visible_rect() const {
  const Rect screen{-kOriginX, -kOriginY, kScreenW - kOriginX, kScreenH - kOriginY};
  Rect r = screen;
  if (scroll_box && scroll_box->left < scroll_box->right && scroll_box->top < scroll_box->bottom &&
      !(intersect(*scroll_box, screen, r) && intersect(view_rect(), r, r)))
    return Rect{};
  if (background_ && background_->bmp && !intersect(background_rect(), r, r)) return Rect{};
  if (tile_map_ && !intersect(tile_map_->rect(), r, r)) return Rect{};
  return r;
}

bool World::hit_detect(const Sprite& a, const Sprite& b, bool pixel) const {
  const int adx = a.scrollable ? scroll_x : 0, ady = a.scrollable ? scroll_y : 0;
  const int bdx = b.scrollable ? scroll_x : 0, bdy = b.scrollable ? scroll_y : 0;
  Rect r;
  if (!intersect(shifted(compute_bounds(a), adx, ady), shifted(compute_bounds(b), bdx, bdy), r))
    return false;
  if (!pixel) return true;
  const std::vector<Piece> pa = pieces_of(a, adx, ady), pb = pieces_of(b, bdx, bdy);
  for (const Piece& p : pa)
    for (const Piece& q : pb) {
      Rect o;
      if (!intersect(p.rect, q.rect, o)) continue;
      for (int y = o.top; y < o.bottom; y++)
        for (int x = o.left; x < o.right; x++)
          if (bitmap_pixel(p.view, x - p.rect.left, y - p.rect.top, a.flip_x, a.flip_y) &&
              bitmap_pixel(q.view, x - q.rect.left, y - q.rect.top, b.flip_x, b.flip_y))
            return true;
    }
  return false;
}

bool surface_view(const World& w, int surf_w, int surf_h, Rect& out) {
  // The library's view is the background rect clipped by the clip box; the
  // background and every sprite are cut to it (a small background letterboxes the scene).
  return intersect(Rect{0, 0, surf_w, surf_h}, shifted(w.view_rect(), kOriginX, kOriginY), out);
}

bool sprite_drawing(const World& w, const Sprite& s, const Rect& view, Rect& clip,
                    std::vector<DrawPiece>& pieces) {
  pieces.clear();
  clip = Rect{};
  if (!s.visible) return false;
  Rect c = view;
  if (s.has_clip && !intersect(c, shifted(s.clip, kOriginX, kOriginY), c)) return false;
  if (s.scrollable && w.scroll_box && !intersect(c, shifted(*w.scroll_box, kOriginX, kOriginY), c))
    return false;
  clip = c;
  const int dx = s.scrollable ? w.scroll_x : 0, dy = s.scrollable ? w.scroll_y : 0;
  for (const Piece& p : pieces_of(s, dx, dy))
    pieces.push_back({p.view, shifted(p.rect, kOriginX, kOriginY)});
  return true;
}

namespace {

// Fill, then the background or the tile buffer, inside `area` (already cut to the surface).
// Keep in step with Renderer's whole-frame record (sprite/render.cpp).
void compose_background(const World& w, Surface8& dst, const Rect& area, bool has_view,
                        const Rect& full_view) {
  // The window's erase (BLACK_BRUSH, or the background colour when non-zero) covers everything
  // outside the library's view; the frame buffer outlives scenes, so clear all of it.
  for (int y = area.top; y < area.bottom; y++)
    std::fill_n(&dst.at(area.left, y), size_t(area.right - area.left), w.fill_index);
  Rect view;
  if (!has_view || !intersect(area, full_view, view)) return;
  if (const auto& bg = w.background(); bg && bg->bmp) {
    const int left = -((bg->bmp->hdr.width - 1) / 2) + kOriginX + w.scroll_x;
    const int top = -((bg->bmp->hdr.height - 1) / 2) + kOriginY + w.scroll_y;
    draw(dst, *bg, left, top, false, false, false, view);
  } else if (const auto& tm = w.tile_map(); tm && tm->tile_w > 0 && tm->tile_h > 0) {
    // Inside the view the tile buffer is zero-filled; tiles show only inside
    // the scroll-visible rect.
    const Rect vis = shifted(w.scroll_visible_rect(), kOriginX, kOriginY);
    for (int y = view.top; y < view.bottom; y++)
      std::fill_n(&dst.at(view.left, y), size_t(view.right - view.left), uint8_t(0));
    Rect tarea;
    if (intersect(vis, view, tarea) && tm->tiles.size() >= size_t(tm->cols) * size_t(tm->rows)) {
      const int hw = tm->half_w(), hh = tm->half_h();
      const int ox = w.scroll_x + kOriginX - hw, oy = w.scroll_y + kOriginY - hh;  // map px -> surface
      const int mx0 = std::max(0, tarea.left - ox), mx1 = std::min(tm->cols * tm->tile_w, tarea.right - ox);
      const int my0 = std::max(0, tarea.top - oy), my1 = std::min(tm->rows * tm->tile_h, tarea.bottom - oy);
      if (mx0 < mx1 && my0 < my1)
        for (int row = my0 / tm->tile_h; row <= (my1 - 1) / tm->tile_h; row++)
          for (int col = mx0 / tm->tile_w; col <= (mx1 - 1) / tm->tile_w; col++) {
            const BitmapView& t = tm->tiles[size_t(row) * size_t(tm->cols) + size_t(col)];
            if (!t.bmp) continue;
            const int left = col * tm->tile_w + ox, top = row * tm->tile_h + oy;
            Rect clip;
            if (!intersect(tarea, Rect{left, top, left + tm->tile_w, top + tm->tile_h}, clip)) continue;
            draw(dst, t, left, top, t.flags & 0x10, t.flags & 0x20, true, clip);
          }
    }
  }
}

}  // namespace

// The one place the frame is drawn. A field read here (or by the helpers it calls) must also be
// in Renderer's record (sprite/render.cpp).
void compose(const World& w, Surface8& dst, const std::vector<Rect>& areas) {
  const Rect surface{0, 0, dst.w, dst.h};
  std::vector<Rect> cut;
  cut.reserve(areas.size());
  for (const Rect& a : areas) {
    Rect c;
    if (intersect(a, surface, c)) cut.push_back(c);
  }
  if (cut.empty()) return;
  Rect view;
  const bool has_view = surface_view(w, dst.w, dst.h, view);
  // Every area gets its whole background pass before any sprite: an overlapping area's fill must
  // not land on sprites already drawn. Drawing a sprite twice is harmless (blits only copy).
  for (const Rect& a : cut) compose_background(w, dst, a, has_view, view);
  if (!has_view) return;
  std::vector<DrawPiece> pieces;
  for (const auto& s : w.sprites()) {
    Rect clip;
    if (!sprite_drawing(w, *s, view, clip, pieces)) continue;
    for (const Rect& a : cut) {
      Rect c;
      if (!intersect(clip, a, c)) continue;
      for (const DrawPiece& p : pieces)
        draw(dst, p.view, p.rect.left, p.rect.top, s->flip_x, s->flip_y, true, c);
    }
  }
}

void render(const World& w, Surface8& dst) { compose(w, dst, {Rect{0, 0, dst.w, dst.h}}); }

void stamp_sprite(const World& w, const Sprite& s, Surface8& bg) {
  const int dx = s.scrollable ? w.scroll_x : 0, dy = s.scrollable ? w.scroll_y : 0;
  Rect clip;
  if (!intersect(shifted(compute_bounds(s), dx, dy), w.view_rect(), clip)) return;
  const Rect origin = w.background_rect();
  const int ox = -origin.left, oy = -origin.top;
  clip = shifted(clip, ox, oy);
  for (const Piece& p : pieces_of(s, dx, dy))
    draw(bg, p.view, p.rect.left + ox, p.rect.top + oy, s.flip_x, s.flip_y, true, clip);
}

}  // namespace tg
