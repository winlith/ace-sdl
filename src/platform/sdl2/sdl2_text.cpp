#include "platform/sdl2/sdl2_text.h"

#include <SDL.h>
#include <SDL_ttf.h>

#include <algorithm>
#include <cstdlib>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <utility>

#include "core/cp1252.h"
#include "res/bitmap.h"

namespace tg {
namespace {

int total_height(TTF_Font* f) { return TTF_FontAscent(f) - TTF_FontDescent(f); }

// A font file's bytes, read once and shared by every rasterizer of the same path while one of
// them is alive. Each size is opened from memory: TTF_OpenFont would read the file again for every
// size the height search tries.
struct FontBytes {
  void* data = nullptr;
  size_t size = 0;
  FontBytes() = default;
  FontBytes(const FontBytes&) = delete;
  FontBytes& operator=(const FontBytes&) = delete;
  ~FontBytes() { SDL_free(data); }
};

std::mutex g_fonts_mutex;
std::map<std::string, std::weak_ptr<const FontBytes>> g_font_files;
int g_font_file_opens = 0;

std::shared_ptr<const FontBytes> load_font_file(const std::string& path) {
  std::lock_guard<std::mutex> lock(g_fonts_mutex);
  if (auto it = g_font_files.find(path); it != g_font_files.end())
    if (auto kept = it->second.lock()) return kept;
  for (auto it = g_font_files.begin(); it != g_font_files.end();)  // drop the freed ones
    it = it->second.expired() ? g_font_files.erase(it) : std::next(it);
  ++g_font_file_opens;
  auto bytes = std::make_shared<FontBytes>();
  bytes->data = SDL_LoadFile(path.c_str(), &bytes->size);
  if (!bytes->data) return nullptr;
  g_font_files[path] = bytes;
  return bytes;
}

class Sdl2Text : public ITextRasterizer {
 public:
  explicit Sdl2Text(std::string path) : path_(std::move(path)) {}
  ~Sdl2Text() override {
    for (auto& kv : fonts_) TTF_CloseFont(kv.second);
    if (inited_) TTF_Quit();  // balances this instance's TTF_Init (reference counted)
  }

  Status init() {
    if (TTF_Init() != 0) return Status::fail(std::string("TTF_Init: ") + TTF_GetError());
    inited_ = true;
    bytes_ = load_font_file(path_);
    if (!bytes_) return Status::fail("cannot open font " + path_ + ": " + SDL_GetError());
    TTF_Font* f = open_font(16);
    if (!f) return Status::fail("cannot open font " + path_ + ": " + TTF_GetError());
    TTF_CloseFont(f);
    return Status::success();
  }

  Result<TextImage> render(std::string_view text, const TextStyle& st) override {
    TTF_Font* font = font_for(st.face, st.height);
    if (!font) return Result<TextImage>::fail("cannot open font " + path_);
    const std::string utf8 = cp1252_to_utf8(text);
    const SDL_Color white{255, 255, 255, 255};
    const bool boxed = st.box_w > 0 && st.box_h > 0;
    const int align = (st.flags & 1) ? TTF_WRAPPED_ALIGN_CENTER
                      : (st.flags & 2) ? TTF_WRAPPED_ALIGN_RIGHT : TTF_WRAPPED_ALIGN_LEFT;
    TTF_SetFontWrappedAlign(font, align);

    // The image is (box + 1) square-ish; refuse before allocating anything large.
    constexpr int kMaxDim = kMaxBitmapDim;
    if (st.box_w < 0 || st.box_h < 0 || (boxed && (st.box_w + 1 > kMaxDim || st.box_h + 1 > kMaxDim)))
      return Result<TextImage>::fail("text box too large");

    SDL_Surface* s = nullptr;
    if (!utf8.empty()) {
      // Measure first: SDL_ttf allocates the whole surface. SDL_ttf has no wrapped size query, so
      // measure each hard line. With a wrap length SDL_ttf also breaks rows on '\r' (so "\r\n" is
      // two rows); without one only on '\n'. A boxed line is estimated at 2 * ceil(width / box):
      // greedy word wrapping can need up to about twice the minimum. Boxed text never occurs in
      // the shipped data (all boxes are 0x0), so over-rejecting is acceptable.
      const char* delims = boxed ? "\r\n" : "\n";
      long long mw = 0, rows = 0;
      size_t pos = 0;
      while (pos <= utf8.size()) {
        size_t nl = utf8.find_first_of(delims, pos);
        if (nl == std::string::npos) nl = utf8.size();
        const std::string line = utf8.substr(pos, nl - pos);
        int lw = 0, lh = 0;
        if (!line.empty() && TTF_SizeUTF8(font, line.c_str(), &lw, &lh) != 0)
          return Result<TextImage>::fail(std::string("text measure failed: ") + TTF_GetError());
        if (boxed) {
          mw = std::max<long long>(mw, std::min(lw, st.box_w));
          rows += lw == 0 ? 1 : 2 * ((lw + st.box_w - 1) / st.box_w);
        } else {
          mw = std::max<long long>(mw, lw);
          rows += 1;
        }
        pos = nl + 1;
        if (nl == utf8.size() - 1 && rows > 0) break;  // SDL_ttf drops a trailing break
      }
      const long long mh = total_height(font) + (rows - 1) * std::max(1, TTF_FontLineSkip(font));
      if (mw + 1 > kMaxDim || mh + 1 > kMaxDim)
        return Result<TextImage>::fail("text too large to render (measured " + std::to_string(mw) +
                                       "x" + std::to_string(mh) + ")");
      s = TTF_RenderUTF8_Solid_Wrapped(font, utf8.c_str(), white, boxed ? Uint32(st.box_w) : 0);
      if (!s) return Result<TextImage>::fail(std::string("text render failed: ") + TTF_GetError());
    }
    // A game line is ascent + descent tall; SDL_ttf surfaces are a little taller, so count the
    // lines and rebuild the height from the line skip.
    const int skip = std::max(1, TTF_FontLineSkip(font));
    const int lines = s ? std::max(1, (s->h + skip / 2) / skip) : 1;
    const int sw = s ? s->w : 0, sh = total_height(font) + (lines - 1) * skip;
    if (sw + 1 > kMaxDim || sh + 1 > kMaxDim || (s && s->h > kMaxDim * 4)) {
      if (s) SDL_FreeSurface(s);
      return Result<TextImage>::fail("text image too large");
    }

    TextImage img;
    int ox = 0, oy = 0;
    if (boxed) {
      img.w = st.box_w + 1;
      img.h = st.box_h + 1;
      if (st.flags & 1) ox = (st.box_w - sw) / 2;
      else if (st.flags & 2) ox = st.box_w - sw;
      if (st.flags & 4) oy = (st.box_h - sh) / 2;
      else if (st.flags & 8) oy = st.box_h - sh;
    } else {
      img.w = sw + 1;
      img.h = sh + 1;
    }
    img.px.assign(size_t(img.w) * size_t(img.h), 0);
    if (s) {
      if (SDL_MUSTLOCK(s)) SDL_LockSurface(s);
      const auto* base = static_cast<const uint8_t*>(s->pixels);
      for (int y = 0; y < std::min(s->h, sh); ++y) {
        const int dy = y + oy;
        if (dy < 0 || dy >= img.h) continue;
        for (int x = 0; x < s->w; ++x) {
          const int dx = x + ox;
          if (dx < 0 || dx >= img.w) continue;
          if (base[size_t(y) * size_t(s->pitch) + size_t(x)] != 0) img.px[size_t(dy) * size_t(img.w) + size_t(dx)] = st.colour;
        }
      }
      if (SDL_MUSTLOCK(s)) SDL_UnlockSurface(s);
      SDL_FreeSurface(s);
    }
    return Result<TextImage>::ok(std::move(img));
  }

