// Sprite world: up to 400 sprites drawn in ascending level order over a background.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

#include "core/result.h"
#include "core/vartable.h"
#include "gfx/blit.h"
#include "gfx/palette.h"
#include "gfx/surface.h"
#include "res/bitmap.h"
#include "res/sprite_def.h"

namespace tg {

class ResourceCache;
class World;

// What the movie proc hands back to op 23 (see World::movie_proc).
struct MovieDelivery {
  bool playing = false;
  const Bitmap* frame = nullptr;
};

constexpr int kScreenW = 800, kScreenH = 600;
// World (0,0) on the surface. SPRITEINITLIBRARY defines the logical screen rectangle as
// left = (1 - W) / 2, top = (1 - H) / 2 (C truncation), so logical (-399, -299) is surface (0, 0)
// for 800x600 (verified against an 86Box screenshot of the original, HALL_MN top-left corner).
constexpr int kOriginX = -(1 - kScreenW) / 2, kOriginY = -(1 - kScreenH) / 2;  // 399, 299

// One cel of a composite frame.
struct Part {
  BitmapView view;
  int off_x = 0, off_y = 0;
};

// Positions, bounds and clip boxes are in world coordinates (surface - (399, 299)); `bounds`
// does not include the scroll offset (the original adds it, we apply it where it is used).
struct Sprite {
  uint16_t id = 0;  // own resource index
  int16_t level = 0;
  std::vector<CelRef> cels;
  std::vector<BitmapView> views;  // parallel to cels; bmp == nullptr for text cels
  int cur_cel = 0;
  bool bitmap_taken = false;  // SPRITETRANSFER took the bitmap; the next cel change restores one
  int x = 0, y = 0;
  bool flip_x = false, flip_y = false, scrollable = false;

  // Flags. A new sprite is hidden until show().
  bool enabled = false, live = true, visible = false, update_pending = false, paused = false;
  bool fixed_rate = false, animating = false, forward = true, break_loops = false;
  bool rect_pick = false, cel_callback = false;
  uint8_t pick_mode = 0;  // 0 visible only, 1 also while hidden, 2 never

  // Written instead of x/y/flip while !live (ext+0, ext+0x14).
  int shadow_x = 0, shadow_y = 0;
  bool shadow_flip_x = false, shadow_flip_y = false;

  // Cel range and cursor.
  uint16_t range_start = 0, range_end = 0, next_cel = 0;

  // Timers (ms): next deadlines and periods; pause_started is the pause timestamp.
  uint32_t next_speed = 0, next_motion = 0, speed_period = 0, motion_period = 0, pause_started = 0;

  std::vector<Part> parts;  // composite frame (<= 10 parts)
  bool parts_valid = false;  // drawn instead of the current cel while set and non-empty
  Rect bounds;
  int16_t extra_id = 0;
  Rect clip;  // per-sprite clip box, right/bottom exclusive
  bool has_clip = false;

  // Animation queue: a private copy whose records hold run-time state.
  std::vector<uint8_t> queue;
  size_t pc = SIZE_MAX;       // byte offset of the current record; SIZE_MAX = idle
  uint32_t loop_target = 0;   // queue length recorded by a posted op 3 (ext+0x10)
  bool queue_moved = false;   // moved by op 7/12, repaint pending (flags50 0x20)
  bool in_callback = false;   // inside the message or movie proc (flags50 0x04)
  bool pending_advance = false;  // advance when the message proc returns (flags51 0x02)
  uint32_t queue_gen = 0;     // bumped whenever the queue is dropped or replaced

  uint64_t serial = 0;     // unique per World, from 1, never reused (the address is)
  World* world = nullptr;  // owner; set by World::create
  bool removed = false;    // destroyed while a traversal was running
};

// A tiled background (type 20, mode 0): cols*rows tile views, row-major; bmp == nullptr is an
// empty cell. The map is centred on world (0, 0).
struct TileMap {
  int tile_w = 0, tile_h = 0, cols = 0, rows = 0;
  std::vector<BitmapView> tiles;
  int half_w() const { return (cols * tile_w) / 2; }
  int half_h() const { return (rows * tile_h) / 2; }
  Rect rect() const {
    return {-half_w(), -half_h(), -half_w() + cols * tile_w, -half_h() + rows * tile_h};
  }
};

class World {
 public:
  static constexpr int kMaxSprites = 400;

