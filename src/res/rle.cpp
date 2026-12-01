#include "res/rle.h"

#include <cstring>

namespace tg {

namespace {

// Decodes one row from *p; on success *p points past the row's 00 terminator.
Status decode_row(const uint8_t* s, size_t n, size_t* p, uint16_t width, uint8_t* dst) {
  size_t x = 0;
  for (;;) {
    if (*p >= n) return Status::fail("rle: stream truncated");
    const uint8_t b = s[(*p)++];
    if (b == 0) return Status::success();
    size_t count;
    if (b < 0x80) {
      if (*p >= n) return Status::fail("rle: stream truncated");
      count = b;
      if (x + count > width) return Status::fail("rle: row overrun");
      std::memset(dst + x, s[(*p)++], count);
    } else {
      count = b ^ 0xFF;
      if (b == 0xFF) {
        if (*p >= n) return Status::fail("rle: stream truncated");
        count = s[(*p)++];
      }
      if (n - *p < count) return Status::fail("rle: stream truncated");
      if (x + count > width) return Status::fail("rle: row overrun");
      std::memcpy(dst + x, s + *p, count);
      *p += count;
    }
    x += count;
  }
}

}  // namespace

Result<std::vector<uint8_t>> rle_expand(const uint8_t* stream, size_t n, uint16_t width,
                                        uint16_t stride, uint16_t height) {
  std::vector<uint8_t> out(size_t(stride) * height, 0);
  size_t p = 0;
  for (uint16_t row = 0; row < height; row++) {
    if (Status s = decode_row(stream, n, &p, width, out.data() + size_t(row) * stride); !s)
      return s.error();
  }
  return Result<std::vector<uint8_t>>::ok(std::move(out));
}

Status rle_decode_row(const uint8_t* stream, size_t n, size_t off, uint16_t width, uint8_t* dst) {
  std::memset(dst, 0, width);
  size_t p = off;
  return decode_row(stream, n, &p, width, dst);
}

}  // namespace tg
