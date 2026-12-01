// The runtime's resource table: one slot per index-table entry plus
// spare slots for cloned resources.
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

#include "core/result.h"
#include "core/vartable.h"
#include "res/bitmap.h"
#include "sprite/world.h"

namespace tg {

class IAudio;
class Movie;
class ResFile;
class ResourceCache;
class TextObjects;

// What a click reads from a sprite's def in memory: +0 click script, +2 param, +8 drag-start
// script, +10 drop script, +0x10 disabled, +0x13 draggable. The fields are operand words. All six
// are 0 in all 9,762 defs of the game, so a new record starts empty instead of reading the file.
struct SpriteHotspot {
  uint16_t click = 0, param = 0, drag_start = 0, drop = 0;
  bool disabled = false, draggable = false;
};

class ResourceSlots {
 public:
  // All arguments must outlive this object; the World points at the background owned here.
  ResourceSlots(ResFile& file, ResourceCache& cache, World& world, TextObjects& texts, VarTable& vars);

  // Loading a loaded resource is a no-op. Per type: 1/13 bitmap held in the cache; 12/15/16/17
  // writable copy; 18 sprite, enabled, with every owned reference loaded; 19 text object; the
  // others are only marked loaded.
  Status load(uint16_t index, uint32_t now);
  // A bitmap, movie or text object a sprite still uses stays, and code stays for good: the
  // original has no unloader for 12/15/16/17, and a script may unload itself while it runs.
  void unload(uint16_t index);
  bool loaded(uint16_t index) const;
  uint16_t type(uint16_t index) const;  // 0 = no such resource
  Sprite* sprite(uint16_t index);

  // The record of a type-18 resource, created on first use: it exists from the
  // first load or hotspot command and outlives unload(), as the def in memory does. nullptr for
  // other types.
  SpriteHotspot* hotspot(uint16_t index);
  // Every record that exists, of the file's own resources: copies are left out.
  void for_each_hotspot(const std::function<void(SpriteHotspot&)>& fn);

  // Called with the index whenever a sprite is unloaded.
  std::function<void(uint16_t)> on_sprite_unload;
  // Called with the index when a loaded wave or MIDI resource (types 9, 4) is unloaded.
  std::function<void(uint16_t)> on_audio_unload;

  // Writable copy of a 12/15/16/17 resource, loaded on first use; `type` always receives the
  // resource type. nullptr for other types. The buffer stays put until unload_all().
  std::vector<uint8_t>* code(uint16_t index, uint16_t& type);

  // RESCOPYRESOURCE (types 18 and 10): a new, unloaded resource in the first free spare slot.
  Result<uint16_t> copy(uint16_t index);
  // Unloads and frees a spare slot; indices of the file itself are left alone.
  void remove_copy(uint16_t index);

  // Frees everything: scene exit. No script may be running.
  void unload_all();

  // The bitmaps on show (the composite parts, else the current cel) as resource indices.
  std::vector<uint16_t> shown_cels(const Sprite& s) const;

  // transfer_cmd without the final unload of `from`: `to` is loaded if needed, then takes over
  // from's position and bitmaps unless it is already on screen. `hide_from` hides `from` when
  // that takeover does not happen. Bitmaps `to` borrows stay held until its next cel change.
  Status transfer(uint16_t from, uint16_t to, bool hide_from, uint32_t now);
  // Drops the bitmaps borrowed by transfer().
  void release_borrowed(uint16_t index);

  // A private, decoded copy of bitmap `index` becomes the World's background.
  Status set_background(uint16_t index);
  // Parses the type-20 resource `index` (header {tileW, tileH, cols,
  // rows, mode, ?}, then cols*rows tile refs; a zero ref is an empty cell) and makes it the World's
  // tile map, holding every tile in the cache until the background changes. A ref that is not a
  // type-1 bitmap or type-13 alias, or does not load, a malformed header, or a mode other than 0
  // (iso, not ported) sets nothing and releases what was acquired. A mode failure is reported
  // through `unsupported_mode` (the mode number), not by its message. Never reads past the resource.
  struct TileBackgroundResult {
    Status status = Status::success();
    std::optional<uint16_t> unsupported_mode;  // set when the map's mode is not 0
  };
  TileBackgroundResult set_tile_background(uint16_t index);
  // Drops the bitmap background and the tile map, releasing the tiles.
  void clear_background();
  // Draws a sprite into the private background copy (see comp_to_background() in queue.h).
  void stamp(const Sprite& s);

  // After its type checks: draws `src` (a loaded bitmap or text object) into the
  // pixels of loaded bitmap `dst`, each placed around its hot spot (SPRITEDIBGETBOX) and src's
  // box moved by (x, y). The pixels are the resource's one decoded copy: the sprites and aliases
  // showing it see the change until it is unloaded. False (nothing drawn) when the boxes do not
  // overlap or either has no pixels.
  bool dib_merge(uint16_t dst, uint16_t src, int16_t x, int16_t y);

  TextObjects& texts() { return texts_; }

  // Type-11 movies. A loaded type-11 resource owns a Movie (at most 4, like
  // the original), made from the resources m, m + 1 and m + 2. Any failure (a fifth
  // movie, missing or unreadable data, a command list or frame table that does not parse) fails
  // the load, as the original does. `audio` may be null.
  static constexpr int kMaxMovies = 4;
  void set_audio(IAudio* audio) { audio_ = audio; }
  void set_trace(std::function<void(std::string_view)> t) { trace_ = std::move(t); }
  Movie* movie(uint16_t index);
  int movie_count() const;
  // Sets World::movie_proc / movie_claim to this object (Runtime::close_scene clears them).
  void install_movie_proc();
  // Built-in 0x6C: shifts every movie's due time by the time paused.
  void pause_movies(bool on, uint32_t now);
  ~ResourceSlots();

 private:
  Status load_movie(uint16_t index);
  void drop_movie(uint16_t index);
  struct CelBitmap {
    uint16_t index;
    BitmapView view;
    std::shared_ptr<const Bitmap> copy;  // a borrowed text cel's own pixels (view.bmp)
  };
  struct Slot {
    uint16_t type = 0;  // 0 = free spare slot
    uint16_t source = 0;  // file index holding the data (differs for copies)
    bool loaded = false;
    int refs = 0;  // sprites using this bitmap, movie or text object
    Sprite* sprite = nullptr;
    std::optional<SpriteHotspot> hotspot;
    std::vector<uint16_t> owned;  // what a sprite loaded for itself
    std::vector<CelBitmap> borrowed;
    std::vector<uint8_t> data;
    std::unique_ptr<Movie> movie;  // type 11
  };

  void reset_slots();
  std::vector<CelBitmap> shown(const Sprite& s) const;
  Status build_tile_background(uint16_t index, std::optional<uint16_t>& unsupported_mode);
  Status load_sprite(uint16_t index, uint32_t now);
  Status load_text(uint16_t index);
  void unload_sprite(uint16_t index);
  void release_tiles();

  ResFile& file_;
  ResourceCache& cache_;
  World& world_;
  TextObjects& texts_;
  VarTable& vars_;
  std::vector<Slot> slots_;
  std::unique_ptr<Bitmap> background_;
  std::vector<uint16_t> tile_refs_;  // cache indices held by the tile map, one per acquire
  IAudio* audio_ = nullptr;
  std::function<void(std::string_view)> trace_;
};

}  // namespace tg
