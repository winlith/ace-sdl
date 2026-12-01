#pragma once

#include <functional>
#include <memory>
#include <string>

#include "core/result.h"
#include "services/sound_output.h"

namespace tg {

// An ISoundOutput over SDL2_mixer: 22050 Hz, 16-bit, stereo, 1024-sample buffer, 100 channels.
// Waves are Mix_Chunks (effective chunk volume = voice volume * wave master / 128), songs are
// Standard MIDI Files rendered through the soundfont at `soundfont_path` (SDL2_mixer's FluidSynth
// decoder). The destructor closes the mixer, so the output must outlive everything using it and
// be destroyed after it.
//
// Fails only when the audio device cannot be opened. Problems with songs are not failures: an
// empty or unreadable soundfont, or an SDL2_mixer without a FluidSynth decoder, makes play_song do
// nothing, and a description of each is passed to `warn` (when given; kept for the output's whole
// life) for the caller to show. A song that fails to load or start later is reported the same way,
// once per output.
using SoundWarn = std::function<void(const std::string&)>;
Result<std::unique_ptr<ISoundOutput>> make_sdl2_sound_output(const std::string& soundfont_path,
                                                             SoundWarn warn = nullptr);

}  // namespace tg
