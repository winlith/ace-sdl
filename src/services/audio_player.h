// Makes the audio clock audible: SilentAudio stays the only timing authority
// and reports what starts and stops; the player decodes, assigns voices and drives an ISoundOutput.
#pragma once

#include <array>
#include <functional>
#include <map>
#include <optional>
#include <string>

#include "services/audio.h"
#include "services/audio_levels.h"
#include "services/sound_output.h"

namespace tg {

class IniFile;

class AudioPlayer : public IAudio, private WaveEvents {
 public:
  AudioPlayer(ISoundOutput& out, IniFile* ini, uint32_t init_now);

  void play_wave(uint16_t res, const WaveInfo& info, const PlayParams& p, uint32_t now,
                 Span<const uint8_t> data = {}) override;
  bool needs_data(uint16_t res) const override;
  void stop_wave(uint16_t res, uint32_t now, uint32_t fade_ms = 0) override;
  void play_midi(uint16_t res, uint32_t length_ms, const MidiParams& p, uint32_t now,
                 Span<const uint8_t> data = {}) override;
  void stop_midi(uint16_t res) override;
  void pause(bool on, uint32_t now) override;
  void pause_midi(bool on, uint32_t now) override;
  void clear_notifications() override { clock_.clear_notifications(); }
  void release(uint16_t res) override;
  void volume_step(uint8_t which, bool up) override;
  void mute(int8_t n) override;
  void poll(uint32_t now, std::vector<Completion>& out) override;

  const SilentAudio& clock() const { return clock_; }
  // Optional sink for one warning per wave resource that fails to decode or load.
  void set_warn(std::function<void(const std::string&)> w) { warn_ = std::move(w); }

 private:
  static constexpr int kVoices = 100;
  struct Voice {
    bool used = false;
    uint16_t res = 0;
    uint32_t fade_out = 0;
    bool fading = false;  // a stop (with or without fade) was already sent
  };

  void wave_started(uint16_t res, int16_t loops, uint32_t now) override;
  void wave_cut(uint16_t res, uint32_t fade_ms) override;
  void wave_done(uint16_t res) override;

  int voice_of(uint16_t res) const;
  void decode(uint16_t res, Span<const uint8_t> data);
  int volume_for(uint16_t res, const PlayParams& p);
  void stop_song_if_ended(uint16_t before);
  void sync_song_pause();
  void apply_masters() { out_.set_master(levels_.wave_master(), levels_.music_master()); }

  ISoundOutput& out_;
  SilentAudio clock_;
  AudioLevels levels_;
  std::array<Voice, kVoices> voices_;
  std::map<uint16_t, int> handles_;  // res -> handle (< 0: undecodable, not tried again)
  std::map<uint16_t, std::vector<uint8_t>> songs_;
  std::map<uint16_t, int> last_volume_;  // 0..16 per sound
  std::map<uint16_t, PlayParams> armed_;
  const PlayParams* cur_params_ = nullptr;  // the play_wave in progress
  Span<const uint8_t> cur_data_;
  bool out_waves_paused_ = false;  // what the output was last told
  bool out_song_paused_ = false;   // likewise for the song
  std::function<void(const std::string&)> warn_;
};

}  // namespace tg
