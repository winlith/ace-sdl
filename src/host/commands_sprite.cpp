#include "host/commands_sprite.h"

#include <algorithm>
#include <cstddef>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "core/span.h"
#include "host/slots.h"
#include "res/bitmap.h"
#include "services/text.h"
#include "sprite/queue.h"
#include "sprite/sprite_state.h"
#include "sprite/world.h"
#include "vm/strings.h"
#include "vm/vm.h"

namespace tg {

namespace {

constexpr uint16_t kSpriteVar = (0x3A4C - DataSegment::kGlobalsBase) / 2;  // the message's sprite
constexpr uint16_t kLowMemVar = 5002;
constexpr size_t kPaletteBytes = 0x3B0;  // 236 entries at 10..245
constexpr size_t kMaxShownCels = 10;     // GETCELS output fields

enum : uint16_t {
  kMsgCelChange = 0x13,
  kMsgNotify = 0x14,
  kMsgCommand = 0x15,
  kMsgCall = 0x16,
};

struct Ctx {
  ResourceSlots& slots;
  World& world;
  Clock& clock;
  SpriteCommandHooks hooks;

  uint32_t now() const { return clock.now ? clock.now() : 0; }

  void svc(const char* name, std::initializer_list<int> args) const {
    if (!hooks.trace) return;
    std::string line = std::string("svc ") + name;
    for (int a : args) line += ' ' + std::to_string(a);
    hooks.trace(line);
  }

