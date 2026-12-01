#include "services/audio_levels.h"

#include <algorithm>
#include <string>

#include "services/ini.h"

namespace tg {

namespace {
constexpr const char* kSection = "audio";
constexpr const char* kWaveKey = "WaveVolume";
constexpr const char* kMidiKey = "MidiVolume";
}  // namespace

uint16_t volume_step_word(uint16_t vol, bool up) {
  unsigned l = vol >> 11;  // 0..31
  if (up) {
    if (l <= 30) l++;
  } else if (l != 0) {
    l--;
  }
  return uint16_t(l * 0xFFFFu / 31);
}

uint16_t AudioLevels::load(const char* key) const {
  if (!ini_) return 0xFFFF;
  // GetPrivateProfileInt returns the value truncated to 16 bits (99999 -> 0x869F, -5 -> 0xFFFB).
  const uint16_t v = uint16_t(ini_->get_int(kSection, key, 0));
  return v == 0 ? uint16_t(0xFFFF) : v;
}

void AudioLevels::store(const char* key, uint16_t v) {
  if (ini_) ini_->set(kSection, key, std::to_string(v));
}

AudioLevels::AudioLevels(IniFile* ini) : ini_(ini) {
  wave_ = load(kWaveKey);
  music_ = load(kMidiKey);
}

void AudioLevels::step(uint8_t which, bool up) {
  if (which == 0 || which == 3) {
    wave_ = volume_step_word(wave_, up);
    store(kWaveKey, wave_);
  }
  if (which == 0 || which == 2) {
    music_ = volume_step_word(music_, up);
    store(kMidiKey, music_);
  }
}

void AudioLevels::mute(int8_t n) { muted_ = n < 0 ? !muted_ : n > 0; }

}  // namespace tg
