// Sprite state transitions: cel ranges, show/hide, live/shadow, timers, pause, bounds.
#pragma once

#include <cstdint>
#include <vector>

#include "sprite/world.h"

namespace tg {

// Both ends must be < ncels, else nothing changes and 0 is returned.
// Sets animating/forward, next = cur if cur lies in the range else start, and the update flag.
// Returns |end - start| + 1.
uint16_t set_range(Sprite& s, uint16_t end, uint16_t start, uint16_t cur);

// If cel_callback is set and World::on_cel_change exists, clears cel_callback
// (one-shot) and enabled, calls the hook, then sets enabled again (unless the sprite was
// destroyed or a nested callback took over). Returns false if the sprite was destroyed;
// callers outside a traversal must hold a World::Hold.
bool fire_cel_callback(Sprite& s);

// Fires the cel callback, drops the parts, shows `next`, steps `next` with
// wrap at the range end, recomputes the bounds, clears the update flag.
void advance_cel(Sprite& s);

// SPRITESHOW without repaint (call invalidate for that): nothing happens if already visible
// on `cel`; otherwise go live, become visible (if there are cels), drop the composite frame
// and queue `cel` as the next cel. A cel >= ncels (0xFFFF = "current") leaves the cursor alone.
void show(Sprite& s, uint16_t cel);
// SPRITEHIDE without repaint: invisible, composite frame dropped.
void hide(Sprite& s);

// No repaint. Going dark saves position and flips to the shadow; going live
// restores them and recomputes the bounds.
void set_live(Sprite& s, bool live);

// No repaint. A live sprite first applies a pending cel update; the position
// is written to the shadow instead while !live.
void set_position(Sprite& s, int x, int y, bool relative = false);

// next = (fixed_rate && next != 0 ? next : now) + period.
void reschedule(uint32_t& next, uint32_t period, bool fixed_rate, uint32_t now);

// Resuming shifts the motion deadline by the paused time; the speed deadline
// is untouched.
void pause(Sprite& s, bool on, uint32_t now);

// The current cel's bitmap, ignoring composite parts; nullptr if there is none.
const BitmapView* current_view(const Sprite& s);

// Union of the parts (parts mode) or the rect of the current cel; empty if the sprite never
// had a bitmap. A sprite whose bitmap was taken keeps its bounds.
Rect compute_bounds(const Sprite& s);

// The original's repaint without painting: a visible, live sprite applies its pending cel update.
void invalidate(Sprite& s);

// SPRITETRANSFER: dst takes over src's position and on-screen look (`shown` = src's current
// bitmaps, drawn as a composite until dst changes cel); src is left hidden and without a bitmap
// until its next cel change.
void transfer_display(Sprite& dst, Sprite& src, std::vector<Part> shown);

// Adds (dx, dy) to the stored coordinates of an active op 5/9 record: the targets, and with
// `start_too` the start point as well (SPRITEOFFSET).
void offset_path(Sprite& s, int dx, int dy, bool start_too);

// SPRITESCROLL: clamps the delta so the background keeps covering the scroll-visible rect
// (no clamp without a background), then moves the scroll and the stored paths
// of scrollable sprites. Positions and `bounds` do not change (bounds exclude the scroll).
void scroll_world(World& w, int dx, int dy);

// SPRITEREPLACEBITMAP: every cel showing `old` shows `now` instead (null `old` matches nothing).
// If a cel matched and the sprite currently draws `old` (its current cel, or a composite part,
// which is replaced too), the bounds are recomputed and a pending cel change is dropped. Parts
// holding `old` are replaced in any case, so no stale pointer is left. Returns whether a cel
// matched.
bool replace_bitmap(Sprite& s, const Bitmap* old, const BitmapView& now);

// Pixel (x, y) of the bitmap as displayed (top row first, flips applied); 0 outside.
uint8_t bitmap_pixel(const BitmapView& v, int x, int y, bool flip_x, bool flip_y);

}  // namespace tg