  // Fatal 0x6C when the resource has another type.
  bool check_type(Vm& vm, uint16_t res, uint16_t type) const {
    const uint16_t t = slots.type(res);
    if (t == type) return true;
    vm.fatal(0x6C, "resource " + std::to_string(res) + " has type " + std::to_string(t) +
                       ", expected " + std::to_string(type));
    return false;
  }
  // Whether the resource is loaded with this type.
  bool is_loaded(Vm& vm, uint16_t res, uint16_t type) const {
    return check_type(vm, res, type) && slots.loaded(res);
  }
  // A type mismatch is fatal 0x6C (the VM is aborted); a failed load only returns
  // false and the caller decides (the original returns 0 and each command handler either stops
  // the script silently or carries on).
  bool ensure(Vm& vm, uint16_t res, uint16_t type) const {
    return check_type(vm, res, type) && load(vm, res);
  }
  bool load(Vm& vm, uint16_t res) const {
    if (slots.type(res) == 0) {  // no such resource: the original's type check fails (0x6C)
      vm.fatal(0x6C, "no such resource " + std::to_string(res));
      return false;
    }
    Status st = slots.load(res, now());
    if (!st) svc("load_failed", {res});
    return st.ok();
  }
  Sprite* loaded_sprite(Vm& vm, uint16_t res) const {
    return is_loaded(vm, res, 18) ? slots.sprite(res) : nullptr;
  }
};

uint16_t res_of(Vm& vm, uint16_t operand) { return uint16_t(vm.ds().value(operand)); }

void set_ref(Vm& vm, uint16_t ref, int v) { vm.ds().set_word(vm.ds().ref_addr(ref), int16_t(v)); }

// Sets a sprite's queue. Operands are raw: a zero word means "none".
bool set_queue_cmd(Ctx& x, Vm& vm, uint16_t sprite_op, uint16_t queue_op, bool hide_first) {
  const uint16_t res = res_of(vm, sprite_op);
  if (queue_op == 0 && !x.is_loaded(vm, res, 18)) return !vm.aborted();
  if (!x.ensure(vm, res, 18)) return false;
  Sprite* s = x.slots.sprite(res);
  if (hide_first) hide(*s);
  if (queue_op == 0) {
    empty_queue(*s);
    return true;
  }
  const uint16_t queue = res_of(vm, queue_op);
  if (!x.ensure(vm, queue, 16)) return false;
  uint16_t type;
  const std::vector<uint8_t>* q = x.slots.code(queue, type);
  set_queue(x.world, *s, q->data(), q->size(), x.now());
  return true;
}

// The record's "keep" byte (+10) is really an unload flag: the original hides `from` when
// it is 0 and destroys it otherwise (251 of the 267 uses in the data set it).
void transfer_cmd(Ctx& x, Vm& vm, CmdView c) {
  const uint16_t from = res_of(vm, c.w(2)), to = res_of(vm, c.w(4));
  const bool unload_from = c.b(10) != 0;
  if (!x.check_type(vm, from, 18) || !x.check_type(vm, to, 18)) return;
  if (!x.slots.sprite(from)) return;
  if (from != to) {
    Status st = x.slots.transfer(from, to, !unload_from, x.now());
    if (!st) {  // the load failed: the transfer returns 0 and the (void) command goes on
      x.svc("load_failed", {to});
      return;
    }
    if (unload_from) x.slots.unload(from);
  }
  if (!set_queue_cmd(x, vm, c.w(4), c.w(6), c.b(11) != 0)) return;
  if (c.w(8) != 0) vm.run(res_of(vm, c.w(8)));
}

// Operand word 0 = every sprite.
void comp_cmd(Ctx& x, Vm& vm, CmdView c) {
  if (x.world.tile_map()) {  // the original's tile buffer is not a DIB the sprites merge into: not ported
    x.svc("comptobackground_tile", {});
    return;
  }
  const bool keep = c.b(4) != 0;
  if (c.w(2) != 0) {
    if (Sprite* s = x.slots.sprite(res_of(vm, c.w(2)))) comp_to_background(x.world, *s, keep);
    return;
  }
  for (const auto& s : x.world.sprites()) comp_to_background(x.world, *s, keep);
}

// Recomputing the view rects zeroes the scroll.
void reset_scroll(World& w) { w.scroll_x = w.scroll_y = 0; }

// SPRITESETCLIPBOX: the box is inclusive.
void set_clip_box(World& w, int l, int t, int r, int b) {
  if (l < r)
    w.clip_box = t < b ? Rect{l, t, r + 1, b + 1} : Rect{l, t, r, b};
  else
    w.clip_box.reset();
  reset_scroll(w);
}

// No background, fill colour 0.
void clear_background(Ctx& x) {
  x.slots.clear_background();
  x.world.fill_index = 0;
  reset_scroll(x.world);
}

// `res_alt` replaces `res` in low-memory mode.
bool bitmap_background(Ctx& x, Vm& vm, CmdView c) {
  uint16_t res = res_of(vm, c.w(4));
  if (vm.ds().get(kLowMemVar) != 0 && c.w(6) != 0) res = res_of(vm, c.w(6));
  if (x.slots.type(res) != 13 && !x.check_type(vm, res, 1)) return false;
  Status st = x.slots.set_background(res);
  if (!st) {  // setting the background is void: nothing changes, the script goes on
    x.svc("load_failed", {res});
    return false;
  }
  x.world.fill_index = 0;
  reset_scroll(x.world);
  return true;
}

// The background command and setting the background.
int32_t background_cmd(Ctx& x, Vm& vm, CmdView c) {
  const uint16_t mode = c.w(2);
  if (c.w(10) != 0) x.svc("background_fx", {c.w(10)});  // transition effect
  bool tile = mode == 3;
  if (mode == 0) {
    if (x.slots.type(res_of(vm, c.w(4))) == 1) {
      bitmap_background(x, vm, c);
      return vm.aborted() ? 0 : int32_t(c.len);  // only a type mismatch stops the script
    }
    tile = true;
  }
  if (tile) {  // loading the map as type 20, then the map's conversion
    const uint16_t res = res_of(vm, c.w(4));
    if (!x.check_type(vm, res, 20)) return 0;
    const auto tb = x.slots.set_tile_background(res);
    if (tb.status) {  // only a loaded map replaces the background
      x.world.fill_index = 0;
      reset_scroll(x.world);
      x.svc("background_tile", {res});
    } else if (x.hooks.trace) {  // the load failed: the original returns, nothing changes
      x.hooks.trace(tb.unsupported_mode
                        ? "svc background_tile_mode " + std::to_string(*tb.unsupported_mode)  // iso: not ported
                        : "svc background_tile_failed " + std::to_string(res) + ": " +
                              tb.status.error().message);
    }
    return int32_t(c.len);
  }
  if (mode == 1) {  // a palette display fills instead of building a DIB
    x.slots.clear_background();
    x.world.fill_index = uint8_t(c.w(8));
    reset_scroll(x.world);
  } else if (mode == 2) {  // "no fill": the renderer has no stale buffer, the fill stays
    x.slots.clear_background();
    reset_scroll(x.world);
  } else {
    clear_background(x);
  }
  return int32_t(c.len);
}

// The sprite message procedure.
void message_proc(Ctx& x, Vm& vm, Sprite& s, const uint8_t* rec, size_t len) {
  if (vm.aborted() || len < 2) return;
  const CmdView m{rec, len};
  const uint16_t id = s.id;
  vm.ds().set(kSpriteVar, int16_t(id));
  switch (m.op()) {
    case kMsgCelChange:
      x.slots.release_borrowed(id);
      break;
    case kMsgNotify:
      if (x.hooks.post_link) x.hooks.post_link(id);
      break;
    case kMsgCommand:
      if (len > 4) {
        std::vector<uint8_t> cmd(rec + 4, rec + len);  // RANDOMRUN writes into its record
        vm.exec_one(id, cmd.data(), cmd.size());
      }
      break;
    case kMsgCall: {  // frame byte 0, the callee shares the current frame
      if (len < 6) break;
      const size_t n = std::min<size_t>(m.w(4), (len - 6) / 2);
      std::vector<int16_t> args;
      for (size_t i = 0; i < n; i++) args.push_back(vm.ds().value(m.w(6 + 2 * i)));
      vm.run(res_of(vm, m.w(2)), Span<const int16_t>(args));
      break;
    }
    default:
      break;
  }
}

int16_t arg(Span<int16_t> a, size_t i) { return i < a.size() ? a[i] : int16_t(0); }

void install_resource_commands(Vm& vm, const std::shared_ptr<Ctx>& p) {
  vm.set_handler(0x02, [p](Vm& v, CmdView c) -> int32_t {
    return p->load(v, res_of(v, c.w(2))) ? int32_t(c.len) : 0;
  });
  vm.set_handler(0x03, [p](Vm& v, CmdView c) -> int32_t {
    p->slots.unload(res_of(v, c.w(2)));
    return int32_t(c.len);
  });
  vm.set_handler(0x06, [p](Vm& v, CmdView c) { return background_cmd(*p, v, c); });
  vm.set_handler(0x20, [p](Vm& v, CmdView c) -> int32_t {
    if (!p->slots.loaded(res_of(v, c.w(2)))) return int32_t(c.len);
    if (c.w(4) == 0) return 0;  // STOP
    v.run(res_of(v, c.w(4)));
    return int32_t(c.len);
  });
  vm.set_handler(0x60, [p](Vm& v, CmdView c) -> int32_t {
    const uint16_t res = res_of(v, c.w(2));
    if (!p->ensure(v, res, 15)) return v.aborted() ? 0 : int32_t(c.len);  // void: a failed load goes on
    uint16_t type;
    const std::vector<uint8_t>* d = p->slots.code(res, type);
    p->world.palette.load_entries(d->data(), std::min(d->size(), kPaletteBytes), 10);
    return int32_t(c.len);
  });
  vm.set_builtin(0x65, [p](Vm& v, Span<int16_t> a) -> int16_t {
    auto copy = p->slots.copy(uint16_t(arg(a, 0)));
    if (!copy) return 0;
    p->load(v, copy.value());  // the original ignores the result and returns the copy
    return int16_t(copy.value());
  });
  vm.set_builtin(0x66, [p](Vm&, Span<int16_t> a) -> int16_t {
    const uint16_t res = uint16_t(arg(a, 0));
    const uint16_t type = p->slots.type(res);
    if (type != 18 && type != 10) return 0;
    p->slots.unload(res);
    p->slots.remove_copy(res);
    return p->slots.type(res) == 0 ? 1 : 0;
  });
}

void install_sprite_state_commands(Vm& vm, const std::shared_ptr<Ctx>& p) {
  vm.set_handler(0x05, [p](Vm& v, CmdView c) -> int32_t {
    return set_queue_cmd(*p, v, c.w(2), c.w(4), c.b(6) != 0) ? int32_t(c.len) : 0;
  });
  vm.set_handler(0x1A, [p](Vm& v, CmdView c) -> int32_t {
    // The queue load failing stops the script.
    if (p->slots.sprite(res_of(v, c.w(2))) && !set_queue_cmd(*p, v, c.w(2), c.w(4), false)) return 0;
    return int32_t(c.len);
  });
  vm.set_handler(0x18, [p](Vm& v, CmdView c) -> int32_t {
    transfer_cmd(*p, v, c);
    return int32_t(c.len);
  });
  vm.set_handler(0x19, [p](Vm& v, CmdView c) -> int32_t {
    if (Sprite* s = p->slots.sprite(res_of(v, c.w(2)))) s->break_loops = (c.b(4) & 1) != 0;
    return int32_t(c.len);
  });
  vm.set_handler(0x1C, [p](Vm& v, CmdView c) -> int32_t {
    if (Sprite* s = p->loaded_sprite(v, res_of(v, c.w(2)))) p->world.set_level(s, v.ds().value(c.w(4)));
    return int32_t(c.len);
  });
  vm.set_handler(0x24, [p](Vm& v, CmdView c) -> int32_t {  // SPRITEOFFSET
    if (Sprite* s = p->loaded_sprite(v, res_of(v, c.w(2)))) {
      const int dx = v.ds().value(c.w(4)), dy = v.ds().value(c.w(6));
      set_position(*s, dx, dy, true);
      offset_path(*s, dx, dy, false);
    }
    return int32_t(c.len);
  });
  vm.set_handler(0x28, [p](Vm& v, CmdView c) -> int32_t {
    const uint16_t res = res_of(v, c.w(2));
    if (!p->check_type(v, res, 18)) return int32_t(c.len);
    const Sprite* s = p->slots.sprite(res);
    set_ref(v, c.w(4), s ? s->x : 0);
    set_ref(v, c.w(6), s ? s->y : 0);
    return int32_t(c.len);
  });
  vm.set_handler(0x37, [p](Vm& v, CmdView c) -> int32_t {
    const uint16_t res = res_of(v, c.w(2));
    if (!p->check_type(v, res, 18)) return int32_t(c.len);
    if (const Sprite* s = p->slots.sprite(res)) {
      const Rect b = compute_bounds(*s);  // scroll excluded, as SPRITEGETBOUNDS reports them
      set_ref(v, c.w(4), b.left);
      set_ref(v, c.w(6), b.top);
      set_ref(v, c.w(8), b.right);
      set_ref(v, c.w(10), b.bottom);
    }
    return int32_t(c.len);
  });
  vm.set_handler(0x3F, [p](Vm& v, CmdView c) -> int32_t {
    const uint16_t res = res_of(v, c.w(2));
    if (!p->ensure(v, res, 18)) return 0;
    set_position(*p->slots.sprite(res), v.ds().value(c.w(4)), v.ds().value(c.w(6)));
    return int32_t(c.len);
  });
  vm.set_handler(0x44, [p](Vm& v, CmdView c) -> int32_t {
    const Sprite* s = p->slots.sprite(res_of(v, c.w(4)));
    set_ref(v, c.w(2), s && s->visible ? 1 : 0);
    return int32_t(c.len);
  });
  vm.set_handler(0x47, [p](Vm& v, CmdView c) -> int32_t {
    comp_cmd(*p, v, c);
    return int32_t(c.len);
  });
  vm.set_handler(0x4B, [p](Vm& v, CmdView c) -> int32_t {
    const uint16_t res = res_of(v, c.w(2));
    if (!p->check_type(v, res, 18)) return int32_t(c.len);
    v.ds().set_word(DataSegment::global_addr(c.w(4)), 0);  // always global in the original
    if (const Sprite* s = p->loaded_sprite(v, res)) {
      const std::vector<uint16_t> ids = p->slots.shown_cels(*s);
      for (size_t i = 0; i < std::min(ids.size(), kMaxShownCels); i++)
        if (const uint16_t ref = c.w(4 + 2 * i)) set_ref(v, ref, ids[i]);
    }
    return int32_t(c.len);
  });
  vm.set_handler(0x2A, [p](Vm& v, CmdView c) -> int32_t {
    auto o = [&](size_t off) { return int(v.ds().value(c.w(off))); };
    set_clip_box(p->world, o(2), o(4), o(6), o(8));
    return int32_t(c.len);
  });
}

void install_text_commands(Vm& vm, const std::shared_ptr<Ctx>& p) {
  vm.set_handler(0x29, [p](Vm& v, CmdView c) -> int32_t {
    const uint16_t res = res_of(v, c.w(2));
    if (!p->ensure(v, res, 19)) return 0;
    SceneStrings& strings = p->slots.texts().strings();
    if (!strings.valid(c.w(4))) return 0;
    std::string s = win_sprintf(strings.get(c.w(4)), {FmtArg{false, v.ds().value(c.w(6)), {}}});
    if (s.size() > SceneStrings::kMaxChars) s.resize(SceneStrings::kMaxChars);
    p->slots.texts().set_text(res, std::move(s));  // re-renders
    return int32_t(c.len);
  });
  // Writes the text object's colour word (+4) and re-renders.
  vm.set_handler(0x5E, [p](Vm& v, CmdView c) -> int32_t {
    const uint16_t res = res_of(v, c.w(2));
    if (p->ensure(v, res, 19)) p->slots.texts().set_colour(res, c.w(4));
    return int32_t(c.len);
  });
  // The field being edited ends as with Enter, then the queued
  // WM_CHARs are dropped and the new one starts and is rendered.
  vm.set_handler(0x36, [p](Vm& v, CmdView c) -> int32_t {
    uint16_t res = 0;
    if (c.w(2) != 0) {
      res = res_of(v, c.w(2));
      if (!p->ensure(v, res, 19)) return 0;
    }
    p->svc("textfocus", {res, c.w(4), c.w(6), c.w(8), c.w(10)});
    TextObjects& texts = p->slots.texts();
    if (texts.focus() != 0) {
      const EntryEnd end = texts.end_entry(false);
      if (end.script != 0 && p->hooks.post_raw) p->hooks.post_raw(end.script, end.a1, 0);
      if (v.aborted()) return 0;
    }
    if (res == 0) return int32_t(c.len);
    if (p->hooks.drop_chars) p->hooks.drop_chars();
    TextEntry e;
    e.result = c.w(4);
    e.script = c.w(6);
    e.unused = c.w(8);
    e.limit = c.b(10);
    e.digits = c.b(11) != 0;
    if (!texts.begin_entry(res, e)) return 0;
    return int32_t(c.len);
  });
}

void install_sprite_builtins(Vm& vm, const std::shared_ptr<Ctx>& p) {
  // Built-ins that write no result leave their id in the stack slot (see builtins_core.cpp).
  vm.set_builtin(0x44, [p](Vm& v, Span<int16_t> a) -> int16_t {
    const Sprite* s = p->loaded_sprite(v, uint16_t(arg(a, 0)));
    return s && s->visible ? 1 : 0;
  });
  auto message = [p](uint16_t id, bool send) {
    return [p, id, send](Vm& v, Span<int16_t> a) -> int16_t {
      const uint16_t res = uint16_t(arg(a, 0));
      if (a.size() < 2 || !p->ensure(v, res, 18)) return int16_t(id);
      Span<const int16_t> msg(a.data() + 1, a.size() - 1);
      Sprite* s = p->slots.sprite(res);
      World::Hold hold(p->world);
      if (send)
        send_message(p->world, *s, msg, p->now());
      else
        post_message(p->world, *s, msg, p->now());
      return int16_t(id);
    };
  };
  vm.set_builtin(0x5A, message(0x5A, true));
  vm.set_builtin(0x5B, message(0x5B, false));
  vm.set_builtin(0x6C, [p](Vm& v, Span<int16_t> a) -> int16_t {
    const bool on = arg(a, 1) != 0;
    if (arg(a, 0) == 0) {
      for (const auto& s : p->world.sprites()) pause(*s, on, p->now());
      p->slots.pause_movies(on, p->now());
    } else if (Sprite* s = p->loaded_sprite(v, uint16_t(arg(a, 0)))) {
      pause(*s, on, p->now());
      p->slots.pause_movies(on, p->now());
    }
    return 0x6C;
  });
  vm.set_builtin(0x83, [p](Vm& v, Span<int16_t> a) -> int16_t {
    const Sprite* s = p->loaded_sprite(v, uint16_t(arg(a, 0)));
    return s ? s->extra_id : int16_t(0x83);
  });
  vm.set_builtin(0x84, [p](Vm& v, Span<int16_t> a) -> int16_t {
    if (Sprite* s = p->loaded_sprite(v, uint16_t(arg(a, 0)))) s->extra_id = arg(a, 1);
    return 0x84;
  });
  vm.set_builtin(0x8A, [p](Vm& v, Span<int16_t> a) -> int16_t {
    const Sprite* s = p->loaded_sprite(v, uint16_t(arg(a, 0)));
    if (!s) return 0x8A;
    return p->world.is_picked(*s, arg(a, 1), arg(a, 2)) ? 1 : 0;
  });
  vm.set_builtin(0x91, [p](Vm&, Span<int16_t> a) -> int16_t {
    scroll_world(p->world, arg(a, 0) - p->world.scroll_x, arg(a, 1) - p->world.scroll_y);
    return 0x91;
  });
  vm.set_builtin(0x98, [p](Vm&, Span<int16_t> a) -> int16_t {
    scroll_world(p->world, arg(a, 0), arg(a, 1));
    return 0x98;
  });
  vm.set_builtin(0xA3, [p](Vm& v, Span<int16_t> a) -> int16_t {
    const uint16_t res = uint16_t(arg(a, 0));
    if (!p->ensure(v, res, 18)) return 0;
    return int16_t(p->slots.sprite(res)->cels.size());
  });
  vm.set_builtin(0xA5, [p](Vm&, Span<int16_t> a) -> int16_t {
    set_clip_box(p->world, arg(a, 0), arg(a, 1), arg(a, 2), arg(a, 3));
    return 0xA5;
  });
  vm.set_builtin(0xA6, [p](Vm&, Span<int16_t> a) -> int16_t {  // SPRITESETSCROLLBOX
    const int l = arg(a, 0), t = arg(a, 1), r = arg(a, 2), b = arg(a, 3);
    if (l < r && t < b)
      p->world.scroll_box = Rect{l, t, r + 1, b + 1};
    else
      p->world.scroll_box.reset();
    return 0xA6;
  });
  vm.set_builtin(0xA7, [p](Vm& v, Span<int16_t> a) -> int16_t {
    const Rect box = p->world.scroll_box.value_or(Rect{});
    const int out[] = {box.left, box.top, box.right, box.bottom};
    for (size_t i = 0; i < 4; i++) v.ds().set_word(uint16_t(arg(a, i)), int16_t(out[i]));
    return 0xA7;
  });
  vm.set_builtin(0xA8, [p](Vm& v, Span<int16_t> a) -> int16_t {
    v.ds().set_word(uint16_t(arg(a, 0)), int16_t(p->world.scroll_x));
    v.ds().set_word(uint16_t(arg(a, 1)), int16_t(p->world.scroll_y));
    return 0xA8;
  });
  vm.set_builtin(0xA9, [p](Vm& v, Span<int16_t> a) -> int16_t {  // SPRITESETSPRITECLIPBOX
    const uint16_t res = uint16_t(arg(a, 0));
    if (!p->ensure(v, res, 18)) return 0xA9;
    Sprite* s = p->slots.sprite(res);
    const int l = arg(a, 1), t = arg(a, 2), r = arg(a, 3), b = arg(a, 4);
    s->has_clip = l < r && t < b;
    s->clip = s->has_clip ? Rect{l, t, r, b} : Rect{};
    return 0xA9;
  });
  // dibmerge(dst, src, x, y); 0x7D defaults a missing x / y to 0.
  auto dibmerge = [p](Vm& v, Span<int16_t> a) -> int16_t {
    const uint16_t dst = uint16_t(arg(a, 0)), src = uint16_t(arg(a, 1));
    if (!p->ensure(v, dst, 1)) return 0;  // error 108 on another type
    const uint16_t t = p->slots.type(src);
    if (t != 1 && t != 19) return 0;  // RESGETTYPE only, no error
    if (!p->load(v, src)) return 0;
    return p->slots.dib_merge(dst, src, arg(a, 2), arg(a, 3)) ? 1 : 0;
  };
  vm.set_builtin(0x7D, dibmerge);
  vm.set_builtin(0xCE, dibmerge);
}

}  // namespace

void install_sprite_commands(Vm& vm, ResourceSlots& slots, World& world, Clock& clock,
                             SpriteCommandHooks hooks) {
  auto p = std::make_shared<Ctx>(Ctx{slots, world, clock, std::move(hooks)});
  install_resource_commands(vm, p);
  install_sprite_state_commands(vm, p);
  install_text_commands(vm, p);
  install_sprite_builtins(vm, p);

  Vm* v = &vm;
  world.set_var_table(&vm.ds());
  world.set_message_proc([p, v](Sprite& s, const uint8_t* rec, size_t len) {
    message_proc(*p, *v, s, rec, len);
  });
  world.on_cel_change = [p, v](Sprite& s) {
    const uint8_t rec[] = {kMsgCelChange, 0};
    message_proc(*p, *v, s, rec, sizeof rec);
  };
  world.on_comp_to_background = [p](Sprite& s) { p->slots.stamp(s); };
  world.on_comp_tile_map = [p] { p->svc("comptobackground_tile", {}); };
}

}  // namespace tg
