// Read-only view of one command record. Offsets past the end read as 0; callers validate
// the record length with cmd_length() first, so short reads only happen for optional fields.
#pragma once

#include <cstddef>
#include <cstdint>

namespace tg {

struct CmdView {
  const uint8_t* p;
  size_t len;

  uint8_t b(size_t off) const { return off < len ? p[off] : 0; }
  uint16_t w(size_t off) const {
    return off <= len && len - off >= 2 ? uint16_t(p[off] | p[off + 1] << 8) : 0;
  }
  int16_t s(size_t off) const { return int16_t(w(off)); }
  uint16_t op() const { return w(0); }
};

}  // namespace tg
