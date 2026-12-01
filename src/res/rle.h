// Row RLE bitmaps.
//
// Per row: 00 = end of row; 01..7F n,v = run; 80..FE = (n^FF) literal bytes;
// FF n = n literal bytes. A 00 right after a row end terminates the bitmap.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/result.h"

namespace tg {

// Sequential expansion into stride*height bytes in memory order (bottom-up), pad bytes 0.
// Matches the local reference tool res7l.py rle_decode. Used for testing/hashing; drawing uses the stream directly.
Result<std::vector<uint8_t>> rle_expand(const uint8_t* stream, size_t n, uint16_t width,
                                        uint16_t stride, uint16_t height);

// Decodes the single row starting at stream[off] into dst[0..width) (values as stored;
// runs of 0 write 0). Fails on overrun or truncation.
Status rle_decode_row(const uint8_t* stream, size_t n, size_t off, uint16_t width, uint8_t* dst);

}  // namespace tg
