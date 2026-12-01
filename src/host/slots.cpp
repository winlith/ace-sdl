#include "host/slots.h"

#include <algorithm>
#include <string>
#include <utility>

#include "core/value.h"
#include "gfx/blit.h"
#include "res/cache.h"
#include "res/resfile.h"
#include "res/sprite_def.h"
#include "services/audio.h"
#include "services/movie.h"
#include "services/text.h"
#include "sprite/queue.h"
#include "sprite/sprite_state.h"

namespace tg {

namespace {

bool is_code(uint16_t t) { return t == 12 || t == 15 || t == 16 || t == 17; }
bool is_bitmap(uint16_t t) { return t == 1 || t == 13; }
// Resources whose slot counts the sprites using them.
bool is_counted(uint16_t t) { return is_bitmap(t) || t == 11 || t == 19; }

// SPRITEDIBGETBOX in 16-bit arithmetic, moved by (dx, dy) as OFFSETRECT does.
Rect dib_box(const BitmapView& v, int16_t dx, int16_t dy) {
  const int w = v.bmp->hdr.width, h = v.bmp->hdr.height;
  Rect r;
  r.left = int16_t(int16_t(v.hot_x + (1 - w) / 2) + dx);
  r.top = int16_t(int16_t(v.hot_y - (h - 1) / 2) + dy);
  r.right = int16_t(int16_t(v.hot_x + (1 - w) / 2 + w) + dx);
  r.bottom = int16_t(int16_t(v.hot_y - (h - 1) / 2 + h) + dy);
  return r;
}

constexpr size_t kTileMapHeaderBytes = 12;  // 6 words

bool empty(const Rect& r) { return r.left >= r.right || r.top >= r.bottom; }

}  // namespace

ResourceSlots::ResourceSlots(ResFile& file, ResourceCache& cache, World& world, TextObjects& texts,
                             VarTable& vars)
    : file_(file), cache_(cache), world_(world), texts_(texts), vars_(vars) {
  reset_slots();
}

void ResourceSlots::reset_slots() {
  const auto& index = file_.index();
  slots_.clear();
  slots_.resize(index.size());
  for (size_t i = 0; i < index.size(); i++) {
    slots_[i].type = index[i].type;
    slots_[i].source = uint16_t(i);
  }
}

uint16_t ResourceSlots::type(uint16_t index) const {
  return index < slots_.size() ? slots_[index].type : uint16_t(0);
}

bool ResourceSlots::loaded(uint16_t index) const {
  return index < slots_.size() && slots_[index].loaded;
}

Sprite* ResourceSlots::sprite(uint16_t index) {
  return index < slots_.size() ? slots_[index].sprite : nullptr;
}

Status ResourceSlots::load(uint16_t index, uint32_t now) {
  const uint16_t t = type(index);
  if (t == 0) return Status::fail("resource " + std::to_string(index) + ": no such resource");
  Slot& s = slots_[index];
  if (is_code(t)) {
    uint16_t unused;
    if (!code(index, unused))
      return Status::fail("resource " + std::to_string(index) + ": unreadable");
    return Status::success();
  }
  if (t == 18) return load_sprite(index, now);
  if (t == 19) return load_text(index);
  if (t == 11) return load_movie(index);
  if (is_bitmap(t) && !s.loaded) {
    auto v = cache_.acquire_bitmap(index);
    if (!v) return v.error();
  }
  s.loaded = true;
  return Status::success();
}

Status ResourceSlots::load_sprite(uint16_t index, uint32_t now) {
  if (slots_[index].sprite) return Status::success();
  auto parsed = parse_sprite_def(file_, slots_[index].source);
  if (!parsed) return parsed.error();
  SpriteDef def = parsed.take();
  def.own_index = index;
  if (def.level_var >= 0) def.level = vars_.get(uint16_t(def.level_var));  // read at creation

  auto created = world_.create(def, cache_);
  if (!created) return created.error();
  Sprite* sp = created.value();
  sp->enabled = true;
  hotspot(index);
  // Published first: a def that lists itself finds the sprite and stops there.
  slots_[index].sprite = sp;
  slots_[index].loaded = true;

  for (uint16_t ref : def.owned) {
    Status st = load(ref, now);
    if (!st) {
      unload_sprite(index);
      return st;
    }
    Slot& o = slots_[ref];
    if (o.type == 19) {
      // A ninth sprite fails to load, as the original's does.
      if (!texts_.add_user(ref, sp)) {
        unload_sprite(index);
        unload(ref);
        return Status::fail("resource " + std::to_string(ref) + ": text object already has " +
                            std::to_string(kMaxTextUsers) + " sprites");
      }
      // The cel table gets the rendered bitmap (record +0) of the object.
      const BitmapView v = text_view(*texts_.get(ref));
      for (size_t i = 0; i < sp->cels.size() && i < sp->views.size(); i++)
        if (sp->cels[i].is_text && sp->cels[i].index == ref) sp->views[i] = v;
    }
    if (is_counted(o.type)) o.refs++;
    slots_[index].owned.push_back(ref);
  }
  return Status::success();
}

Status ResourceSlots::load_text(uint16_t index) {
  Slot& s = slots_[index];
  if (s.loaded) return Status::success();
  auto blob = file_.blob_slice(s.source);
  if (!blob) return blob.error();
  if (blob.value().second < kTextRecordSize)
    return Status::fail("resource " + std::to_string(index) + ": truncated text object");
  texts_.create(index, blob.value().first);
  s.loaded = true;
  return Status::success();
}

void ResourceSlots::unload(uint16_t index) {
  const uint16_t t = type(index);
  if (t == 0 || is_code(t)) return;
  if (t == 18) {
    unload_sprite(index);
    return;
  }
  Slot& s = slots_[index];
  if (!s.loaded || s.refs > 0) return;
  if (is_bitmap(t)) cache_.release(index);
  if (t == 19) texts_.destroy(index);
  if (t == 11) drop_movie(index);
  if ((t == 4 || t == 9) && on_audio_unload) on_audio_unload(index);
  s.loaded = false;
}

Movie* ResourceSlots::movie(uint16_t index) {
  return index < slots_.size() ? slots_[index].movie.get() : nullptr;
}

int ResourceSlots::movie_count() const {
  int n = 0;
  for (const Slot& s : slots_) n += s.movie ? 1 : 0;
  return n;
}

// The command list is the resource, the stream and the frame
// table are the next two. Any failure (a fifth movie, no memory, a command list or
// frame table that does not parse) is a failed load.
Status ResourceSlots::load_movie(uint16_t index) {
  Slot& s = slots_[index];
  if (s.loaded) return Status::success();
  const std::string name = "resource " + std::to_string(index) + ": ";
  if (movie_count() >= kMaxMovies)
    return Status::fail(name + "more than " + std::to_string(kMaxMovies) + " movies");
  if (index > 0xFFFD || type(uint16_t(index + 1)) != 2 || type(uint16_t(index + 2)) != 2)
    return Status::fail(name + "movie data (the next two resources) are not raw data");
  auto cmds = file_.blob_slice(s.source);
  auto stream = file_.read_resource(uint16_t(index + 1));
  auto table = file_.read_resource(uint16_t(index + 2));
  if (!cmds || !stream || !table) return Status::fail(name + "movie resources unreadable");
  auto made = Movie::create(index, Span<const uint8_t>(cmds.value().first, cmds.value().second),
                            stream.take(), Span<const uint8_t>(table.value()), audio_);
  if (!made) return Status::fail(name + made.error().message);
  s.movie = made.take();
  s.loaded = true;
  s.movie->set_trace([this, index](const std::string& m) {
    if (trace_) trace_("movie " + std::to_string(index) + ": " + m);
  });
  return Status::success();
}

// The sprites showing the movie's canvas let go of it first, so none keeps a dangling bitmap even
// when the script unloads the movie under a sprite that does not own it.
void ResourceSlots::drop_movie(uint16_t index) {
  Slot& s = slots_[index];
  if (!s.movie) return;
  const Bitmap* canvas = &s.movie->frame();
  for (const auto& sp : world_.sprites()) {
    bool shown = false;
    for (const Part& p : sp->parts) shown = shown || p.view.bmp == canvas;
    if (!shown) continue;
    sp->parts.clear();
    sp->parts_valid = false;
    sp->visible = false;
    sp->bounds = compute_bounds(*sp);
  }
  s.movie.reset();
}

void ResourceSlots::install_movie_proc() {
  world_.movie_claim = [this](Sprite& sp, uint16_t ref) {
    Movie* m = movie(ref);
    return m && m->claim(&sp);
  };
  world_.movie_proc = [this](Sprite&, uint16_t ref, uint32_t now) {
    MovieDelivery d;
    Movie* m = movie(ref);
    if (!m) return d;
    const Movie::Step st = m->call(now);
    d.playing = st.playing;
    if (st.playing && st.frame_ready) d.frame = &m->frame();
    return d;
  };
}

void ResourceSlots::pause_movies(bool on, uint32_t now) {
  for (Slot& s : slots_)
    if (s.movie) s.movie->pause(on, now);
}

// The movie hooks are cleared where the scene closes (Runtime::close_scene), not here: an old
// ResourceSlots going away must never wipe the hooks of a newer scene.
ResourceSlots::~ResourceSlots() = default;

void ResourceSlots::unload_sprite(uint16_t index) {
  Slot& s = slots_[index];
  Sprite* sp = s.sprite;
  if (!sp) return;
  if (on_sprite_unload) on_sprite_unload(index);
  s.sprite = nullptr;
  s.loaded = false;
  for (Slot& m : slots_)  // every claim it holds, owned movie or not
    if (m.movie && m.movie->owned_by(sp)) m.movie->release_claim();
  release_borrowed(index);
  std::vector<uint16_t> owned = std::move(s.owned);
  s.owned.clear();
  for (uint16_t ref : owned) {
    Slot& o = slots_[ref];
    if (o.type == 19) texts_.remove_user(ref, sp);
    if (is_counted(o.type) && o.refs > 0) o.refs--;
  }
  world_.destroy(sp, cache_);  // `sp` may stay allocated, but it is gone from here on
  for (uint16_t ref : owned) unload(ref);
}

SpriteHotspot* ResourceSlots::hotspot(uint16_t index) {
  if (type(index) != 18) return nullptr;
  std::optional<SpriteHotspot>& h = slots_[index].hotspot;
  if (!h) h.emplace();
  return &*h;
}

void ResourceSlots::for_each_hotspot(const std::function<void(SpriteHotspot&)>& fn) {
  for (size_t i = 0; i < file_.index().size() && i < slots_.size(); i++)
    if (slots_[i].hotspot) fn(*slots_[i].hotspot);
}

std::vector<uint8_t>* ResourceSlots::code(uint16_t index, uint16_t& t) {
  t = type(index);
  if (!is_code(t)) return nullptr;
  Slot& s = slots_[index];
  if (!s.loaded) {
    auto blob = file_.blob_slice(s.source);
    if (!blob) return nullptr;
    s.data.assign(blob.value().first, blob.value().first + blob.value().second);
    s.loaded = true;
  }
  return &s.data;
}

Result<uint16_t> ResourceSlots::copy(uint16_t index) {
  const uint16_t t = type(index);
  if (t != 18 && t != 10)
    return Error{"resource " + std::to_string(index) + ": only types 18 and 10 can be copied"};
  const size_t first = file_.index().size();
  const size_t limit = std::min<size_t>(first + file_.spare_slots(), 0xFFFF);
  size_t i = first;
  while (i < slots_.size() && slots_[i].type != 0) i++;
  if (i >= limit) return Error{"no spare resource slot"};
  if (i == slots_.size()) slots_.emplace_back();
  const uint16_t source = slots_[index].source;
  slots_[i].type = t;
  slots_[i].source = source;
  return Result<uint16_t>::ok(uint16_t(i));
}

void ResourceSlots::remove_copy(uint16_t index) {
  if (index < file_.index().size() || index >= slots_.size() || slots_[index].type == 0) return;
  unload(index);
  slots_[index] = Slot{};
}

void ResourceSlots::unload_all() {
  for (size_t i = 0; i < slots_.size(); i++) unload_sprite(uint16_t(i));
  for (size_t i = 0; i < slots_.size(); i++) {
    slots_[i].refs = 0;
    unload(uint16_t(i));
  }
  texts_.clear();
  clear_background();
  reset_slots();
}

std::vector<ResourceSlots::CelBitmap> ResourceSlots::shown(const Sprite& s) const {
  std::vector<CelBitmap> out;
  if (!(s.parts_valid && !s.parts.empty())) {
    if (const BitmapView* v = current_view(s))
      out.push_back({s.cels[size_t(s.cur_cel)].index, *v, nullptr});
    return out;
  }
  auto same = [](const BitmapView& a, const BitmapView& b) {  // aliases share `bmp`
    return a.bmp == b.bmp && a.flags == b.flags && a.hot_x == b.hot_x && a.hot_y == b.hot_y;
  };
  for (const Part& p : s.parts) {
    if (!p.view.bmp) continue;
    auto own = std::find_if(s.views.begin(), s.views.end(),
                            [&](const BitmapView& v) { return same(v, p.view); });
    if (own != s.views.end()) {
      out.push_back({s.cels[size_t(own - s.views.begin())].index, p.view, nullptr});
    } else if (s.id < slots_.size()) {
      const auto& lent = slots_[s.id].borrowed;
      auto b = std::find_if(lent.begin(), lent.end(),
                            [&](const CelBitmap& c) { return same(c.view, p.view); });
      if (b != lent.end()) out.push_back({b->index, p.view, nullptr});
    }
  }
  return out;
}

std::vector<uint16_t> ResourceSlots::shown_cels(const Sprite& s) const {
  std::vector<uint16_t> ids;
  for (const CelBitmap& c : shown(s)) ids.push_back(c.index);
  return ids;
}

Status ResourceSlots::transfer(uint16_t from, uint16_t to, bool hide_from, uint32_t now) {
  Sprite* src = sprite(from);
  if (!src) return Status::success();
  const std::vector<CelBitmap> bitmaps = shown(*src);
  empty_queue(*src);
  src->update_pending = false;

  const bool existed = sprite(to) != nullptr;
  if (!existed) {
    Status st = load(to, now);
    if (!st) return st;
  }
  Sprite* dst = sprite(to);
  if (!existed || !dst->visible) {
    // `to` holds what it now shows until its next cel change.
    std::vector<CelBitmap> held;
    std::vector<Part> parts;
    for (const CelBitmap& b : bitmaps) {
      if (type(b.index) == 19) {
        // A text object frees its bitmap when it re-renders or unloads, and `to` is not one of
        // its users: `to` keeps a private copy (the original kept a pointer that could dangle).
        CelBitmap c{b.index, b.view, std::make_shared<const Bitmap>(*b.view.bmp)};
        c.view.bmp = c.copy.get();
        parts.push_back(Part{c.view, 0, 0});
        held.push_back(std::move(c));
        continue;
      }
      auto v = cache_.acquire_bitmap(b.index);
      if (!v) {
        for (const CelBitmap& h : held)
          if (!h.copy) cache_.release(h.index);
        return v.error();
      }
      held.push_back({b.index, b.view, nullptr});
      parts.push_back(Part{b.view, 0, 0});
    }
    release_borrowed(to);
    slots_[to].borrowed = std::move(held);
    dst->cel_callback = !parts.empty();
    transfer_display(*dst, *src, std::move(parts));
  } else if (hide_from) {
    hide(*src);
  }
  world_.swap_order(dst, src);
  return Status::success();
}

void ResourceSlots::release_borrowed(uint16_t index) {
  if (index >= slots_.size()) return;
  for (const CelBitmap& b : slots_[index].borrowed)
    if (!b.copy) cache_.release(b.index);
  slots_[index].borrowed.clear();
}

Status ResourceSlots::set_background(uint16_t index) {
  auto v = cache_.acquire_bitmap(index);
  if (!v) return v.error();
  auto copy = std::make_unique<Bitmap>();
  copy->hdr = v.value().bmp->hdr;
  copy->hdr.flags = BMP_TOPDOWN;
  copy->hdr.stride = copy->hdr.width;
  copy->data = bitmap_pixels_topdown(*v.value().bmp);
  cache_.release(index);
  background_ = std::move(copy);
  world_.set_background(BitmapView{background_.get(), BMP_TOPDOWN, 0, 0});  // drops a tile map
  release_tiles();
  return Status::success();
}

ResourceSlots::TileBackgroundResult ResourceSlots::set_tile_background(uint16_t index) {
  TileBackgroundResult r;
  r.status = build_tile_background(index, r.unsupported_mode);
  return r;
}

Status ResourceSlots::build_tile_background(uint16_t index,
                                            std::optional<uint16_t>& unsupported_mode) {
  if (type(index) != 20) return Status::fail("resource " + std::to_string(index) + ": not a tile map");
  auto blob = file_.blob_slice(slots_[index].source);
  if (!blob) return blob.error();
  const uint8_t* d = blob.value().first;
  const size_t n = blob.value().second;
  if (n < kTileMapHeaderBytes)
    return Status::fail("resource " + std::to_string(index) + ": tile map header truncated");
  auto word = [&](size_t i) { return uint16_t(d[2 * i] | d[2 * i + 1] << 8); };
  const int tw = int16_t(word(0)), th = int16_t(word(1)), cols = int16_t(word(2)),
            rows = int16_t(word(3));
  if (tw <= 0 || th <= 0 || cols <= 0 || rows <= 0)
    return Status::fail("resource " + std::to_string(index) + ": tile map sizes must be positive");
  if (cols * tw > 32767 || rows * th > 32767)
    return Status::fail("resource " + std::to_string(index) + ": tile map larger than 32767 pixels");
  const size_t count = size_t(cols) * size_t(rows);
  if (n < kTileMapHeaderBytes + 2 * count)
    return Status::fail("resource " + std::to_string(index) + ": tile map shorter than its tile list");
  if (word(4) != 0) {
    unsupported_mode = word(4);
    return Status::fail("resource " + std::to_string(index) + ": tile map mode " +
                        std::to_string(word(4)) + " is not ported");
  }

  TileMap map;
  map.tile_w = tw;
  map.tile_h = th;
  map.cols = cols;
  map.rows = rows;
  map.tiles.resize(count);
  std::vector<uint16_t> held;
  auto drop = [&] {
    for (uint16_t i : held) cache_.release(i);
  };
  for (size_t i = 0; i < count; i++) {
    const uint16_t ref = word(6 + i);
    if (ref == 0) continue;  // an empty cell
    if (ref < kConstantBase) {  // a variable ref (the original reads the variable): not ported
      drop();
      return Status::fail("resource " + std::to_string(index) + ": tile " + std::to_string(i) +
                          " is a variable reference");
    }
    const uint16_t t = ref_to_index(ref);
    if (!is_bitmap(type(t))) {
      drop();
      return Status::fail("resource " + std::to_string(index) + ": tile " + std::to_string(i) +
                          " refers to resource " + std::to_string(t) + ", not a bitmap");
    }
    auto v = cache_.acquire_bitmap(t);
    if (!v) {
      drop();
      return v.error();
    }
    held.push_back(t);
    map.tiles[i] = v.value();
  }
  // The new tiles are held before the old ones go, so re-applying a map never frees a bitmap.
  release_tiles();
  tile_refs_ = std::move(held);
  world_.set_tile_map(std::move(map));  // before the bitmap behind the old view is freed
  background_.reset();
  return Status::success();
}

void ResourceSlots::release_tiles() {
  for (uint16_t i : tile_refs_) cache_.release(i);
  tile_refs_.clear();
}

void ResourceSlots::clear_background() {
  world_.set_background(std::nullopt);  // also drops a tile map
  background_.reset();
  release_tiles();
}

void ResourceSlots::stamp(const Sprite& s) {
  if (!background_) return;
  Surface8 surface(background_->hdr.width, background_->hdr.height);
  surface.px.swap(background_->data);
  stamp_sprite(world_, s, surface);
  surface.px.swap(background_->data);
  background_->version = new_bitmap_version();
}

bool ResourceSlots::dib_merge(uint16_t dst, uint16_t src, int16_t x, int16_t y) {
  if (type(dst) != 1 || !loaded(dst) || !loaded(src)) return false;
  Bitmap* target = cache_.writable(dst);
  if (!target) return false;
  BitmapView from;
  if (type(src) == 19) {
    const TextObject* t = texts_.get(src);
    if (!t) return false;
    from = text_view(*t);
  } else if (type(src) == 1) {
    auto v = cache_.acquire_bitmap(src);  // held by the slot already; only the view is wanted
    if (!v) return false;
    from = v.value();
    cache_.release(src);
  } else {
    return false;
  }
  if (!from.bmp) return false;  // a text object without an image [port choice]

  const BitmapView to{target, target->hdr.flags, target->hdr.hot_x, target->hdr.hot_y};
  const Rect d = dib_box(to, 0, 0);
  const Rect s = dib_box(from, x, y);
  // INTERSECTRECT: nothing when either rectangle or their intersection is empty.
  if (empty(d) || empty(s)) return false;
  const Rect i{std::max(d.left, s.left), std::max(d.top, s.top), std::min(d.right, s.right),
               std::min(d.bottom, s.bottom)};
  if (empty(i)) return false;
  merge_into(*target, from, s.left - d.left, s.top - d.top);  // clipped to dst = the intersection
  return true;
}

}  // namespace tg
