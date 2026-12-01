// Audio resources and the audio seam. IAudio is what the runtime drives; the stage 2 SilentAudio
// plays nothing and only keeps the original audio library's timing: when sounds end, which ones a
// new sound stops or is dropped for, and the completion messages (0x52C) they send.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "core/result.h"
#include "core/span.h"

namespace tg {

// The 28-byte header of a type-9 resource.
struct WaveInfo {
  uint32_t data_size = 0;
  bool background = false, compressed = false;
  uint16_t priority = 0;
  uint32_t avg_bytes = 0;  // PCMWAVEFORMAT nAvgBytesPerSec
  uint16_t bits = 0;
};
constexpr size_t kWaveHeaderSize = 28;
Result<WaveInfo> parse_wave_header(const uint8_t* p, size_t n);
// AUDIOGETWAVESOUNDTIME: (size*100 << shift) / (avgBytes/10) in 32 bits, shift 2
// for compressed 16-bit data, 1 for compressed 8-bit, else 0. 0 when avgBytes < 10.
uint32_t wave_duration_ms(const WaveInfo& w);

// One pass of a type-4 resource as the player times it: an event
// with any of bits 28..31 set is a delay of (ev & 0x7FFFFFFF) ms; timeSetEvent gets its low word,
// raised to 3 when the delay fits in 16 bits. A delay of 0 schedules nothing.
uint32_t midi_length_ms(const uint8_t* res, size_t n);
// The player's wait for one event: 0 for a short message or a delay of 0, else the low word of the
// delay, raised to 3 when the delay fits in 16 bits. midi_length_ms is the sum over a song.
uint32_t midi_delay_ms(uint32_t ev);

// AUDIOPLAYWAVE's 24-byte parameter block.
struct PlayParams {
  int16_t loops = 0;  // extra passes, < 0 = forever
  uint8_t use_volume = 0, notify = 0, queue = 0, volume = 0;
  uint32_t fade_in = 0, fade_out = 0;
  uint32_t delay_min = 0, delay_max = 0;  // random start delay, ms (used in whole seconds)
  uint16_t target = 0;                    // lParam of the completion message
};
constexpr size_t kPlayParamsSize = 24;
PlayParams parse_play_params(const uint8_t* block);  // reads kPlayParamsSize bytes

// AUDIOPLAYMIDI's block {i16 loops; u8 notify; u8 pad; u16 target}.
struct MidiParams {
  int16_t loops = 0;
  bool notify = false;
  uint16_t target = 0;
};

// One 0x52C message: wParam names the resource (here its index), lParam is the notify target.
struct Completion {
  uint16_t res;
  uint16_t target;
};

// What SilentAudio reports about its waves, for a player that makes them audible.
struct WaveEvents {
  virtual ~WaveEvents() = default;
  // A sound began (immediately or when its random start came), not a loop restart. `loops` is the
  // remaining pass counter, < 0 = forever.
  virtual void wave_started(uint16_t res, int16_t loops, uint32_t now) = 0;
  // A playing sound stopped before its natural end; `fade_ms` > 0 keeps it going silently that long.
  virtual void wave_cut(uint16_t res, uint32_t fade_ms) = 0;
  // The sound's last pass ended.
  virtual void wave_done(uint16_t res) = 0;
};

class IAudio {
 public:
  virtual ~IAudio() = default;
  // `data` is the whole resource when needs_data(res) was true, else empty.
  virtual void play_wave(uint16_t res, const WaveInfo& info, const PlayParams& p, uint32_t now,
                         Span<const uint8_t> data = {}) = 0;
  virtual bool needs_data(uint16_t /*res*/) const { return false; }
  virtual void volume_step(uint8_t /*which*/, bool /*up*/) {}
  virtual void mute(int8_t /*n*/) {}
  // res 0 = every wave. A fade keeps the sound going (silently) for that long; no completion.
  virtual void stop_wave(uint16_t res, uint32_t now, uint32_t fade_ms = 0) = 0;
  // `length_ms` is one pass. Starting a song stops the current one without its completion.
  virtual void play_midi(uint16_t res, uint32_t length_ms, const MidiParams& p, uint32_t now,
                         Span<const uint8_t> data = {}) = 0;
  virtual void stop_midi(uint16_t res) = 0;  // 0 = the current song
  virtual void pause(bool on, uint32_t now) = 0;       // AUDIOPAUSE: waves and the song
  virtual void pause_midi(bool on, uint32_t now) = 0;  // AUDIOPAUSEMIDI
  virtual void clear_notifications() = 0;              // AUDIOCLEARNOTIFICATIONS (waves)
  // The resource was unloaded (AUDIODESTROYWAVE / AUDIODESTROYMIDI): forget it, no completion.
  virtual void release(uint16_t res) = 0;
  // AUDIOSERVICE (and the MIDI timer): appends the completions due at `now`.
  virtual void poll(uint32_t now, std::vector<Completion>& out) = 0;
};

// The original audio library's bookkeeping without the sound (play, stop, mixer, AUDIOSERVICE and
// the MIDI timer). Volume, fades in and the device format are not modelled.
class SilentAudio : public IAudio {
 public:
  // AUDIOINITLIBRARY seeds the C rand() LCG with timeGetTime (low word, high 0).
  explicit SilentAudio(uint32_t init_now = 0) : seed_(uint16_t(init_now)) {}