 private:
  // `height` is CreateFont's lfHeight, which the original passes on unchanged:
  //   > 0  the cell height (ascent + descent): the point size whose ascent + descent is closest;
  //   < 0  the character height (cell minus internal leading) = the em: the point size |height|;
  //   = 0  the font mapper's default height. Windows picks it by machine; this port uses a
  //        16 px cell (about Windows' default text size at 96 dpi). The shipped data has no
  //        text object with height <= 0, so the value is only a safe fallback.
  // The cache key is the signed request, so the three cases never share a font.
  TTF_Font* font_for(const std::string& face, int height) {
    constexpr int kDefaultCell = 16;
    height = std::clamp(height, -1000, 1000);
    const auto key = std::make_pair(face, height);
    if (auto it = fonts_.find(key); it != fonts_.end()) return it->second;
    if (height < 0) return remember(key, open_font(-height));
    if (height == 0) height = kDefaultCell;
    int lo = 1, hi = 2000;
    while (lo < hi) {  // smallest size with total >= height
      const int mid = (lo + hi) / 2;
      TTF_Font* f = open_font(mid);
      if (!f) return nullptr;
      const int t = total_height(f);
      TTF_CloseFont(f);
      if (t >= height) hi = mid; else lo = mid + 1;
    }
    int best = lo;
    if (lo > 1) {
      TTF_Font *a = open_font(lo), *b = open_font(lo - 1);
      if (a && b && std::abs(total_height(b) - height) < std::abs(total_height(a) - height)) best = lo - 1;
      if (a) TTF_CloseFont(a);
      if (b) TTF_CloseFont(b);
    }
    return remember(key, open_font(best));
  }

  // The font at a point size, from the bytes in memory (the RWops is closed with the font).
  TTF_Font* open_font(int size) {
    SDL_RWops* rw = SDL_RWFromConstMem(bytes_->data, int(bytes_->size));
    return rw ? TTF_OpenFontRW(rw, 1, size) : nullptr;
  }

  TTF_Font* remember(const std::pair<std::string, int>& key, TTF_Font* f) {
    if (f) {
      TTF_SetFontHinting(f, TTF_HINTING_MONO);
      fonts_[key] = f;
    }
    return f;
  }

  bool inited_ = false;
  std::string path_;
  std::shared_ptr<const FontBytes> bytes_;  // outlives fonts_: declared before it
  std::map<std::pair<std::string, int>, TTF_Font*> fonts_;
};

}  // namespace

int sdl2_font_file_opens() {
  std::lock_guard<std::mutex> lock(g_fonts_mutex);
  return g_font_file_opens;
}

Result<std::unique_ptr<ITextRasterizer>> make_sdl2_text_rasterizer(const std::string& font_path) {
  auto r = std::make_unique<Sdl2Text>(font_path);
  if (auto st = r->init(); !st) return st.error();
  return Result<std::unique_ptr<ITextRasterizer>>::ok(std::move(r));
}

}  // namespace tg
