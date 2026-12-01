#include "platform/sdl2/sdl2_sound.h"

#include <SDL.h>
#include <SDL_mixer.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <system_error>
#include <utility>

namespace tg {
namespace {

constexpr int kRate = 22050;
constexpr int kBuffer = 1024;
constexpr int kChannels = 100;

class Sdl2Sound : public ISoundOutput {
 public:
  ~Sdl2Sound() override {
    Mix_HaltChannel(-1);
    drop_song();
    for (size_t i = 0; i < chunks_.size(); i++)
      if (chunks_[i]) release(i);
    if (opened_) Mix_CloseAudio();
    Mix_Quit();
    if (audio_inited_) SDL_QuitSubSystem(SDL_INIT_AUDIO);
  }

  Status init(const std::string& soundfont, SoundWarn warn_fn) {
    warn_ = std::move(warn_fn);
    auto warn = [&](const std::string& m) { warn_to(m); };
    if (SDL_InitSubSystem(SDL_INIT_AUDIO) != 0)
      return Status::fail(std::string("SDL_InitSubSystem(AUDIO): ") + SDL_GetError());
    audio_inited_ = true;
    if (Mix_OpenAudio(kRate, AUDIO_S16SYS, 2, kBuffer) != 0)
      return Status::fail(std::string("Mix_OpenAudio: ") + Mix_GetError());
    opened_ = true;
    Mix_AllocateChannels(kChannels);
    base_.fill(0);

    // SDL2_mixer 2.8 loads its MIDI backends on demand: Mix_GetMusicDecoder does not list
    // FLUIDSYNTH before the first song even when it works, so Mix_Init's result is the check.
    const bool midi = (Mix_Init(MIX_INIT_MID) & MIX_INIT_MID) != 0;
    std::error_code ec;
    if (soundfont.empty()) {
      warn("no soundfont: music is silent");
    } else if (!std::filesystem::is_regular_file(soundfont, ec)) {
      warn("cannot read the soundfont " + soundfont + ": music is silent");
    } else if (!midi) {
      warn("SDL2_mixer has no MIDI (FluidSynth) support: music is silent");
    } else if (Mix_SetSoundFonts(soundfont.c_str()) == 0) {
      warn(std::string("cannot use the soundfont ") + soundfont + ": " + Mix_GetError());
    } else {
      songs_ok_ = true;
    }
    return Status::success();
  }

  int load_wave(const WaveSource& wave) override {
    if (wave.samples == 0 || wave.channels < 1 || wave.channels > 2 || wave.rate <= 0) return -1;
    int dev_rate = 0, dev_channels = 0;
    Uint16 dev_format = 0;
    if (Mix_QuerySpec(&dev_rate, &dev_format, &dev_channels) == 0) return -1;
    size_t len = 0;
    void* buf = convert_to_device(wave, dev_rate, dev_format, dev_channels, len);
    if (!buf) return -1;
    // The chunk does not own `buf` (Mix_QuickLoad_RAW): chunk_bufs_ keeps it, freed with the chunk.
    Mix_Chunk* c = Mix_QuickLoad_RAW(static_cast<Uint8*>(buf), Uint32(len));
    if (!c) {
      SDL_free(buf);
      return -1;
    }
    for (size_t i = 0; i < chunks_.size(); i++)
      if (!chunks_[i]) {
        chunks_[i] = c;
        chunk_bufs_[i] = buf;
        return int(i);
      }
    chunks_.push_back(c);
    chunk_bufs_.push_back(buf);
    return int(chunks_.size() - 1);
  }

  void free_wave(int h) override {
    Mix_Chunk* c = chunk(h);
    if (!c) return;
    for (int v = 0; v < kChannels; v++)
      if (Mix_GetChunk(v) == c) Mix_HaltChannel(v);  // also drops the channel's chunk pointer
    release(size_t(h));
  }

