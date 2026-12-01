#include "host/commands_runtime.h"

#include <cstring>
#include <string>

#include "core/span.h"
#include "host/runtime.h"
#include "vm/cmd.h"
#include "vm/vm.h"

namespace tg {

namespace {

constexpr size_t kNameBytes = 16;
constexpr uint16_t kTypeSprite = 18;

int16_t arg(Span<int16_t> a, size_t i) { return i < a.size() ? a[i] : int16_t(0); }

// constant_word() with 0 kept as "none", for script references.
uint16_t script_word(int16_t v) { return v ? constant_word(v) : uint16_t(0); }

std::string scene_name(CmdView c) {
  const size_t avail = c.len > 2 ? c.len - 2 : 0;
  const size_t max = avail < kNameBytes ? avail : kNameBytes;
  const void* nul = std::memchr(c.p + 2, 0, max);
  const size_t n = nul ? size_t(static_cast<const uint8_t*>(nul) - (c.p + 2)) : max;
  return std::string(reinterpret_cast<const char*>(c.p + 2), n);
}

bool is_sprite(Runtime& rt, Vm& vm, uint16_t word) {
  const uint16_t res = uint16_t(vm.ds().value(word));
  const uint16_t type = rt.slots().type(res);
  if (type == kTypeSprite) return true;
  vm.fatal(0x6C, "resource " + std::to_string(res) + " has type " + std::to_string(type) +
                     ", expected 18");
  return false;
}

// The original ignores the result: a list that cannot grow does not stop the script.
void contact(Runtime& rt, Vm& vm, CmdView c) {
  Registries& reg = rt.registries();
  if (c.b(13)) {
    reg.contacts.clear();
    return;
  }
  if (!is_sprite(rt, vm, c.w(2)) || !is_sprite(rt, vm, c.w(4))) return;
  DataSegment& ds = vm.ds();
  Contact e;
  e.a = constant_word(ds.value(c.w(2)));
  e.b = constant_word(ds.value(c.w(4)));
  const int16_t script = c.w(6) ? ds.value(c.w(6)) : int16_t(0);
  if (script == 0) {
    reg.contacts.remove(e.a, e.b);
    return;
  }
  e.script = constant_word(script);
  e.a1 = c.w(8) ? constant_word(ds.value(c.w(8))) : uint16_t(0);
  e.a2 = c.w(10) ? constant_word(ds.value(c.w(10))) : uint16_t(0);
  e.keep = c.b(12) != 0;
  e.hidden_a = c.b(14);
  e.hidden_b = c.b(15);
  e.same_level = c.b(16);
  reg.contacts.set(e);
}

void install_commands(Vm& vm, Runtime& rt) {
  Runtime* p = &rt;
  // FADEIN/FADEOUT: +2 is a raw speed word, not an operand.
  vm.set_handler(0x0A, [p](Vm&, CmdView c) {
    p->fade_in(c.w(2));
    return int32_t(c.len);
  });
  vm.set_handler(0x0B, [p](Vm&, CmdView c) {
    p->fade_out(c.w(2));
    return int32_t(c.len);
  });
  vm.set_handler(0x0D, [p](Vm&, CmdView c) {  // EXIT
    p->request_exit();
    return int32_t(c.len);
  });
  vm.set_handler(0x12, [p](Vm&, CmdView c) {  // NEWSCENE
    p->request_scene(scene_name(c), c.b(18) != 0, c.b(19) != 0);
    return int32_t(c.len);
  });
  vm.set_handler(0x13, [p](Vm& v, CmdView c) {  // SETTIMER
    const uint32_t delay = c.b(10) ? uint32_t(uint16_t(v.ds().value(c.w(6))))
                                   : uint32_t(c.w(6)) | uint32_t(c.w(8)) << 16;
    if (!p->registries().timers.set(c.w(2), c.w(4), delay, c.b(11) != 0, p->now()))
      v.fatal(0x74, "out of timers");
    return int32_t(c.len);
  });
  vm.set_handler(0x14, [p](Vm&, CmdView c) {  // KILLTIMER
    TimerList& timers = p->registries().timers;
    if (c.b(4))
      timers.clear();
    else
      timers.kill(c.w(2));
    return int32_t(c.len);
  });
  vm.set_handler(0x15, [p](Vm&, CmdView c) {  // LINK
    p->link(c.w(2));
    return int32_t(c.len);
  });
  vm.set_handler(0x1D, [p](Vm&, CmdView c) {  // ONACTIVATE
    p->registries().on_activate = c.w(2);
    return int32_t(c.len);
  });
  vm.set_handler(0x1E, [p](Vm& v, CmdView c) {  // POST: all three decoded now
    const DataSegment& ds = v.ds();
    p->post_raw(constant_word(ds.value(c.w(2))), constant_word(ds.value(c.w(4))),
                constant_word(ds.value(c.w(6))));
    return int32_t(c.len);
  });
  vm.set_handler(0x21, [p](Vm& v, CmdView c) {  // CONTACT
    contact(*p, v, c);
    return int32_t(c.len);
  });
  vm.set_handler(0x77, [p](Vm&, CmdView c) {  // SETNEXTSCENE
    p->set_next_scene(scene_name(c));
    return int32_t(c.len);
  });
}

// Built-ins with no result leave their id in the result slot.
void install_builtins(Vm& vm, Runtime& rt) {
  Runtime* p = &rt;
  vm.set_builtin(0x0A, [p](Vm&, Span<int16_t> a) -> int16_t {  // fadein
    p->fade_in(uint16_t(arg(a, 0)));
    return 0x0A;
  });
  vm.set_builtin(0x0B, [p](Vm&, Span<int16_t> a) -> int16_t {  // fadeout
    p->fade_out(uint16_t(arg(a, 0)));
    return 0x0B;
  });
  vm.set_builtin(0x0D, [p](Vm&, Span<int16_t>) -> int16_t {  // exit: a NEWSCENE record with +0x12
    p->request_exit();
    return 0x0D;
  });
  vm.set_builtin(0x15, [p](Vm&, Span<int16_t> a) -> int16_t {  // link: the value is the word
    p->link(uint16_t(arg(a, 0)));
    return 0x15;
  });
  // newscene(name, destroy): a NEWSCENE record with the string as the name, +0x13 clear. The
  // original lstrcpy's the string into the 16-byte field; longer names are cut here.
  vm.set_builtin(0xAA, [p](Vm&, Span<int16_t> a) -> int16_t {
    std::string name = p->strings().get(uint16_t(arg(a, 0)));
    if (name.size() > kNameBytes) name.resize(kNameBytes);
    p->request_scene(name, uint8_t(arg(a, 1)) != 0, false);
    return 0xAA;
  });
  // back(destroy): the record gets a fixed name and +0x13 = 1, so it goes back to the
  // previous scene (or quits) and the name is never used.
  vm.set_builtin(0xAB, [p](Vm&, Span<int16_t> a) -> int16_t {
    p->request_scene("", uint8_t(arg(a, 0)) != 0, true);
    return 0xAB;
  });
  vm.set_builtin(0x69, [p](Vm& v, Span<int16_t> a) -> int16_t {  // sethotspotfilter
    uint16_t& slot = p->registries().hotspot_filter;
    const int16_t previous = v.ds().value(slot);
    slot = script_word(arg(a, 0));
    return previous;
  });
  vm.set_builtin(0x6D, [p](Vm&, Span<int16_t> a) -> int16_t {  // pausetimers
    p->registries().timers.set_paused(uint8_t(arg(a, 0)) != 0, p->now());
    return 0x6D;
  });
  vm.set_builtin(0x6F, [p](Vm& v, Span<int16_t> a) -> int16_t {  // setmousescript
    const int16_t previous = v.ds().value(p->registries().mouse_script);
    p->set_mouse_script(arg(a, 0));
    return previous;
  });
  vm.set_builtin(0x81, [p](Vm& v, Span<int16_t>) -> int16_t {  // getinputfilter
    return v.ds().value(p->registries().input_filter);
  });
  vm.set_builtin(0x8E, [p](Vm&, Span<int16_t> a) -> int16_t {  // set1288
    p->registries().activate_script = script_word(arg(a, 0));
    return arg(a, 0);  // the original does not pop, so its argument stays on top
  });
  vm.set_builtin(0x93, [p](Vm&, Span<int16_t> a) -> int16_t {  // setidle
    p->registries().idle.arm(script_word(arg(a, 0)), uint16_t(arg(a, 1) * 1000), p->now());
    return 0x93;
  });
  vm.set_builtin(0xAD, [p](Vm&, Span<int16_t> a) -> int16_t {  // post
    p->post_raw(constant_word(arg(a, 0)), constant_word(arg(a, 1)), constant_word(arg(a, 2)));
    return 0xAD;
  });
}

}  // namespace

void install_runtime_commands(Vm& vm, Runtime& rt) {
  install_commands(vm, rt);
  install_builtins(vm, rt);
}

}  // namespace tg
