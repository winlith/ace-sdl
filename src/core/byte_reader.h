// Bounds-checked little-endian reads over a byte span.
#pragma once

#include <cstddef>
#include <cstdint>

namespace tg {

class ByteReader {
 public:
  ByteReader(const uint8_t* data, size_t size) : data_(data), size_(size) {}

  // Each returns false (leaving `out` untouched) when [off, off+n) is outside the span.
  bool u8(size_t off, uint8_t& out) const;
  bool u16(size_t off, uint16_t& out) const;
  bool i16(size_t off, int16_t& out) const;
  bool u32(size_t off, uint32_t& out) const;

  bool has(size_t off, size_t n) const { return off <= size_ && size_ - off >= n; }
  size_t size() const { return size_; }
  const uint8_t* data() const { return data_; }

 private:
  const uint8_t* data_;
  size_t size_;
};

}  // namespace tg
