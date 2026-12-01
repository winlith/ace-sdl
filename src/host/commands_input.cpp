#include "host/commands_input.h"

#include <algorithm>
#include <vector>

#include "core/span.h"
#include "host/runtime.h"
#include "vm/cmd.h"
#include "vm/vm.h"

namespace tg {

namespace {

// A script reference re-encoded now, so it no longer follows the variable it came from.
uint16_t encoded(const DataSegment& ds, uint16_t word) {
  return word ? constant_word(ds.value(word)) : uint16_t(0);
}

// RTKEY: +6 is the Ctrl slot and +7
// the Shift slot (as RTKEY's argument order says), and +8 enables, +9 disables.
void set_key(KeySlots& k, CmdView c) {
  if (c.b(8)) {
    k.disabled = false;
    return;
  }
  if (c.b(9)) {
    k.disabled = true;
    return;
  }
  uint16_t& slot = c.b(6) ? k.ctrl : c.b(7) ? k.shift : c.b(10) ? k.up : k.normal;
  slot = c.w(4);
  k.disabled = false;
}

void onkey(Registries& reg, const DataSegment& ds, CmdView c) {
  const uint16_t vk = uint16_t(ds.value(c.w(2)));
  if (vk >= reg.keys.size()) return;
  if (vk != 0) {
    set_key(reg.keys[vk], c);
    return;
  }
  for (KeySlots& k : reg.keys) set_key(k, c);
}

// Like the original it appends first, so enabling or disabling a rectangle it does
// not know leaves an empty entry. A list that cannot grow ignores the command.
void hotspot_rect(Registries& reg, const DataSegment& ds, CmdView c) {
  std::vector<ClickRect>& rects = reg.click_rects;
  const int16_t l = ds.value(c.w(6)), t = ds.value(c.w(8));
  const int16_t r = ds.value(c.w(10)), b = ds.value(c.w(12));
  auto it = std::find_if(rects.begin(), rects.end(), [&](const ClickRect& e) {
    return e.l == l && e.t == t && e.r == r && e.b == b;
  });
  if (it == rects.end()) {
    if (rects.size() >= Registries::kMaxClickRects) return;
    it = rects.insert(rects.end(), ClickRect{});
  }
  if (c.b(18)) {
    it->disabled = true;
  } else if (c.b(17)) {
    it->disabled = false;
  } else if (c.w(4) == 0) {
    rects.erase(it);
  } else {
    *it = ClickRect{l, t, r, b, constant_word(ds.value(c.w(4))), encoded(ds, c.w(14)), false};
  }
}

// The sprite half of HOTSPOT. The param is stored whatever the flags say.
void hotspot_sprite(Runtime& rt, const DataSegment& ds, CmdView c) {
  SpriteHotspot* h = rt.slots().hotspot(uint16_t(ds.value(c.w(2))));
  if (!h) return;
  h->param = encoded(ds, c.w(14));
  h->disabled = c.b(18) != 0;
  if (!c.b(18) && !c.b(17)) h->click = c.w(4);
}

// HOTSPOT on every sprite.
void hotspot_all(Runtime& rt, CmdView c) {
  Registries& reg = rt.registries();
  if (c.b(17) || c.b(18)) {
    const bool disabled = !c.b(17);
    for (ClickRect& e : reg.click_rects) e.disabled = disabled;
    rt.slots().for_each_hotspot([&](SpriteHotspot& h) { h.disabled = disabled; });
    return;
  }
  const uint16_t script = c.w(4);
  if (script == 0) {
    reg.click_rects.clear();
  } else {
    for (ClickRect& e : reg.click_rects) {
      e.script = script;
      e.disabled = false;
    }
  }
  rt.slots().for_each_hotspot([&](SpriteHotspot& h) { h.click = script; });  // disabled stays
}

void hotspot(Runtime& rt, const DataSegment& ds, CmdView c) {
  if (c.b(16))
    hotspot_all(rt, c);
  else if (c.w(2) == 0)
    hotspot_rect(rt.registries(), ds, c);
  else
    hotspot_sprite(rt, ds, c);
}

// The dragged sprite is matched by operand word, so a variable operand misses it.
void sprcursor(Runtime& rt, const DataSegment& ds, CmdView c) {
  SpriteHotspot* h = rt.slots().hotspot(uint16_t(ds.value(c.w(2))));
  if (!h) return;
  h->drag_start = c.w(4);
  h->drop = c.w(6);
  h->draggable = c.b(8) == 0;
  if (c.w(2) == rt.drag_word() && c.b(8)) rt.drop_at_cursor();
}

// The entry a BROWSE command names: by sprite if it has one, else by rectangle (of any entry).
std::vector<BrowseEntry>::iterator find_browse(std::vector<BrowseEntry>& list, const BrowseEntry& e) {
  return std::find_if(list.begin(), list.end(), [&](const BrowseEntry& o) {
    if (e.sprite != 0) return o.sprite == e.sprite;
    return o.l == e.l && o.t == e.t && o.r == e.r && o.b == e.b;
  });
}

// BROWSE.
void browse(Runtime& rt, const DataSegment& ds, CmdView c) {
  Registries& reg = rt.registries();
  if (c.b(20)) {
    reg.browse.clear();
    reg.browse_current = 0;
    return;
  }
  BrowseEntry e;
  e.l = ds.value(c.w(2));
  e.t = ds.value(c.w(4));
  e.r = ds.value(c.w(6));
  e.b = ds.value(c.w(8));
  e.sprite = encoded(ds, c.w(18));
  auto it = find_browse(reg.browse, e);

  if (c.w(10) == 0) {
    if (it == reg.browse.end()) return;
    const uint16_t i = uint16_t(it - reg.browse.begin());
    reg.browse.erase(it);
    if (reg.browse_current == i + 1)
      reg.browse_current = 0;
    else if (reg.browse_current > i + 1)
      reg.browse_current--;
    return;
  }

  if (it == reg.browse.end()) {
    if (reg.browse.size() >= Registries::kMaxBrowse) return;
    it = reg.browse.insert(reg.browse.end(), BrowseEntry{});
  }
  e.enter = encoded(ds, c.w(10));
  e.enter_param = encoded(ds, c.w(12));
  e.leave = encoded(ds, c.w(14));
  e.leave_param = encoded(ds, c.w(16));
  *it = e;
  rt.update_browse_at_cursor();
}

int16_t arg(Span<int16_t> a, size_t i) { return i < a.size() ? a[i] : int16_t(0); }

void install_commands(Vm& vm, Runtime& rt) {
  Runtime* p = &rt;
  vm.set_handler(0x04, [p](Vm& v, CmdView c) {
    hotspot(*p, v.ds(), c);
    return int32_t(c.len);
  });
  vm.set_handler(0x07, [p](Vm& v, CmdView c) {
    sprcursor(*p, v.ds(), c);
    return int32_t(c.len);
  });
  vm.set_handler(0x0C, [p](Vm& v, CmdView c) {
    onkey(p->registries(), v.ds(), c);
    return int32_t(c.len);
  });
  vm.set_handler(0x1F, [p](Vm&, CmdView c) {  // CURSORMODE
    p->set_cursor_id(c.b(2));
    return int32_t(c.len);
  });
  vm.set_handler(0x2F, [p](Vm& v, CmdView c) {  // GETKEY
    DataSegment& ds = v.ds();
    ds.set_word(ds.ref_addr(c.w(2)), p->key_held(ds.value(c.w(4))) ? 1 : 0);
    return int32_t(c.len);
  });
  vm.set_handler(0x3D, [p](Vm& v, CmdView c) {
    browse(*p, v.ds(), c);
    return int32_t(c.len);
  });
  vm.set_handler(0x40, [p](Vm& v, CmdView c) {  // SETINPUTFILTER
    p->registries().input_filter = encoded(v.ds(), c.w(2));
    return int32_t(c.len);
  });
  vm.set_handler(0x49, [p](Vm& v, CmdView c) {  // SETCURSORPOS
    p->set_cursor_pos(v.ds().value(c.w(2)), v.ds().value(c.w(4)));
    return int32_t(c.len);
  });
}

// Unused in the data, but one-liners. The other input built-ins (0x0C, 0xC4, 0xC9, 0xE7..0xEC)
// build whole command records and stay unsupported.
void install_builtins(Vm& vm, Runtime& rt) {
  Runtime* p = &rt;
  vm.set_builtin(0x1F, [p](Vm&, Span<int16_t> a) -> int16_t {
    p->set_cursor_id(arg(a, 0));
    return 0x1F;
  });
  vm.set_builtin(0x2F, [p](Vm&, Span<int16_t> a) -> int16_t { return p->key_held(arg(a, 0)) ? 1 : 0; });
  vm.set_builtin(0x5F, [p](Vm&, Span<int16_t> a) -> int16_t {
    const uint16_t res = uint16_t(arg(a, 0));
    if (p->slots().type(res) != 18 || !p->slots().loaded(res)) return 0;
    p->start_drag(constant_word(int16_t(res)));
    return 1;
  });
  vm.set_builtin(0xDF, [p](Vm& v, Span<int16_t> a) -> int16_t {  // decodes its argument once more
    p->registries().input_filter = encoded(v.ds(), uint16_t(arg(a, 0)));
    return 0xDF;
  });
}

}  // namespace

void install_input_commands(Vm& vm, Runtime& rt) {
  install_commands(vm, rt);
  install_builtins(vm, rt);
}

}  // namespace tg
