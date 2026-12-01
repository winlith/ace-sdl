#include "services/audio_player.h"

#include <algorithm>

#include "services/midi_smf.h"

namespace tg {

AudioPlayer::AudioPlayer(ISoundOutput& out, IniFile* ini, uint32_t init_now)
    : out_(out), clock_(init_now), levels_(ini) {
  clock_.set_listener(this);
  apply_masters();
}

void AudioPlayer::volume_step(uint8_t which, bool up) {
  levels_.step(which, up);
  apply_masters();
}

void AudioPlayer::mute(int8_t n) {
  levels_.mute(n);
  apply_masters();
}

int AudioPlayer::voice_of(uint16_t res) const {
  for (int i = 0; i < kVoices; i++)
    if (voices_[i].used && voices_[i].res == res) return i;
  return -1;
}

bool AudioPlayer::needs_data(uint16_t res) const { return handles_.find(res) == handles_.end(); }

void AudioPlayer::decode(uint16_t res, Span<const uint8_t> data) {
  if (!needs_data(res) || data.empty()) return;
  int handle = -1;
  Result<WaveSource> wave = parse_wave(data.data(), data.size());
  if (wave) {
    handle = out_.load_wave(wave.value());
    if (handle < 0 && warn_) warn_("wave " + std::to_string(res) + ": the sound device could not load it");
  } else if (warn_) {
    warn_("wave " + std::to_string(res) + ": " + wave.error().message);
  }
  handles_[res] = handle;
}

// The per-sound volume 0..16 (use_volume, else the sound's last, default 16) as 0..128. The
// masters are the output's business.
int AudioPlayer::volume_for(uint16_t res, const PlayParams& p) {
  int v = last_volume_.count(res) ? last_volume_[res] : 16;
  if (p.use_volume) v = std::min<int>(p.volume, 16);
  last_volume_[res] = v;
  return v * 8;
}

void AudioPlayer::play_wave(uint16_t res, const WaveInfo& info, const PlayParams& p, uint32_t now,
                            Span<const uint8_t> data) {
  cur_params_ = &p;
  cur_data_ = data;
  clock_.play_wave(res, info, p, now, data);
  cur_params_ = nullptr;
  cur_data_ = {};
  if (clock_.wave_armed(res)) {  // starts later, in poll
    armed_[res] = p;
    decode(res, data);
  }
}

// An immediate start has the play's parameters; a random-delay start (in poll) the armed ones.
void AudioPlayer::wave_started(uint16_t res, int16_t loops, uint32_t) {
  PlayParams p;
  if (cur_params_)
    p = *cur_params_;
  else if (armed_.count(res))
    p = armed_[res];
  if (cur_params_) decode(res, cur_data_);

  int v = voice_of(res);
  if (v >= 0) {  // the same sound again while its voice is still busy (fading)
    out_.stop_wave(v, 0);
    voices_[v].used = false;
  } else {
    for (int i = 0; i < kVoices; i++)
      if (!voices_[i].used) {
        v = i;
        break;
      }
  }
  if (out_waves_paused_ && !clock_.waves_held()) {  // the play's waveOutReset ran the device again
    out_waves_paused_ = false;
    out_.pause(true, false);
  }
  if (v < 0) return;  // all 100 voices busy
  voices_[v] = Voice{true, res, p.fade_out, false};
  auto h = handles_.find(res);
  if (h == handles_.end() || h->second < 0) return;  // undecodable: silent, the clock still times it
  out_.play_wave(v, h->second, loops < 0 ? -1 : loops, volume_for(res, p), p.fade_in);
  // Only a random-delay start in poll can get here while held (a play releases first). The
  // original queues it on the paused device; Mix_PlayChannel would clear the channel's pause.
  if (clock_.waves_held()) out_.pause(true, true);
}

void AudioPlayer::wave_cut(uint16_t res, uint32_t fade_ms) {
  const int v = voice_of(res);
  if (v < 0) return;
  auto h = handles_.find(res);
  if (h != handles_.end() && h->second >= 0) out_.stop_wave(v, fade_ms);
  voices_[v].fading = true;
  if (fade_ms == 0) voices_[v].used = false;  // else it is freed when the clock ends it
}

void AudioPlayer::wave_done(uint16_t res) {
  const int v = voice_of(res);
  if (v >= 0) voices_[v].used = false;
}

void AudioPlayer::stop_wave(uint16_t res, uint32_t now, uint32_t fade_ms) {
  clock_.stop_wave(res, now, fade_ms);
}

void AudioPlayer::play_midi(uint16_t res, uint32_t length_ms, const MidiParams& p, uint32_t now,
                            Span<const uint8_t> data) {
  const uint16_t before = clock_.current_midi();
  clock_.play_midi(res, length_ms, p, now, data);
  if (res == 0) return;
  if (before != 0) {
    out_.stop_song();
    out_song_paused_ = false;
  }
  auto it = songs_.find(res);
  if (it == songs_.end()) {
    std::vector<uint8_t> smf;
    if (!data.empty()) {
      Result<std::vector<uint8_t>> r = midi_to_smf(data.data(), data.size());
      if (r) smf = std::move(r.value());
    }
    if (smf.empty()) return;  // nothing to play; not cached, a later play may bring the data
    it = songs_.emplace(res, std::move(smf)).first;
  }
  out_.play_song(it->second, p.loops);
  out_song_paused_ = false;  // a new song starts running in the output
  sync_song_pause();  // AUDIOPAUSE holds a new song in the clock, pause_midi does not
}

// The output song is paused exactly while the clock holds the current song.
void AudioPlayer::sync_song_pause() {
  if (clock_.current_midi() == 0) return;
  const bool want = !clock_.midi_running();
  if (want == out_song_paused_) return;
  out_song_paused_ = want;
  out_.pause(false, want);
}

void AudioPlayer::stop_song_if_ended(uint16_t before) {
  if (before != 0 && clock_.current_midi() == 0) {
    out_.stop_song();
    out_song_paused_ = false;
  }
}

void AudioPlayer::stop_midi(uint16_t res) {
  const uint16_t before = clock_.current_midi();
  clock_.stop_midi(res);
  stop_song_if_ended(before);
}

void AudioPlayer::pause(bool on, uint32_t now) {
  if (on == clock_.lib_paused()) return;  // the lib flag makes it a no-op
  clock_.pause(on, now);
  out_waves_paused_ = on;
  out_.pause(true, on);
  sync_song_pause();
}

void AudioPlayer::pause_midi(bool on, uint32_t now) {
  clock_.pause_midi(on, now);
  sync_song_pause();
}

void AudioPlayer::release(uint16_t res) {
  const uint16_t before = clock_.current_midi();
  clock_.release(res);  // cuts a playing wave through the listener
  const int v = voice_of(res);
  if (v >= 0) voices_[v].used = false;
  armed_.erase(res);
  last_volume_.erase(res);
  auto h = handles_.find(res);
  if (h != handles_.end()) {
    if (h->second >= 0) out_.free_wave(h->second);
    handles_.erase(h);
  }
  songs_.erase(res);
  stop_song_if_ended(before);
}

void AudioPlayer::poll(uint32_t now, std::vector<Completion>& out) {
  clock_.poll(now, out);
  if (clock_.waves_held()) return;
  for (int i = 0; i < kVoices; i++) {
    Voice& v = voices_[i];
    if (!v.used || v.fading || v.fade_out == 0) continue;
    const std::optional<uint32_t> end = clock_.final_end(v.res);
    if (!end || now + v.fade_out < *end) continue;
    v.fading = true;
    auto h = handles_.find(v.res);
    if (h != handles_.end() && h->second >= 0) out_.stop_wave(i, v.fade_out);
  }
}

}  // namespace tg
