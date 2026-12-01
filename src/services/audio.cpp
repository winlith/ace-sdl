#include "services/audio.h"

#include <algorithm>

namespace tg {

namespace {

uint16_t rd16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }
uint32_t rd32(const uint8_t* p) { return uint32_t(rd16(p)) | uint32_t(rd16(p + 2)) << 16; }

}  // namespace

Result<WaveInfo> parse_wave_header(const uint8_t* p, size_t n) {
  if (!p || n < kWaveHeaderSize) return Result<WaveInfo>::fail("wave header shorter than 28 bytes");
  WaveInfo w;
  w.data_size = rd32(p);
  w.background = p[5] != 0;
  w.compressed = p[6] != 0;
  w.priority = rd16(p + 8);
  w.avg_bytes = rd32(p + 12 + 8);
  w.bits = rd16(p + 12 + 14);
  return Result<WaveInfo>::ok(w);
}

uint32_t wave_duration_ms(const WaveInfo& w) {
  const uint32_t div = w.avg_bytes / 10;
  if (div == 0) return 0;  // the original divides by zero
  const unsigned shift = w.compressed ? (w.bits == 16 ? 2 : 1) : 0;
  return (w.data_size * 100u << shift) / div;
}

uint32_t midi_delay_ms(uint32_t ev) {
  if ((ev & 0xF0000000u) == 0) return 0;  // a short message
  const uint32_t d = ev & 0x7FFFFFFFu;
  if (d == 0) return 0;
  const uint32_t lo = d & 0xFFFF;
  return (d >> 16) ? lo : std::max<uint32_t>(lo, 3);
}

uint32_t midi_length_ms(const uint8_t* res, size_t n) {
  if (!res || n < 6) return 0;
  const size_t count = std::min<size_t>(rd32(res) / 4, (n - 6) / 4);
  uint32_t total = 0;
  for (size_t i = 0; i < count; i++) total += midi_delay_ms(rd32(res + 6 + 4 * i));
  return total;
}

PlayParams parse_play_params(const uint8_t* b) {
  PlayParams p;
  p.loops = int16_t(rd16(b));
  p.use_volume = b[2];
  p.notify = b[3];
  p.queue = b[4];
  p.volume = b[5];
  p.fade_in = rd32(b + 6);
  p.fade_out = rd32(b + 10);
  p.delay_min = rd32(b + 14);
  p.delay_max = rd32(b + 18);
  p.target = rd16(b + 22);
  return p;
}

// ---- SilentAudio ----------------------------------------------------------------------

uint16_t SilentAudio::rand15() {
  seed_ = seed_ * 0x343FDu + 0x269EC3u;
  return uint16_t((seed_ >> 16) & 0x7FFF);
}

SilentAudio::Wave* SilentAudio::find(uint16_t res) {
  for (Wave& w : waves_)
    if (w.res == res) return &w;
  return nullptr;
}

const SilentAudio::Wave* SilentAudio::find(uint16_t res) const {
  for (const Wave& w : waves_)
    if (w.res == res) return &w;
  return nullptr;
}

bool SilentAudio::wave_playing(uint16_t res) const {
  const Wave* w = find(res);
  return w && w->playing;
}

std::optional<uint32_t> SilentAudio::final_end(uint16_t res) const {
  const Wave* w = find(res);
  if (!w || !w->playing || w->counter < 0) return std::nullopt;
  return w->pass_end + uint32_t(w->counter) * w->duration;
}

bool SilentAudio::wave_armed(uint16_t res) const {
  const Wave* w = find(res);
  return w && w->armed;
}

std::optional<uint32_t> SilentAudio::wave_start_at(uint16_t res) const {
  const Wave* w = find(res);
  if (!w || !w->armed) return std::nullopt;
  return w->start_at;
}

// "Device idle" in the original is "no buffers queued"; here: nothing playing.
bool SilentAudio::any_playing() const {
  for (const Wave& w : waves_)
    if (w.playing) return true;
  return false;
}

