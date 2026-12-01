// Ref-counted on-demand bitmap loading (mirrors the original's per-resource loading).
#pragma once

#include <cstdint>
#include <memory>
#include <unordered_map>

#include "core/result.h"
#include "res/bitmap.h"

namespace tg {

class ResFile;

class ResourceCache {
 public:
  explicit ResourceCache(ResFile& file) : file_(file) {}

  // Accepts a type-1 bitmap or a type-13 alias index. Each successful acquire must be
  // paired with release(index).
  Result<BitmapView> acquire_bitmap(uint16_t index);
  void release(uint16_t index);
  // The decoded bitmap of a type-1 `index` that is currently acquired, for writing in place (it
  // is the resource's one in-memory copy, shared by its users and aliases); else nullptr.
  Bitmap* writable(uint16_t index);
  size_t loaded_count() const { return bitmaps_.size(); }

 private:
  struct Entry {
    std::unique_ptr<Bitmap> bmp;
    int refs = 0;
  };
  Result<Bitmap*> acquire_base(uint16_t index);
  void release_base(uint16_t index);

  ResFile& file_;
  std::unordered_map<uint16_t, Entry> bitmaps_;
  std::unordered_map<uint16_t, uint16_t> alias_base_;  // alias index -> base index
};

}  // namespace tg
