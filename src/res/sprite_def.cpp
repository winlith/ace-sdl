#include "res/sprite_def.h"

#include <string>

#include "core/byte_reader.h"
#include "core/value.h"
#include "res/resfile.h"

namespace tg {

Result<SpriteDef> parse_sprite_def(const ResFile& f, uint16_t index) {
  const std::string where = "sprite def " + std::to_string(index) + ": ";
  if (index >= f.index().size() || f.index()[index].type != 18)
    return Error{where + "not a type-18 resource"};
  auto s = f.blob_slice(index);
  if (!s) return s.error();
  ByteReader r(s.value().first, s.value().second);

  uint16_t count = 0, level = 0;
  uint8_t rect_pick = 0, pick_mode = 0, scrollable = 0;
  if (!r.u16(4, count) || !r.u16(0x0E, level) || !r.u8(0x11, rect_pick) ||
      !r.u8(0x15, pick_mode) || !r.u8(0x16, scrollable) || !r.has(0x18, 2 * size_t(count)))
    return Error{where + "truncated"};

  const Value lv = decode_value(level);
  if (lv.kind == ValueKind::Local) return Error{where + "local-variable level unsupported"};
  int16_t level_value = int16_t(lv.v);
  int32_t level_var = -1;
  if (lv.kind == ValueKind::Global) {
    level_var = lv.v;
    level_value = 0;
    const auto& init = f.key_data(3);  // {u16 var, i16 value} pairs
    ByteReader ir(init.data(), init.size());
    for (size_t p = 0; p + 4 <= init.size(); p += 4) {
      uint16_t var;
      int16_t val;
      ir.u16(p, var);
      ir.i16(p + 2, val);
      if (var == lv.v) level_value = val;
    }
  }

  SpriteDef d;
  d.own_index = index;
  d.level = level_value;
  d.level_var = level_var;
  d.rect_pick = rect_pick != 0;
  d.pick_mode = pick_mode;
  d.scrollable = scrollable != 0;
  for (size_t i = 0; i < count; i++) {
    uint16_t ref;
    r.u16(0x18 + 2 * i, ref);
    const uint16_t idx = ref_to_index(ref);
    if (idx >= f.index().size())
      return Error{where + "owned ref " + std::to_string(i) + " out of range"};
    d.owned.push_back(idx);
    const uint16_t t = f.index()[idx].type;
    if (t == 1 || t == 13 || t == 19) d.cels.push_back({idx, t == 19});
  }
  return Result<SpriteDef>::ok(std::move(d));
}

}  // namespace tg