  World() = default;
  World(const World&) = delete;
  World& operator=(const World&) = delete;

  // Acquires every non-text cel from the cache. Fails with "sprite limit" at 400 sprites.
  Result<Sprite*> create(const SpriteDef& def, ResourceCache& cache);
  void destroy(Sprite* s, ResourceCache& cache);
  void clear(ResourceCache& cache);
  // Ascending level; equal levels keep creation order.
  const std::vector<std::unique_ptr<Sprite>>& sprites() const { return sprites_; }

  // Moves the sprite behind every sprite of level <= `level` (SPRITESETLEVEL), keeping the
  // order of the others.
  void set_level(Sprite* s, int16_t level);

  // SPRITESWAPORDER(repaint 0, only-if-above 1): exchanges the two sprites' list positions
  // when their levels match and `upper` is drawn after `lower`.
  bool swap_order(Sprite* upper, Sprite* lower);

  // Topmost sprite at world point (x, y) or nullptr (SPRITEPICKED).
  Sprite* pick(int x, int y) const;
  // SPRITEISPICKED: the same test for one sprite, without the view check.
  bool is_picked(const Sprite& s, int x, int y) const;
  // Bounds overlap; with `pixel`, also a pixel that is non-zero in both sprites. Visibility
  // and level rules are the caller's (SPRITEHITDETECT's flags).
  bool hit_detect(const Sprite& a, const Sprite& b, bool pixel) const;

  // Calls fn for every enabled, unpaused sprite in level order. The list is snapshotted, so fn
  // may create, destroy or re-level sprites: each sprite present at the start is visited at
  // most once (destroyed ones are skipped; new ones are not visited). Enabled/paused are
  // tested when the sprite's turn comes. Destroyed sprites stay allocated until the outermost
  // traversal ends.
  void for_each_animating(const std::function<void(Sprite&)>& fn);

  // Fired by advance_cel for sprites with cel_callback set.
  std::function<void(Sprite&)> on_cel_change;

  // While alive, destroyed sprites stay allocated (as during a traversal), so code that
  // runs callbacks can test `removed` afterwards.
  class Hold {
   public:
    explicit Hold(World& w) : w_(w) { w_.traversals_++; }
    ~Hold() {
      if (--w_.traversals_ == 0) w_.graveyard_.clear();
    }
    Hold(const Hold&) = delete;
    Hold& operator=(const Hold&) = delete;

   private:
    World& w_;
  };

  // SPRITEANIMATE: dispatches the current record of every enabled, unpaused
  // sprite with a queue, in level order, and advances completed ones. The sprite list is
  // snapshotted (for_each_animating): sprites created during the pass start on the next
  // call (the original also ran those created behind its cursor), destroyed ones are
  // skipped, and a nested animate from a callback dispatches the others again.
  void animate(uint32_t now);

  // Queue operands < 0x159F are read from this table (none = raw values).
  void set_var_table(VarTable* v) { vars_ = v; }
  VarTable* var_table() const { return vars_; }

  // Receives a copy of op 20/21/22 records.
  using MessageProc = std::function<void(Sprite&, const uint8_t* rec, size_t len)>;
  void set_message_proc(MessageProc p) { message_proc_ = std::move(p); }
  const MessageProc& message_proc() const { return message_proc_; }
  // SPRITESETSENDMSG: while disabled, message records wait (retried every tick).
  void set_messages_enabled(bool on) { messages_enabled_ = on; }
  bool messages_enabled() const { return messages_enabled_; }
  bool in_message_proc = false;  // reentrancy guard

