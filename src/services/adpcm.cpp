#include "services/adpcm.h"

#include <algorithm>

#include "services/audio.h"

namespace tg {

namespace {

const int16_t kStep[89] = {
    7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,    25,
    28,    31,    34,    37,    41,    45,    50,    55,    60,    66,    73,    80,    88,    97,
    107,   118,   130,   143,   157,   173,   190,   209,   230,   253,   279,   307,   337,   371,
    408,   449,   494,   544,   598,   658,   724,   796,   876,   963,   1060,  1166,  1282,  1411,
    1552,  1707,  1878,  2066,  2272,  2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,
    5894,  6484,  7132,  7845,  8630,  9493,  10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350,
    22385, 24623, 27086, 29794, 32767};
const int kIndexAdjust[8] = {-1, -1, -1, -1, 2, 4, 6, 8};

struct Ima {
  int pred = 0, index = 0;
  int16_t decode(unsigned nib) {
    const int step = kStep[index];
    int d = step >> 3;
    if (nib & 4) d += step;
    if (nib & 2) d += step >> 1;
    if (nib & 1) d += step >> 2;
    if (nib & 8) d = -d;
    pred = std::clamp(pred + d, -32768, 32767);
    index = std::clamp(index + kIndexAdjust[nib & 7], 0, 88);
    return int16_t(pred);
  }
};

}  // namespace

Result<WaveSource> parse_wave(const uint8_t* res, size_t n) {
  auto h = parse_wave_header(res, n);
  if (!h.ok()) return h.error();
  const uint16_t channels = uint16_t(res[12 + 2] | res[12 + 3] << 8);
  const uint32_t rate = uint32_t(res[12 + 4]) | uint32_t(res[12 + 5]) << 8 |
                        uint32_t(res[12 + 6]) << 16 | uint32_t(res[12 + 7]) << 24;
  const WaveInfo& w = h.value();
  if (channels < 1 || channels > 2) return Result<WaveSource>::fail("wave: unsupported channel count");
  if (rate < 4000 || rate > 96000) return Result<WaveSource>::fail("wave: bad sample rate");
  if (!w.compressed && w.bits != 8 && w.bits != 16)
    return Result<WaveSource>::fail("wave: unsupported sample size");

  const size_t len = std::min<size_t>(w.data_size, n - kWaveHeaderSize);
  WaveSource s;
  s.channels = channels;
  s.rate = int(rate);
  s.data_ = res + kWaveHeaderSize;
  if (w.compressed) {
    s.kind_ = WaveSource::Kind::kIma;
    s.samples = len * 2;
  } else if (w.bits == 16) {
    s.kind_ = WaveSource::Kind::kRaw16;
    s.samples = len / 2;
  } else {
    s.kind_ = WaveSource::Kind::kRaw8;
    s.samples = len;
  }
  return Result<WaveSource>::ok(s);
}

WaveSource WaveSource::of(const Pcm& pcm) {
  WaveSource s;
  s.channels = pcm.channels;
  s.rate = pcm.rate;
  s.samples = pcm.samples.size();
  s.pcm_ = pcm.samples.data();
  return s;
}

void WaveSource::decode_into(int16_t* dst, size_t count, int dst_channels) const {
  count = std::min(count, samples);
  const bool dup = dst_channels == 2 && channels == 1;
  const auto put = [&dst, dup](int16_t v) {
    *dst++ = v;
    if (dup) *dst++ = v;
  };
  switch (kind_) {
    case Kind::kPcm:
      for (size_t i = 0; i < count; i++) put(pcm_[i]);
      break;
    case Kind::kIma: {
      // Low nibble first; in stereo the low nibble is the left channel, the high one the right.
      Ima left, right;
      Ima& second = channels == 2 ? right : left;
      for (size_t i = 0; i < count / 2; i++) {
        put(left.decode(data_[i] & 15));
        put(second.decode(data_[i] >> 4));
      }
      if (count % 2) put(left.decode(data_[count / 2] & 15));
      break;
    }
    case Kind::kRaw16:
      for (size_t i = 0; i < count; i++) put(int16_t(data_[2 * i] | data_[2 * i + 1] << 8));
      break;
    case Kind::kRaw8:
      for (size_t i = 0; i < count; i++) put(int16_t((int(data_[i]) - 128) * 256));
      break;
  }
}

Result<Pcm> decode_wave(const uint8_t* res, size_t n) {
  auto s = parse_wave(res, n);
  if (!s.ok()) return s.error();
  const WaveSource& src = s.value();
  Pcm pcm;
  pcm.channels = src.channels;
  pcm.rate = src.rate;
  pcm.samples.resize(src.samples);
  src.decode_into(pcm.samples.data(), src.samples, src.channels);
  return Result<Pcm>::ok(std::move(pcm));
}

}  // namespace tg
