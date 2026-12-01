// Type-1 bitmaps and type-13 aliases.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/result.h"

namespace tg {

class ResFile;

constexpr uint16_t BMP_RLE = 0x80;
constexpr uint16_t BMP_TOPDOWN = 0x40;
constexpr uint16_t BMP_VFLIP = 0x20;
constexpr uint16_t BMP_HFLIP = 0x10;
constexpr size_t kBitmapHeaderSize = 0x14;
constexpr uint16_t kMaxBitmapDim = 4096;  // larger headers are rejected as corrupt

struct BitmapHeader {
  uint16_t width = 0, stride = 0, height = 0, flags = 0;
  int16_t hot_x = 0, hot_y = 0;
  uint16_t own_ref = 0;
};

// A fresh content stamp: strictly increasing, process-wide, never repeated.
uint64_t new_bitmap_version();

struct Bitmap {
  BitmapHeader hdr;
  // LZW: stride*height pixels in memory order (bottom-up unless BMP_TOPDOWN).
  // RLE: the row stream that follows the row-offset table.
  std::vector<uint8_t> data;
  // RLE only: stream offset of each *display* row (top row first).
  std::vector<uint16_t> row_offsets;
  // Identifies the content: a new object or any in-place change of data / row_offsets / hdr gets a
  // new stamp (version = new_bitmap_version()); a copy keeps its source's until it is changed.
  // (address, version) therefore never repeats with different pixels, even for a reused address.
  uint64_t version = new_bitmap_version();
};

struct BitmapAlias {
  uint16_t base_ref = 0;
  uint16_t flags = 0;
  int16_t hot_x = 0, hot_y = 0;
};

// What a sprite cel draws: shared pixels plus per-view flags and hot spot.
struct BitmapView {
  const Bitmap* bmp = nullptr;
  uint16_t flags = 0;
  int16_t hot_x = 0, hot_y = 0;
};

Result<BitmapHeader> parse_bitmap_header(const uint8_t* raw, size_t n);
Result<Bitmap> parse_bitmap(const uint8_t* raw, size_t n);
Result<BitmapAlias> parse_alias(const uint8_t* raw, size_t n);
// Reads only the 20-byte header of type-1 resource `index`.
Result<BitmapHeader> read_bitmap_header(ResFile& f, uint16_t index);

// width*height pixels, top row first (RLE rows decoded via row_offsets).
std::vector<uint8_t> bitmap_pixels_topdown(const Bitmap& b);

}  // namespace tg