  void play_wave(int voice, int handle, int loops, int volume, uint32_t fade_in_ms) override {
    Mix_Chunk* c = chunk(handle);
    if (!c || voice < 0 || voice >= kChannels) return;
    base_[size_t(voice)] = std::clamp(volume, 0, 128);
    // Before the play: Mix_FadeInChannel takes the channel's current volume as the fade's target.
    // SDL also restores that value when the fade ends, so a volume change made during a fade-in
    // is overwritten at its end (the player changes levels rarely, and fades last ~100 ms).
    apply_volume(voice);
    if (fade_in_ms)
      Mix_FadeInChannel(voice, c, loops, int(fade_in_ms));
    else
      Mix_PlayChannel(voice, c, loops);
  }

  void stop_wave(int voice, uint32_t fade_ms) override {
    if (voice < 0 || voice >= kChannels) return;
    if (fade_ms)
      Mix_FadeOutChannel(voice, int(fade_ms));
    else
      Mix_HaltChannel(voice);
  }

  void set_wave_volume(int voice, int volume) override {
    if (voice < 0 || voice >= kChannels) return;
    base_[size_t(voice)] = std::clamp(volume, 0, 128);
    apply_volume(voice);
  }

  void play_song(const std::vector<uint8_t>& smf, int loops) override {
    if (!songs_ok_) return;
    Mix_HaltMusic();
    drop_song();
    song_ = smf;  // kept alive until the song is stopped
    SDL_RWops* rw = SDL_RWFromConstMem(song_.data(), int(song_.size()));
    if (!rw) return;
    music_ = Mix_LoadMUS_RW(rw, 1);  // freesrc: the decoder reads from the RWops until freed
    if (!music_) {
      song_failed(Mix_GetError());
      return;
    }
    Mix_VolumeMusic(music_vol_);
    // Mix_PlayMusic counts plays (-1 forever); ours counts extra passes.
    if (Mix_PlayMusic(music_, loops < 0 ? -1 : loops + 1) != 0) {
      song_failed(Mix_GetError());
      drop_song();
    }
  }

  void stop_song() override {
    Mix_HaltMusic();
    drop_song();
  }

  void pause(bool waves, bool on) override {
    if (waves) {
      if (on)
        Mix_Pause(-1);
      else
        Mix_Resume(-1);
    } else {
      if (on)
        Mix_PauseMusic();
      else
        Mix_ResumeMusic();
    }
  }

  void set_master(int wave_vol, int music_vol) override {
    wave_master_ = std::clamp(wave_vol, 0, 128);
    music_vol_ = std::clamp(music_vol, 0, 128);
    for (int v = 0; v < kChannels; v++) apply_volume(v);
    Mix_VolumeMusic(music_vol_);
  }

 private:
  void release(size_t i) {
    Mix_FreeChunk(chunks_[i]);  // a QuickLoad chunk: frees the struct only
    SDL_free(chunk_bufs_[i]);
    chunks_[i] = nullptr;
    chunk_bufs_[i] = nullptr;
  }

