#include "res/palette_res.h"

#include <string>

#include "res/resfile.h"

namespace tg {

Palette scene_palette(const ResFile& f) {
  Palette p = Palette::windows_default();
  const auto& e = f.palette_entries();
  p.load_entries(e.data(), e.size(), 10);
  return p;
}

Result<Palette> palette_resource(const ResFile& f, uint16_t index) {
  if (index >= f.index().size() || f.index()[index].type != 15)
    return Error{"resource " + std::to_string(index) + ": not a palette (type 15)"};
  auto s = f.blob_slice(index);
  if (!s) return s.error();
  Palette p = Palette::windows_default();
  p.load_entries(s.value().first, s.value().second, 10);
  return Result<Palette>::ok(p);
}

}  // namespace tg
