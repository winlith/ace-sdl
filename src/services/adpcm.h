// Type-9 wave resources to PCM: headerless IMA ADPCM
// or raw PCM.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/result.h"

namespace tg {

struct Pcm {
  int channels = 0;
  int rate = 0;
  std::vector<int16_t> samples;  // interleaved
};

// A wave ready to decode into a buffer the caller owns (a sound device's own sample buffer, without
// an intermediate Pcm): a parsed resource, or decoded samples. It points into the resource or the
// Pcm, which must outlive it.
class WaveSource {
 public:
  int channels = 0;
  int rate = 0;
  size_t samples = 0;  // interleaved, as decode_wave makes them

  // Writes the first `count` (<= samples) interleaved samples to `dst`: as they are when
  // dst_channels == channels, each twice when a mono wave goes to dst_channels == 2.
  void decode_into(int16_t* dst, size_t count, int dst_channels) const;
  static WaveSource of(const Pcm& pcm);

 private:
  friend Result<WaveSource> parse_wave(const uint8_t* res, size_t n);
  enum class Kind { kPcm, kIma, kRaw16, kRaw8 } kind_ = Kind::kPcm;
  const uint8_t* data_ = nullptr;  // the resource's sample bytes (kIma, kRaw16, kRaw8)
  const int16_t* pcm_ = nullptr;   // kPcm
};

// `res` is the whole resource including the 28-byte header. A data size larger than the resource
// is cut to what is there. 8-bit raw PCM is widened to 16 bits as (b - 128) << 8.
Result<WaveSource> parse_wave(const uint8_t* res, size_t n);
// parse_wave, then every sample decoded into a Pcm.
Result<Pcm> decode_wave(const uint8_t* res, size_t n);

}  // namespace tg
