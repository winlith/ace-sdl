// Dirty-rectangle rendering: keeps a frame up to date with a World by recomposing only what
// changed since the previous update. The pixels always equal a full render() of the same world.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include "gfx/blit.h"
#include "gfx/surface.h"
#include "sprite/world.h"

namespace tg {

class Renderer {
 public:
  static constexpr size_t kMaxRects = 32;  // more changed rectangles: full redraw

  // Brings `frame` up to date with `w`; returns the changed rectangles (surface coordinates,
  // right/bottom exclusive). Empty: unchanged. First call, another frame size, or after
  // invalidate_all(): full redraw, returns {whole surface}.
  // Assumptions: every update() is given the same Surface8, and nothing else writes into it
  // between updates (otherwise call invalidate_all() first). The returned reference is valid until
  // the next update().
  const std::vector<Rect>& update(const World& w, Surface8& frame);
  void invalidate_all() { valid_ = false; }
  bool last_was_full() const { return last_full_; }  // the last update redrew everything

 private:
  // The record holds exactly what compose() (sprite/world.cpp) reads: a field it reads must be in
  // here, directly or through a value derived from it (pieces, clips, view rectangles).

  // A bitmap view and the bitmap's content stamp (equal stamp = equal pixels and header).
  struct ViewRec {
    const Bitmap* bmp = nullptr;  // compared only, never dereferenced
    uint64_t version = 0;
    uint16_t flags = 0;
    int16_t hot_x = 0, hot_y = 0;
    bool operator==(const ViewRec& o) const;
  };
  struct PieceRec {
    ViewRec view;
    Rect rect;  // surface coordinates
    bool operator==(const PieceRec& o) const;
  };
  struct SpriteRec {
    uint64_t serial = 0;
    size_t order = 0;  // index in the drawing order
    bool drawn = false;
    bool flip_x = false, flip_y = false;
    Rect clip;  // effective clip (surface coordinates); empty when not drawn
    std::vector<PieceRec> pieces;
    bool same_look(const SpriteRec& o) const;  // everything but `order`
  };
  // Whole frame: a difference here redraws everything.
  struct FrameRec {
    int w = 0, h = 0;
    uint32_t background_gen = 0;
    bool has_background = false;
    ViewRec background;
    bool has_tile_map = false;
    int tile_w = 0, tile_h = 0, cols = 0, rows = 0;
    std::vector<ViewRec> tiles;  // every tile view with its bitmap's stamp (SPRITEDIBMERGE)
    int scroll_x = 0, scroll_y = 0;
    uint8_t fill_index = 0;
    std::optional<Rect> clip_box, scroll_box;
    Rect view_rect, scroll_visible_rect;
    bool has_view = false;
    Rect view;  // surface_view()
    bool operator==(const FrameRec& o) const;
  };

  void record_frame(const World& w, const Surface8& frame, FrameRec& out) const;
  void record_sprites(const World& w, const Rect& view, std::vector<SpriteRec>& out);
  // Adds the clipped piece rectangles of a drawn sprite; false once the limits are exceeded.
  bool add_sprite(const SpriteRec& s);
  bool add_rect(const Rect& r);

  bool valid_ = false, last_full_ = false;
  FrameRec frame_, next_frame_;
  std::vector<SpriteRec> sprites_, next_sprites_;  // in drawing order
  std::vector<std::pair<uint64_t, size_t>> by_serial_;  // (serial, index in sprites_), sorted
  std::vector<DrawPiece> scratch_;
  std::vector<Rect> rects_;
  int64_t area_ = 0, max_area_ = 0;
};

}  // namespace tg
