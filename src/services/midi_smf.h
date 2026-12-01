// Type-4 MIDI resources to Standard MIDI Files (as in the local reference tool audio_extract.py).
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "core/result.h"

namespace tg {

// `res` is the whole resource (6-byte header + u32 events). Output is SMF type 0 at 1000 ticks per
// quarter note and 1,000,000 us per quarter, so a tick is a millisecond; delays use the player's
// timing (midi_delay_ms), so the song's length is midi_length_ms. Events that are not channel
// messages are skipped.
Result<std::vector<uint8_t>> midi_to_smf(const uint8_t* res, size_t n);

}  // namespace tg
