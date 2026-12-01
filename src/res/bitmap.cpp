#include "res/bitmap.h"

#include <cstring>
#include <string>

#include "core/byte_reader.h"
#include "res/lzw.h"
#include "res/resfile.h"
#include "res/rle.h"

namespace tg {

uint64_t new_bitmap_version() {
  // Plain counter: bitmaps are only created and changed on the main thread (the audio thread never
  // touches them), so it needs no atomic.
  static uint64_t counter = 0;
  return ++counter;
}

Result<BitmapHeader> parse_bitmap_header(const uint8_t* raw, size_t n) {
  ByteReader r(raw, n);
  if (!r.has(0, kBitmapHeaderSize)) return Error{"bitmap: truncated header"};
  uint16_t hsize;
  BitmapHeader h;
  r.u16(0, hsize);
  r.u16(2, h.width);
  r.u16(4, h.stride);
  r.u16(6, h.height);
  r.u16(8, h.flags);
  r.i16(10, h.hot_x);
  r.i16(12, h.hot_y);
  r.u16(14, h.own_ref);
  if (hsize != kBitmapHeaderSize) return Error{"bitmap: unexpected header size " + std::to_string(hsize)};
  // Sanity limits applied before anything is allocated from these values. Every shipped
  // bitmap has stride == (width+3)&~3 and is at most 1898 pixels wide.
  if (h.width > kMaxBitmapDim || h.height > kMaxBitmapDim)
    return Error{"bitmap: implausible size " + std::to_string(h.width) + "x" + std::to_string(h.height)};
  if (h.stride != ((h.width + 3) & ~3)) return Error{"bitmap: stride does not match width"};
  return Result<BitmapHeader>::ok(h);
}

Result<Bitmap> parse_bitmap(const uint8_t* raw, size_t n) {
  auto hr = parse_bitmap_header(raw, n);
  if (!hr) return hr.error();
  Bitmap b;
  b.hdr = hr.value();
  const uint8_t* body = raw + kBitmapHeaderSize;
  const size_t body_n = n - kBitmapHeaderSize;
  const size_t h = b.hdr.height;

  if (b.hdr.flags & BMP_RLE) {
    const size_t table = 2 * h;
    if (body_n < table) return Error{"bitmap: truncated row table"};
    ByteReader tr(body, body_n);
    b.data.assign(body + table, body + body_n);
    b.row_offsets.resize(h);
    for (size_t y = 0; y < h; y++) {
      uint16_t off;
      tr.u16(2 * y, off);
      if (off < table || off - table >= b.data.size())
        return Error{"bitmap: row offset " + std::to_string(y) + " outside the RLE stream"};
      b.row_offsets[y] = uint16_t(off - table);
    }
  } else {
    auto px = lzw_decode(body, body_n, size_t(b.hdr.stride) * h);
    if (!px) return Error{"bitmap: " + px.error().message};
    b.data = px.take();
  }
  return Result<Bitmap>::ok(std::move(b));
}

Result<BitmapAlias> parse_alias(const uint8_t* raw, size_t n) {
  ByteReader r(raw, n);
  if (!r.has(0, 8)) return Error{"alias: truncated"};
  BitmapAlias a;
  r.u16(0, a.base_ref);
  r.u16(2, a.flags);
  r.i16(4, a.hot_x);
  r.i16(6, a.hot_y);
  return Result<BitmapAlias>::ok(a);
}

Result<BitmapHeader> read_bitmap_header(ResFile& f, uint16_t index) {
  if (index >= f.index().size() || f.index()[index].type != 1)
    return Error{"resource " + std::to_string(index) + ": not a bitmap"};
  auto raw = f.read_resource_prefix(index, kBitmapHeaderSize);
  if (!raw) return raw.error();
  return parse_bitmap_header(raw.value().data(), raw.value().size());
}

std::vector<uint8_t> bitmap_pixels_topdown(const Bitmap& b) {
  const size_t w = b.hdr.width, h = b.hdr.height, stride = b.hdr.stride;
  std::vector<uint8_t> out(w * h, 0);
  for (size_t y = 0; y < h; y++) {
    uint8_t* dst = out.data() + y * w;
    if (b.hdr.flags & BMP_RLE) {
      rle_decode_row(b.data.data(), b.data.size(), b.row_offsets[y], uint16_t(w), dst);
    } else {
      const size_t src_row = (b.hdr.flags & BMP_TOPDOWN) ? y : h - 1 - y;
      std::memcpy(dst, b.data.data() + src_row * stride, w);
    }
  }
  return out;
}

}  // namespace tg
