#include "gfx/blit.h"

#include <algorithm>
#include <cstring>
#include <memory>

namespace tg {

Rect place_bitmap(const BitmapView& v, int pos_x, int pos_y, int cel_off_x, int cel_off_y,
                  bool flip_x, bool flip_y) {
  const int w = v.bmp->hdr.width, h = v.bmp->hdr.height;
  Rect r;
  r.left = flip_x ? pos_x - cel_off_x - v.hot_x - (w - 1) / 2 : pos_x + cel_off_x + v.hot_x - (w - 1) / 2;
  r.top = flip_y ? pos_y - cel_off_y - v.hot_y - (h - 1) / 2 : pos_y + cel_off_y + v.hot_y - (h - 1) / 2;
  r.right = r.left + w;
  r.bottom = r.top + h;
  return r;
}

namespace {

// One display row of the destination and the visible source columns [x0, x1) on it. Source
// column x lands at row[org + x], or row[org - x] when mirrored; the clip keeps both in range.
struct Span {
  uint8_t* row;
  int org, x0, x1;
};

// Copies n source pixels to destination columns starting at source column x.
template <bool Mirror>
void copy_span(const Span& t, int x, const uint8_t* src, int n, bool skip0) {
  if constexpr (Mirror) {
    uint8_t* d = t.row + (t.org - x);
    if (skip0) {
      for (int i = 0; i < n; i++)
        if (src[i]) d[-i] = src[i];
    } else {
      for (int i = 0; i < n; i++) d[-i] = src[i];
    }
  } else {
    uint8_t* d = t.row + (t.org + x);
    if (skip0) {
      for (int i = 0; i < n; i++)
        if (src[i]) d[i] = src[i];
    } else {
      std::memcpy(d, src, size_t(n));
    }
  }
}

template <bool Mirror>
void fill_span(const Span& t, int x, uint8_t v, int n) {
  std::memset(t.row + (Mirror ? t.org - x - (n - 1) : t.org + x), v, size_t(n));
}

template <bool Mirror>
void blit_raw_row(const Span& t, const uint8_t* src, bool transparent) {
  copy_span<Mirror>(t, t.x0, src + t.x0, t.x1 - t.x0, transparent);
}

// Same opcodes as the row RLE decoder, with the sprite transparency rules. Each run covers source
// columns [x, x + len); only its part inside [x0, x1) is written, and decoding stops at x1.
template <bool Mirror>
void blit_rle_row(const Span& t, const std::vector<uint8_t>& s, size_t p, bool transparent) {
  const size_t n = s.size();
  int x = 0;
  while (p < n && x < t.x1) {
    const uint8_t b = s[p++];
    if (b == 0) return;
    if (b < 0x80) {
      if (p >= n) return;
      const uint8_t v = s[p++];
      const int a = std::max(x, t.x0), e = std::min(x + b, t.x1);
      if ((v || !transparent) && a < e) fill_span<Mirror>(t, a, v, e - a);
      x += b;
    } else {
      int count = b ^ 0xFF;
      const bool tested = (b == 0xFF) && transparent;
      if (b == 0xFF) {
        if (p >= n) return;
        count = s[p++];
      }
      const int avail = int(std::min(size_t(count), n - p));  // a cut stream ends the row
      const int a = std::max(x, t.x0), e = std::min(x + avail, t.x1);
      if (a < e) copy_span<Mirror>(t, a, s.data() + p + (a - x), e - a, tested);
      p += size_t(avail);
      x += count;
    }
  }
}

template <bool Mirror>
void blit_rows(Surface8& dst, const Bitmap& b, int top, int y0, int y1, Span t, bool flip_y,
               bool transparent) {
  const int h = b.hdr.height;
  const bool rle = b.hdr.flags & BMP_RLE;
  for (int dy = y0; dy < y1; dy++) {
    const int y = flip_y ? h - 1 - (dy - top) : dy - top;
    t.row = dst.px.data() + size_t(dy) * size_t(dst.w);
    if (rle) {
      blit_rle_row<Mirror>(t, b.data, b.row_offsets[size_t(y)], transparent);
    } else {
      const int src_row = (b.hdr.flags & BMP_TOPDOWN) ? y : h - 1 - y;
      blit_raw_row<Mirror>(t, b.data.data() + size_t(src_row) * b.hdr.stride, transparent);
    }
  }
}

}  // namespace

void blit(Surface8& dst, const BitmapView& v, int left, int top, bool flip_x, bool flip_y,
          bool transparent) {
  blit(dst, v, left, top, flip_x, flip_y, transparent, Rect{0, 0, dst.w, dst.h});
}

void blit(Surface8& dst, const BitmapView& v, int left, int top, bool flip_x, bool flip_y,
          bool transparent, const Rect& clip) {
  const Bitmap& b = *v.bmp;
  const int w = b.hdr.width, h = b.hdr.height;
  // Visible destination columns [c0, c1) and rows [y0, y1): the bitmap, the surface and the clip.
  const int c0 = std::max({left, clip.left, 0}), c1 = std::min({left + w, clip.right, dst.w});
  const int y0 = std::max({top, clip.top, 0}), y1 = std::min({top + h, clip.bottom, dst.h});
  if (c0 >= c1 || y0 >= y1) return;
  Span t{nullptr, 0, 0, 0};
  if (flip_x) {
    t.org = left + w - 1;  // source x at column left + w - 1 - x
    t.x0 = t.org - (c1 - 1);
    t.x1 = t.org - c0 + 1;
    blit_rows<true>(dst, b, top, y0, y1, t, flip_y, transparent);
  } else {
    t.org = left;
    t.x0 = c0 - left;
    t.x1 = c1 - left;
    blit_rows<false>(dst, b, top, y0, y1, t, flip_y, transparent);
  }
}

void merge_into(Bitmap& dst, const BitmapView& src, int left, int top) {
  if (!src.bmp) return;
  std::unique_ptr<Bitmap> own;  // a copy when merging a bitmap into itself
  BitmapView v = src;
  if (src.bmp == &dst) {
    own = std::make_unique<Bitmap>(dst);
    v.bmp = own.get();
  }
  const int w = dst.hdr.width, h = dst.hdr.height;
  if ((dst.hdr.flags & BMP_RLE) || !(dst.hdr.flags & BMP_TOPDOWN) || dst.hdr.stride != w) {
    dst.data = bitmap_pixels_topdown(dst);
    dst.row_offsets.clear();
    dst.hdr.flags = uint16_t((dst.hdr.flags & ~BMP_RLE) | BMP_TOPDOWN);
    dst.hdr.stride = uint16_t(w);
  }
  if (dst.data.size() != size_t(w) * size_t(h)) dst.data.resize(size_t(w) * size_t(h), 0);
  Surface8 surface(0, 0);
  surface.w = w;
  surface.h = h;
  surface.px.swap(dst.data);
  blit(surface, v, left, top, false, false, true);
  surface.px.swap(dst.data);
  dst.version = new_bitmap_version();
}

}  // namespace tg