  // The samples in the device format, in one SDL_malloc'ed buffer (the caller frees it). The same
  // result as Mix_LoadWAV_RW of a WAV of the decoded wave, without that WAV copy and its conversion
  // buffer. In the device's rate and sample format (every wave of the game: 22050 Hz s16), the wave
  // is decoded straight into that buffer, so it is not held twice (the credits' 88 s stereo song is
  // 7.75 MB).
  static void* convert_to_device(const WaveSource& wave, int dev_rate, Uint16 dev_format,
                                 int dev_channels, size_t& out_len) {
    // Whole frames only, as SDL's WAV loader cut them: a trailing partial frame is dropped.
    const size_t src_samples = (wave.samples / size_t(wave.channels)) * size_t(wave.channels);
    if (src_samples == 0) {
      // No whole frame: an empty chunk, as Mix_LoadWAV_RW makes of such a WAV (a valid buffer).
      out_len = 0;
      return SDL_calloc(1, 1);
    }
    const size_t src_bytes = src_samples * sizeof(int16_t);
    if (wave.rate == dev_rate && dev_format == AUDIO_S16SYS &&
        (dev_channels == wave.channels || (dev_channels == 2 && wave.channels == 1))) {
      // Same rate and format: the conversion is only the channel duplication (done by the decode).
      out_len = dev_channels != wave.channels ? src_bytes * 2 : src_bytes;
      int16_t* out = static_cast<int16_t*>(SDL_malloc(out_len));
      if (!out) return nullptr;
      wave.decode_into(out, src_samples, dev_channels);
      return out;
    }
    // Another rate or layout (no wave of the game): decoded first, then converted.
    Pcm pcm;
    pcm.samples.resize(src_samples);
    wave.decode_into(pcm.samples.data(), src_samples, wave.channels);
    // Another rate or layout: SDL_AudioCVT as SDL_mixer does it, converting in place in a buffer of
    // len * len_mult, then shrunk to the converted length.
    SDL_AudioCVT cvt;
    const int r = SDL_BuildAudioCVT(&cvt, AUDIO_S16LSB, Uint8(wave.channels), wave.rate, dev_format,
                                    Uint8(dev_channels), dev_rate);
    if (r < 0) return nullptr;
    void* buf = SDL_calloc(1, size_t(cvt.len_mult) * src_bytes);
    if (!buf) return nullptr;
    // Little-endian source bytes (the host byte order of every target that matters, but explicit).
    uint8_t* b = static_cast<uint8_t*>(buf);
    for (size_t i = 0; i < src_samples; i++) {
      b[2 * i] = uint8_t(pcm.samples[i]);
      b[2 * i + 1] = uint8_t(uint16_t(pcm.samples[i]) >> 8);
    }
    out_len = src_bytes;
    if (r != 0) {
      cvt.buf = b;
      cvt.len = int(src_bytes);
      if (SDL_ConvertAudio(&cvt) < 0) {
        SDL_free(buf);
        return nullptr;
      }
      out_len = size_t(cvt.len_cvt);
      // Shrinking: in place; on NULL keep buf. A conversion that yields no bytes (SDL 2.32 on a
      // 1-frame wave at a higher rate) is an empty chunk, as Mix_LoadWAV_RW makes: keep buf, len 0.
      if (out_len > 0)
        if (void* small = SDL_realloc(buf, out_len)) buf = small;
    }
    return buf;
  }

  Mix_Chunk* chunk(int h) const {
    return h >= 0 && size_t(h) < chunks_.size() ? chunks_[size_t(h)] : nullptr;
  }
  void apply_volume(int v) { Mix_Volume(v, base_[size_t(v)] * wave_master_ / 128); }
  void warn_to(const std::string& m) {
    if (warn_) warn_(m);
  }
  void song_failed(const char* why) {
    if (song_warned_) return;
    song_warned_ = true;
    warn_to(std::string("cannot play a song: ") + why);
  }
  void drop_song() {
    if (music_) Mix_FreeMusic(music_);
    music_ = nullptr;
    song_.clear();
  }

  bool audio_inited_ = false, opened_ = false, songs_ok_ = false, song_warned_ = false;
  SoundWarn warn_;
  std::vector<Mix_Chunk*> chunks_;
  std::vector<void*> chunk_bufs_;  // chunks_[i]'s samples (the chunk does not own them)
  std::array<int, kChannels> base_{};
  int wave_master_ = 128;
  int music_vol_ = 128;
  std::vector<uint8_t> song_;
  Mix_Music* music_ = nullptr;
};

}  // namespace

Result<std::unique_ptr<ISoundOutput>> make_sdl2_sound_output(const std::string& soundfont_path,
                                                             SoundWarn warn) {
  auto out = std::make_unique<Sdl2Sound>();
  if (Status s = out->init(soundfont_path, std::move(warn)); !s)
    return Result<std::unique_ptr<ISoundOutput>>::fail(s.error().message);
  return Result<std::unique_ptr<ISoundOutput>>::ok(std::move(out));
}

}  // namespace tg
