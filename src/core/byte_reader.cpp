#include "core/byte_reader.h"

namespace tg {

bool ByteReader::u8(size_t off, uint8_t& out) const {
  if (!has(off, 1)) return false;
  out = data_[off];
  return true;
}

bool ByteReader::u16(size_t off, uint16_t& out) const {
  if (!has(off, 2)) return false;
  out = uint16_t(data_[off] | (data_[off + 1] << 8));
  return true;
}

bool ByteReader::i16(size_t off, int16_t& out) const {
  uint16_t v;
  if (!u16(off, v)) return false;
  out = int16_t(v);
  return true;
}

bool ByteReader::u32(size_t off, uint32_t& out) const {
  if (!has(off, 4)) return false;
  out = uint32_t(data_[off]) | (uint32_t(data_[off + 1]) << 8) |
        (uint32_t(data_[off + 2]) << 16) | (uint32_t(data_[off + 3]) << 24);
  return true;
}

}  // namespace tg
