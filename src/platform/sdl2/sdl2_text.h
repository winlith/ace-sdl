#pragma once

#include <memory>
#include <string>

#include "core/result.h"
#include "services/text_raster.h"

namespace tg {

// Opens the TTF at font_path (every face maps to it). Initialises SDL_ttf, independent of video.
Result<std::unique_ptr<ITextRasterizer>> make_sdl2_text_rasterizer(const std::string& font_path);

// How many times this process has tried to load a font file (all rasterizers, all paths).
int sdl2_font_file_opens();

}  // namespace tg