void SilentAudio::stop_foreground() {
  for (Wave& w : waves_) {
    if (w.playing && !w.background) {
      w.armed = false;
      w.playing = false;  // straight off: the end handler is not called, so no message
      if (listener_) listener_->wave_cut(w.res, 0);
    }
  }
  max_priority_ = 0;
}

void SilentAudio::start(Wave& w, uint32_t now) {
  if (!w.background || w.priority != 0) max_priority_ = w.priority;
  w.counter = w.loops;
  w.playing = true;
  w.pass_start = now;
  w.pass_end = now + w.duration;
  if (listener_) listener_->wave_started(w.res, w.counter, now);
}

void SilentAudio::schedule(Wave& w, uint32_t at) {
  uint8_t s = w.delay_min;
  if (w.delay_range) s = uint8_t((rand15() & 0xFF) % w.delay_range + w.delay_min);
  w.start_at = at + uint32_t(s) * 1000;
}

void SilentAudio::finish(Wave& w, uint32_t at) {
  w.playing = false;
  if (listener_) listener_->wave_done(w.res);
  if (w.armed) {
    schedule(w, at);
    return;
  }
  if (w.notify) {
    w.ready = true;
    w.notify = false;
  }
}

void SilentAudio::advance(Wave& w, uint32_t now) {
  while (w.playing && now >= w.pass_end) {
    if (w.counter == 0) {
      finish(w, w.pass_end);
      return;
    }
    if (w.duration == 0) return;  // an endless loop of nothing: never ends
    if (w.counter > 0) w.counter--;
    w.pass_start = w.pass_end;
    w.pass_end += w.duration;
  }
}

void SilentAudio::play_wave(uint16_t res, const WaveInfo& info, const PlayParams& p, uint32_t now,
                            Span<const uint8_t>) {
  if (res == 0) return;
  Wave* found = find(res);
  if (!found) {
    waves_.push_back(Wave{});
    found = &waves_.back();
    found->res = res;
  }
  Wave& w = *found;
  w.duration = wave_duration_ms(info);
  w.priority = int16_t(info.priority);
  w.background = info.background;

  // Otherwise the sound is dropped and the call still succeeds.
  if (!((w.background && w.priority == 0) || !any_playing() || max_priority_ <= w.priority)) return;
  w.ready = false;
  w.loops = w.counter = p.loops;
  w.armed = false;
  if (p.delay_min != 0 || p.delay_max != 0) {  // a delayed start
    w.armed = true;
    if (w.playing && listener_) listener_->wave_cut(w.res, 0);  // re-armed over a running pass
    w.playing = false;
    const uint8_t lo = uint8_t(p.delay_min / 1000), hi = uint8_t(p.delay_max / 1000);
    w.delay_range = lo < hi ? uint8_t(hi - lo + 1) : uint8_t(0);
    w.delay_min = lo;
    schedule(w, now);
    return;
  }
  release_held(now);  // waveOutReset after the foreground cut: the device runs again
  if (!w.background) stop_foreground();
  start(w, now);
  w.notify = p.notify != 0;
  w.target = w.notify ? p.target : 0;
  w.end = now + w.duration;
}

void SilentAudio::stop_wave(uint16_t res, uint32_t now, uint32_t fade_ms) {
  for (Wave& w : waves_) {
    if (res != 0 && w.res != res) continue;
    w.ready = false;
    w.notify = false;
    w.armed = false;
    if (!w.playing) continue;
    if (fade_ms == 0 || res == 0) {  // AUDIOSTOPWAVE(0): all stop at once
      w.playing = false;
      if (listener_) listener_->wave_cut(w.res, 0);
    } else {
      if (listener_) listener_->wave_cut(w.res, fade_ms);
      w.counter = 0;
      w.pass_end = std::min(w.pass_end, now + fade_ms);
    }
  }
}

