// The sound device as the engine sees it. The core drives it from the audio
// clock and never reads anything back, so timing is the same with or without a device.
#pragma once

#include <cstdint>
#include <vector>

#include "services/adpcm.h"

namespace tg {

class ISoundOutput {
 public:
  virtual ~ISoundOutput() = default;
  // Decodes `wave` into the device's own buffer (the source's resource is only read during the
  // call). A handle, < 0 on failure.
  virtual int load_wave(const WaveSource& wave) = 0;
  virtual void free_wave(int handle) = 0;
  // `loops` as SDL2_mixer: -1 forever, n = n extra passes. `volume` 0..128, unscaled by the masters.
  virtual void play_wave(int voice, int handle, int loops, int volume, uint32_t fade_in_ms) = 0;
  virtual void stop_wave(int voice, uint32_t fade_ms) = 0;
  virtual void set_wave_volume(int voice, int volume) = 0;
  // `loops` uses the play_wave convention (-1 forever, n = n extra passes); an implementation
  // over Mix_PlayMusic, where 1 is one pass and -1 forever, must convert.
  virtual void play_song(const std::vector<uint8_t>& smf, int loops) = 0;
  virtual void stop_song() = 0;
  // Pauses the waves (`waves`) or the song. Contract: AUDIOPAUSE pauses the wave device, but an
  // accepted play_wave runs it again (the original's waveOutReset), so the player sends
  // pause(true, false) before such a play and the new sound and every playing wave are audible.
  // A play_song issued while AUDIOPAUSE holds the song is followed at once by pause(false, true),
  // because starting music may clear the paused state. pause_midi does not hold a new song in the
  // clock, so none is re-asserted for it.
  virtual void pause(bool waves, bool on) = 0;
  virtual void set_master(int wave_vol, int music_vol) = 0;  // 0..128
};

}  // namespace tg