  void play_wave(uint16_t res, const WaveInfo& info, const PlayParams& p, uint32_t now,
                 Span<const uint8_t> data = {}) override;
  void stop_wave(uint16_t res, uint32_t now, uint32_t fade_ms = 0) override;
  void play_midi(uint16_t res, uint32_t length_ms, const MidiParams& p, uint32_t now,
                 Span<const uint8_t> data = {}) override;
  void stop_midi(uint16_t res) override;
  void pause(bool on, uint32_t now) override;
  void pause_midi(bool on, uint32_t now) override;
  void clear_notifications() override;
  void release(uint16_t res) override;
  void poll(uint32_t now, std::vector<Completion>& out) override;

  void set_listener(WaveEvents* l) { listener_ = l; }

  // Observers for tests and traces.
  // End of the last pass of a playing sound (pause shifts included); nullopt when it is not
  // playing or loops forever.
  std::optional<uint32_t> final_end(uint16_t res) const;
  bool wave_playing(uint16_t res) const;
  bool waves_held() const { return held_; }  // the wave device is paused (AUDIOPAUSE, no play since)
  bool lib_paused() const { return paused_; }
  bool wave_armed(uint16_t res) const;  // waiting for its random start
  std::optional<uint32_t> wave_start_at(uint16_t res) const;
  bool midi_running() const { return midi_ && midi_->running; }
  uint16_t current_midi() const { return midi_ ? midi_->res : uint16_t(0); }
  int16_t max_priority() const { return max_priority_; }

  // x = x*0x343FD + 0x269EC3, returns (x >> 16) & 0x7FFF.
  uint16_t rand15();

 private:
  struct Wave {
    uint16_t res = 0;
    uint32_t duration = 0;
    int16_t priority = 0;  // +0x72, compared signed
    bool background = false;
    int16_t loops = 0, counter = 0;  // +0x70, +0x6e
    bool playing = false;            // +0x77
    bool armed = false;              // +0x7c
    bool notify = false;             // +0x75
    bool ready = false;              // +0x76: finished, message pending
    uint16_t target = 0;             // +0x6c
    uint32_t end = 0;                // +0x3c: start + one pass
    uint32_t pass_start = 0, pass_end = 0;
    uint32_t start_at = 0;  // +0x38
    uint8_t delay_min = 0, delay_range = 0;  // +0x83, +0x84 (seconds)
  };
  struct Midi {
    uint16_t res = 0;
    uint32_t length = 0;
    int16_t counter = 0;
    bool notify = false;
    uint16_t target = 0;
    bool running = false;
    uint32_t pass_end = 0, paused_at = 0;
  };

  Wave* find(uint16_t res);
  const Wave* find(uint16_t res) const;
  bool any_playing() const;
  void stop_foreground();
  void start(Wave& w, uint32_t now);            // and the pass
  void finish(Wave& w, uint32_t at);
  void schedule(Wave& w, uint32_t at);
  void advance(Wave& w, uint32_t now);          // the mixer reaching data ends
  void advance_midi(uint32_t now, std::vector<Completion>& out);
  void release_held(uint32_t now);
  void set_midi_running(bool run, uint32_t now);

  std::vector<Wave> waves_;
  int16_t max_priority_ = 0;  // +0x40
  bool paused_ = false;       // +4
  bool held_ = false;         // the wave device is paused: AUDIOPAUSE until a play resets it
  bool midi_paused_ = false;
  uint32_t paused_at_ = 0;
  std::optional<Midi> midi_;
  uint32_t seed_;
  WaveEvents* listener_ = nullptr;
};

}  // namespace tg
