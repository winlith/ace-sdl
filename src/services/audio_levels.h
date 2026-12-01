// The player's wave and music volume levels: one 16-bit word per category,
// kept in the INI's [audio] section like the original, and the mute flag.
#pragma once

#include <cstdint>

namespace tg {

class IniFile;

// The 5-bit level (vol >> 11) moves one step, the word becomes level*0xFFFF/31.
uint16_t volume_step_word(uint16_t vol, bool up);

class AudioLevels {
 public:
  // Reads WaveVolume / MidiVolume; 0 or absent means "not set" = full volume.
  explicit AudioLevels(IniFile* ini);

  uint16_t wave() const { return wave_; }
  uint16_t music() const { return music_; }
  // which: 0 = music and waves, 2 = music, 3 = waves; 1 (CD) is ignored.
  void step(uint8_t which, bool up);
  // n < 0 toggles, 0 unmutes, > 0 mutes. The stored levels are unchanged.
  void mute(int8_t n);
  bool muted() const { return muted_; }
  // The output's master volumes, 0..128; 0 while muted.
  int wave_master() const { return muted_ ? 0 : wave_ * 128 / 0xFFFF; }
  int music_master() const { return muted_ ? 0 : music_ * 128 / 0xFFFF; }

 private:
  uint16_t load(const char* key) const;
  void store(const char* key, uint16_t v);

  IniFile* ini_;
  uint16_t wave_ = 0xFFFF;
  uint16_t music_ = 0xFFFF;
  bool muted_ = false;
};

}  // namespace tg
