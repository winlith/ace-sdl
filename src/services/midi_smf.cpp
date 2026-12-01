#include "services/midi_smf.h"

#include <algorithm>

#include "services/audio.h"

namespace tg {

namespace {

void vlq(std::vector<uint8_t>& out, uint32_t v) {
  uint8_t buf[5];
  int k = 0;
  buf[k++] = v & 0x7F;
  while (v >>= 7) buf[k++] = uint8_t(0x80 | (v & 0x7F));
  while (k) out.push_back(buf[--k]);
}

void be32(std::vector<uint8_t>& out, uint32_t v) {
  for (int s = 24; s >= 0; s -= 8) out.push_back(uint8_t(v >> s));
}

}  // namespace

Result<std::vector<uint8_t>> midi_to_smf(const uint8_t* res, size_t n) {
  if (!res || n < 6) return Result<std::vector<uint8_t>>::fail("midi resource shorter than 6 bytes");
  const uint32_t size = uint32_t(res[0]) | uint32_t(res[1]) << 8 | uint32_t(res[2]) << 16 |
                        uint32_t(res[3]) << 24;
  const size_t count = std::min<size_t>(size / 4, (n - 6) / 4);

  std::vector<uint8_t> trk = {0x00, 0xFF, 0x51, 0x03, 0x0F, 0x42, 0x40};  // 1,000,000 us/qn
  uint32_t delta = 0;
  for (size_t i = 0; i < count; i++) {
    const uint8_t* p = res + 6 + 4 * i;
    const uint32_t ev = uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 |
                        uint32_t(p[3]) << 24;
    if (ev & 0xF0000000u) {
      delta += midi_delay_ms(ev);
      continue;
    }
    const uint8_t st = uint8_t(ev);
    if (st < 0x80 || st >= 0xF0) continue;
    const bool one = (st & 0xF0) == 0xC0 || (st & 0xF0) == 0xD0;
    vlq(trk, delta);
    delta = 0;
    trk.push_back(st);
    trk.push_back(uint8_t((ev >> 8) & 0x7F));
    if (!one) trk.push_back(uint8_t((ev >> 16) & 0x7F));
  }
  vlq(trk, delta);
  trk.insert(trk.end(), {0xFF, 0x2F, 0x00});

  std::vector<uint8_t> out = {'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 0, 0, 1, 0x03, 0xE8,
                              'M', 'T', 'r', 'k'};
  be32(out, uint32_t(trk.size()));
  out.insert(out.end(), trk.begin(), trk.end());
  return Result<std::vector<uint8_t>>::ok(std::move(out));
}

}  // namespace tg
