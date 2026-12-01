#include "res/cache.h"

#include <string>

#include "core/value.h"
#include "res/resfile.h"

namespace tg {

Result<Bitmap*> ResourceCache::acquire_base(uint16_t index) {
  auto it = bitmaps_.find(index);
  if (it != bitmaps_.end()) {
    it->second.refs++;
    return Result<Bitmap*>::ok(it->second.bmp.get());
  }
  auto raw = file_.read_resource(index);
  if (!raw) return raw.error();
  auto b = parse_bitmap(raw.value().data(), raw.value().size());
  if (!b) return Error{"resource " + std::to_string(index) + ": " + b.error().message};
  Entry e;
  e.bmp = std::make_unique<Bitmap>(b.take());
  e.refs = 1;
  Bitmap* p = e.bmp.get();
  bitmaps_.emplace(index, std::move(e));
  return Result<Bitmap*>::ok(p);
}

void ResourceCache::release_base(uint16_t index) {
  auto it = bitmaps_.find(index);
  if (it == bitmaps_.end()) return;
  if (--it->second.refs <= 0) bitmaps_.erase(it);
}

Result<BitmapView> ResourceCache::acquire_bitmap(uint16_t index) {
  const auto& idx = file_.index();
  if (index >= idx.size()) return Error{"resource " + std::to_string(index) + ": no such index"};
  const uint16_t type = idx[index].type;
  if (type == 1) {
    auto b = acquire_base(index);
    if (!b) return b.error();
    const Bitmap* bmp = b.value();
    return Result<BitmapView>::ok({bmp, bmp->hdr.flags, bmp->hdr.hot_x, bmp->hdr.hot_y});
  }
  if (type == 13) {
    auto s = file_.blob_slice(index);
    if (!s) return s.error();
    auto a = parse_alias(s.value().first, s.value().second);
    if (!a) return Error{"resource " + std::to_string(index) + ": " + a.error().message};
    const uint16_t base = ref_to_index(a.value().base_ref);
    if (base >= idx.size() || idx[base].type != 1)
      return Error{"resource " + std::to_string(index) + ": alias base is not a bitmap"};
    auto b = acquire_base(base);
    if (!b) return b.error();
    alias_base_[index] = base;
    const Bitmap* bmp = b.value();
    BitmapView v{bmp, uint16_t((bmp->hdr.flags & ~0x30) | (a.value().flags & 0x30)), a.value().hot_x,
                 a.value().hot_y};
    return Result<BitmapView>::ok(v);
  }
  return Error{"resource " + std::to_string(index) + ": type " + std::to_string(type) +
               " is not a bitmap"};
}

Bitmap* ResourceCache::writable(uint16_t index) {
  const auto& idx = file_.index();
  if (index >= idx.size() || idx[index].type != 1) return nullptr;
  auto it = bitmaps_.find(index);
  return it == bitmaps_.end() ? nullptr : it->second.bmp.get();
}

void ResourceCache::release(uint16_t index) {
  auto a = alias_base_.find(index);
  if (a != alias_base_.end()) {
    release_base(a->second);
    return;  // alias mapping kept; it is a pure function of the file
  }
  release_base(index);
}

}  // namespace tg
