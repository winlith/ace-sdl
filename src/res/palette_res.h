// Scene palettes from a resource file.
#pragma once

#include "core/result.h"
#include "gfx/palette.h"

namespace tg {

class ResFile;

// Windows statics + the file's key-6 palette at 10..245.
Palette scene_palette(const ResFile& f);
// Windows statics + type-15 palette resource `index` at 10..245.
Result<Palette> palette_resource(const ResFile& f, uint16_t index);

}  // namespace tg