  // Op 23. `movie_ref` is the record's movie resource index. Without a proc
  // the record completes. The proc returns playing = false when the movie is done: the record
  // completes and nothing is delivered. While it plays, `frame` (if set) becomes the sprite's
  // single bitmap; the pointer is only used until the sprite's next cel change.
  std::function<MovieDelivery(Sprite&, uint16_t movie_ref, uint32_t now)> movie_proc;
  // Called once per record, before its first movie_proc call (the record keeps a
  // "claimed" word). false: the movie is held by another sprite or is not loaded; the record is done.
  std::function<bool(Sprite&, uint16_t movie_ref)> movie_claim;
  // Draws the sprite into the background for comp_to_background(), which owns the conditions
  // and the hide (queue.h; Task 7 provides the drawing).
  std::function<void(Sprite&)> on_comp_to_background;
  // A queue COMP record reached under a tile map: nothing is stamped (the tile buffer is not a
  // DIB), the host traces it like the COMP command does.
  std::function<void()> on_comp_tile_map;

  // View clip box and scroll box (world coordinates, right/bottom exclusive).
  std::optional<Rect> clip_box, scroll_box;

  // A bitmap background and a tile map replace each other.
  void set_background(std::optional<BitmapView> bg) {
    background_ = bg;
    tile_map_.reset();
    background_gen_++;
  }
  const std::optional<BitmapView>& background() const { return background_; }
  void set_tile_map(std::optional<TileMap> m) {
    tile_map_ = std::move(m);
    background_.reset();
    background_gen_++;
  }
  // Changes whenever set_background() or set_tile_map() runs.
  uint32_t background_gen() const { return background_gen_; }
  const std::optional<TileMap>& tile_map() const { return tile_map_; }

  // Rectangles in world coordinates, scroll not applied: the background as render() places
  // it (the screen if there is none), that rectangle cut by the clip box, and the
  // area scrolling must keep covered.
  Rect background_rect() const;
  Rect view_rect() const;
  Rect scroll_visible_rect() const;

  int scroll_x = 0, scroll_y = 0;
  uint8_t fill_index = 0;
  Palette palette;  // master palette

 private:
  void release_cels(Sprite& s, ResourceCache& cache);
  void retire(std::unique_ptr<Sprite> s);
  std::vector<std::unique_ptr<Sprite>> sprites_;
  std::vector<std::unique_ptr<Sprite>> graveyard_;
  int traversals_ = 0;
  uint64_t next_serial_ = 1;
  uint32_t background_gen_ = 0;
  std::optional<BitmapView> background_;
  std::optional<TileMap> tile_map_;
  VarTable* vars_ = nullptr;
  MessageProc message_proc_;
  bool messages_enabled_ = true;
};

// Full redraw: fill, background (opaque), then visible sprites in level order (transparent).
// compose() on the whole surface.
void render(const World& w, Surface8& dst);

// ---- The drawing rules, shared by render() and Renderer (sprite/render.h) ----
// A World, Sprite or Bitmap field these functions read must also be in Renderer's record
// (sprite/render.cpp), or the dirty-rectangle frame goes stale.

// One bitmap a sprite draws, its rectangle in surface coordinates.
struct DrawPiece {
  BitmapView view;
  Rect rect;
};

// The library's view on a surf_w x surf_h surface (view_rect() in surface coordinates, cut to
// the surface): everything is drawn inside it. false: empty, only the fill is drawn.
bool surface_view(const World& w, int surf_w, int surf_h, Rect& out);

// Whether `s` is drawn inside `view` (from surface_view): `clip` gets its effective clip
// (view ∩ own clip box ∩ scroll box when scrollable) and `pieces` what it draws (cleared first;
// may be empty for a drawn sprite without a bitmap).
bool sprite_drawing(const World& w, const Sprite& s, const Rect& view, Rect& clip,
                    std::vector<DrawPiece>& pieces);

// Recomposes the given surface rectangles (right/bottom exclusive; cut to the surface; they may
// overlap) exactly as a full redraw: fill, the background or the tile buffer, then every visible
// sprite in drawing order with its own clip.
void compose(const World& w, Surface8& dst, const std::vector<Rect>& areas);

// Drawing half of comp-to-background: draws the sprite into `bg`, a surface with the background
// bitmap, clipped to the view. Like the original it does not undo the scroll offset.
void stamp_sprite(const World& w, const Sprite& s, Surface8& bg);

}  // namespace tg
