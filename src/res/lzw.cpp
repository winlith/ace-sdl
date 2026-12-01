#include "res/lzw.h"

#include <algorithm>
#include <string>

#include "core/byte_reader.h"

namespace tg {

namespace {

constexpr uint16_t kMethodStored = 0x0000;
constexpr uint16_t kMethodEnd = 0xE000;

// One LZW sub-block: fixed-width MSB-first codes, dictionary
// reset per sub-block, code (1<<nbits)-1 terminates, no clear code, growth stops at
// (1<<nbits)-2.
Status decode_block(const uint8_t* src, size_t n, int nbits, size_t limit, std::vector<uint8_t>& out) {
  const uint32_t end_code = (1u << nbits) - 1;
  const uint32_t max_code = end_code - 1;
  std::vector<uint16_t> prefix(end_code);
  std::vector<uint8_t> suffix(end_code);
  std::vector<uint16_t> length(end_code);
  for (uint32_t i = 0; i < 256; i++) {
    suffix[i] = uint8_t(i);
    length[i] = 1;
  }
  uint32_t next = 256;
  size_t pos = 0;
  uint32_t bitbuf = 0;
  int bitcnt = 0;

  auto read = [&](uint32_t& code) -> bool {
    while (bitcnt < nbits) {
      if (pos >= n) return false;
      bitbuf = ((bitbuf << 8) | src[pos++]) & 0xFFFFFF;
      bitcnt += 8;
    }
    bitcnt -= nbits;
    code = (bitbuf >> bitcnt) & end_code;
    return true;
  };
  // Appends the string for `code` (must be < next) to out.
  auto emit = [&](uint32_t code) -> bool {
    size_t len = length[code];
    if (out.size() + len > limit) return false;
    size_t at = out.size();
    out.resize(at + len);
    for (size_t i = len; i-- > 0;) {
      out[at + i] = suffix[code];
      code = prefix[code];
    }
    return true;
  };

  uint32_t code;
  if (!read(code)) return Status::fail("lzw: truncated sub-block");
  if (code == end_code) return Status::success();
  if (code >= 256) return Status::fail("lzw: first code is not a literal");
  if (!emit(code)) return Status::fail("lzw: output overrun");
  uint32_t old = code;
  for (;;) {
    if (!read(code)) return Status::fail("lzw: truncated sub-block");
    if (code == end_code) return Status::success();
    uint8_t first;
    size_t before = out.size();
    if (code < next) {
      if (!emit(code)) return Status::fail("lzw: output overrun");
      first = out[before];
    } else if (code == next && next <= max_code) {
      // KwKwK: str(old) + first(str(old))
      if (!emit(old)) return Status::fail("lzw: output overrun");
      first = out[before];
      if (out.size() + 1 > limit) return Status::fail("lzw: output overrun");
      out.push_back(first);
    } else {
      return Status::fail("lzw: invalid code " + std::to_string(code));
    }
    if (next <= max_code) {
      prefix[next] = uint16_t(old);
      suffix[next] = first;
      length[next] = uint16_t(length[old] + 1);
      next++;
    }
    old = code;
  }
}

}  // namespace

Result<std::vector<uint8_t>> lzw_decode(const uint8_t* src, size_t n, size_t expected_size) {
  ByteReader r(src, n);
  std::vector<uint8_t> out;
  // Callers bound expected_size, but never trust it for more than the input could plausibly expand to.
  out.reserve(std::min(expected_size, n * 64));
  size_t pos = 0;
  for (;;) {
    uint16_t h;
    if (!r.u16(pos, h)) return Error{"lzw: stream truncated (no end marker)"};
    pos += 2;
    const uint16_t method = h & 0xE000;
    const size_t len = h & 0x1FFF;
    if (method == kMethodEnd) break;
    if (!r.has(pos, len)) return Error{"lzw: chunk past end of stream"};
    if (method == kMethodStored) {
      if (out.size() + len > expected_size) return Error{"lzw: output overrun"};
      out.insert(out.end(), src + pos, src + pos + len);
    } else if (method == 0x4000 || method == 0x6000 || method == 0x8000) {
      const int nbits = method == 0x4000 ? 10 : method == 0x6000 ? 11 : 12;
      size_t p = pos;
      const size_t end = pos + len;
      while (p < end) {
        uint16_t sub;
        if (p + 2 > end || !r.u16(p, sub) || end - p - 2 < sub) return Error{"lzw: sub-block past end of chunk"};
        if (Status s = decode_block(src + p + 2, sub, nbits, expected_size, out); !s) return s.error();
        p += 2 + sub;
      }
    } else {
      return Error{"lzw: bad compression method 0x" + std::to_string(method >> 13)};
    }
    pos += len;
  }
  if (out.size() != expected_size)
    return Error{"lzw: decoded " + std::to_string(out.size()) + " bytes, expected " +
                 std::to_string(expected_size)};
  return Result<std::vector<uint8_t>>::ok(std::move(out));
}

}  // namespace tg
