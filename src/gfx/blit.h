// Bitmap placement and blitting into a Surface8.
#pragma once

#include "gfx/surface.h"
#include "res/bitmap.h"

namespace tg {

struct Rect {
  int left = 0, top = 0, right = 0, bottom = 0;
};

// Bitmap rectangle for a sprite at (pos_x, pos_y), in the same coordinate space as pos.
// left = pos.x + cel_off.x + hot.x - (w-1)/2, mirrored terms when flipped (C truncation).
Rect place_bitmap(const BitmapView& v, int pos_x, int pos_y, int cel_off_x, int cel_off_y,
                  bool flip_x, bool flip_y);

// Draws the view with its top-left at (left, top), clipped to the surface.
// Raw: index 0 is skipped when `transparent`. RLE: runs of 0 skip, 0xFF literals skip 0,
// 0x80..0xFE literals are copied opaquely (the original's rule).
void blit(Surface8& dst, const BitmapView& v, int left, int top, bool flip_x, bool flip_y,
          bool transparent);

// The same, also clipped to `clip` (surface coordinates, right/bottom exclusive; an empty or
// inverted rectangle draws nothing). Writes exactly the pixels of the unclipped blit inside it.
void blit(Surface8& dst, const BitmapView& v, int left, int top, bool flip_x, bool flip_y,
          bool transparent, const Rect& clip);

// SPRITEDIBMERGE (with no flip): draws `src` into `dst`'s own pixels with
// its top-left at (left, top) of dst, clipped, with blit()'s transparency. `dst` is first turned
// into raw top-down rows (stride = width) if it is not already; its picture is unchanged.
// `src` may show `dst` itself.
void merge_into(Bitmap& dst, const BitmapView& src, int left, int top);

}  // namespace tg