void SilentAudio::clear_notifications() {
  for (Wave& w : waves_) w.ready = w.notify = false;
}

void SilentAudio::release(uint16_t res) {
  if (listener_) {
    const Wave* w = find(res);
    if (w && w->playing) listener_->wave_cut(res, 0);
  }
  waves_.erase(
      std::remove_if(waves_.begin(), waves_.end(), [res](const Wave& w) { return w.res == res; }),
      waves_.end());
  if (midi_ && midi_->res == res) midi_.reset();
}

void SilentAudio::play_midi(uint16_t res, uint32_t length_ms, const MidiParams& p, uint32_t now,
                            Span<const uint8_t>) {
  if (res == 0) return;
  midi_.reset();  // the current song stops: its message is dropped
  Midi m;
  m.res = res;
  m.length = length_ms;
  m.counter = p.loops;
  m.notify = p.notify;
  m.target = p.notify ? p.target : 0;
  m.pass_end = now + length_ms;
  m.running = !paused_;  // only AUDIOPAUSE's flag holds a new song
  m.paused_at = now;
  midi_ = m;
}

void SilentAudio::stop_midi(uint16_t res) {
  if (midi_ && (res == 0 || midi_->res == res)) midi_.reset();
}

// Pausing kills the timer; resuming plays on at once. The rest of the delay that
// was running is lost in the original; here the whole pause is added instead.
void SilentAudio::set_midi_running(bool run, uint32_t now) {
  if (!midi_ || midi_->running == run) return;
  if (run)
    midi_->pass_end += now - midi_->paused_at;
  else
    midi_->paused_at = now;
  midi_->running = run;
}

// The waves stop where they are; the time since is added to their end when the device runs again.
void SilentAudio::release_held(uint32_t now) {
  if (!held_) return;
  held_ = false;
  for (Wave& w : waves_) {
    if (!w.playing) continue;
    const uint32_t from = std::max(paused_at_, w.pass_start);
    if (now > from) w.pass_end += now - from;
  }
}

// AUDIOPAUSE = waveOutPause plus the library's pause flag; a second call with the flag
// set does nothing. An accepted play's waveOutReset runs the device again while
// the flag stays (see play_wave), so AUDIOPAUSE(0) then only matters for the song.
void SilentAudio::pause(bool on, uint32_t now) {
  if (on == paused_) return;
  paused_ = on;
  if (on) {
    held_ = true;
    paused_at_ = now;
  } else {
    release_held(now);
  }
  set_midi_running(!on, now);
}

void SilentAudio::pause_midi(bool on, uint32_t now) {
  if (on == midi_paused_) return;
  midi_paused_ = on;
  set_midi_running(!on, now);
}

void SilentAudio::advance_midi(uint32_t now, std::vector<Completion>& out) {
  while (midi_ && midi_->running && now >= midi_->pass_end) {
    if (midi_->counter == 0) {  // the last pass
      if (midi_->notify) out.push_back({midi_->res, midi_->target});
      midi_.reset();
      return;
    }
    if (midi_->length == 0) return;
    if (midi_->counter > 0) midi_->counter--;
    midi_->pass_end += midi_->length;
  }
}

// AUDIOSERVICE: the mixer first (data ends), then the per-sound loop.
void SilentAudio::poll(uint32_t now, std::vector<Completion>& out) {
  if (!held_)
    for (Wave& w : waves_) advance(w, now);
  max_priority_ = 0;
  // The time compares below assume no 32-bit ms wraparound (49.7 days of uptime).
  for (Wave& w : waves_) {
    if (now < w.end && max_priority_ < w.priority) max_priority_ = w.priority;
    if (w.ready && w.end < now) {
      out.push_back({w.res, w.target});
      w.ready = false;
    }
    if (w.armed && !w.playing && w.start_at <= now) start(w, now);
  }
  advance_midi(now, out);
}

}  // namespace tg
