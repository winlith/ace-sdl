#include "host/commands_sound.h"

#include <initializer_list>
#include <string>
#include <vector>

#include "core/span.h"
#include "core/value.h"
#include "host/registries.h"
#include "host/runtime.h"
#include "services/audio.h"
#include "vm/cmd.h"
#include "vm/vm.h"

namespace tg {

namespace {

constexpr uint16_t kTypeMidi = 4, kTypeWave = 9;

int16_t arg(Span<int16_t> a, size_t i) { return i < a.size() ? a[i] : int16_t(0); }

struct Sound {
  Runtime& rt;

  void svc(const char* name, std::initializer_list<int> args) const {
    std::string line = std::string("svc ") + name;
    for (int a : args) line += ' ' + std::to_string(a);
    rt.trace(line);
  }

  uint16_t res(Vm& vm, uint16_t operand) const { return uint16_t(vm.ds().value(operand)); }

  // The type check (fatal 0x6C), then the loader.
  bool ensure(Vm& vm, uint16_t index, uint16_t type) const {
    const uint16_t t = rt.slots().type(index);
    if (t != type) {
      vm.fatal(0x6C, "resource " + std::to_string(index) + " has type " + std::to_string(t) +
                         ", expected " + std::to_string(type));
      return false;
    }
    Status st = rt.slots().load(index, rt.now());  // a failed load is not an error: the caller decides
    if (!st) svc("load_failed", {index});
    return st.ok();
  }
  // Whether the resource is loaded with this type.
  bool is_loaded(Vm& vm, uint16_t index, uint16_t type) const {
    const uint16_t t = rt.slots().type(index);
    if (t != type) {
      vm.fatal(0x6C, "resource " + std::to_string(index) + " has type " + std::to_string(t) +
                         ", expected " + std::to_string(type));
      return false;
    }
    return rt.slots().loaded(index);
  }
  // The wave object: RESCREATEWAVEEVENT reads the 28-byte header. Absent = not created.
  Result<WaveInfo> wave(uint16_t index) const {
    auto head = rt.file().read_resource_prefix(index, kWaveHeaderSize);
    if (!head) return Result<WaveInfo>::fail(head.error().message);
    return parse_wave_header(head.value().data(), head.value().size());
  }
};

// The notify word at block +22 becomes value - 30001 (0 stays 0); the immediate
// posts carry the wave's operand word as it is in the record.
int32_t playwave(const Sound& s, Vm& vm, CmdView c) {
  uint8_t block[kPlayParamsSize] = {};
  for (size_t i = 0; i < kPlayParamsSize; i++) block[i] = c.b(4 + i);
  const int16_t notify = vm.ds().value(c.w(26));
  const uint16_t target = notify ? constant_word(notify) : uint16_t(0);
  PlayParams p = parse_play_params(block);
  p.target = target;

  const uint16_t operand = c.w(2);
  const uint16_t index = s.res(vm, operand);
  if (!s.ensure(vm, index, kTypeWave)) return 0;
  Result<WaveInfo> info = s.wave(index);
  if (!info) {  // no wave object
    s.svc("playwave-missing", {index});
    if (p.notify && notify != 0) s.rt.post_raw(target, operand, 0);
    return int32_t(c.len);
  }
  std::vector<uint8_t> bytes;  // the whole resource, only when the audio has to decode it
  if (s.rt.audio().needs_data(index)) {
    auto r = s.rt.file().read_resource(index);
    if (r) bytes = std::move(r.value());
  }
  s.rt.audio().play_wave(index, info.value(), p, s.rt.now(), Span<const uint8_t>(bytes));
  const uint16_t hook = s.rt.registries().wave_hook;
  if (hook != 0) s.rt.post_raw(hook, operand, 0);
  return int32_t(c.len);
}

// PLAYMIDI {i16 loops @4, u8 notify @6, u16 target @8}; a non-zero target word becomes
// value - 30001 even when the value is 0.
void playmidi(const Sound& s, Vm& vm, CmdView c) {
  const uint16_t index = s.res(vm, c.w(2));
  if (!s.ensure(vm, index, kTypeMidi)) return;
  MidiParams p;
  p.loops = c.s(4);
  p.notify = c.b(6) != 0;
  p.target = c.w(8) ? uint16_t(vm.ds().value(c.w(8)) - kConstantBias) : uint16_t(0);
  auto data = s.rt.file().read_resource(index);
  const uint32_t length = data ? midi_length_ms(data.value().data(), data.value().size()) : 0;
  s.rt.audio().play_midi(index, length, p, s.rt.now(),
                         data ? Span<const uint8_t>(data.value()) : Span<const uint8_t>());
}

void install_commands(Vm& vm, Sound s) {
  vm.set_handler(0x08, [s](Vm& v, CmdView c) { return playwave(s, v, c); });
  vm.set_handler(0x09, [s](Vm&, CmdView c) {  // PLAYCD
    s.svc("playcd", {c.b(2)});
    return int32_t(c.len);
  });
  vm.set_handler(0x0E, [s](Vm&, CmdView c) {  // STOPCD
    s.svc("stopcd", {});
    return int32_t(c.len);
  });
  vm.set_handler(0x0F, [s](Vm& v, CmdView c) {  // STOPWAVE: +4 u32 fade ms
    const uint32_t fade = uint32_t(c.w(4)) | uint32_t(c.w(6)) << 16;
    if (c.w(2) == 0) {
      s.rt.audio().stop_wave(0, s.rt.now(), fade);
    } else {
      const uint16_t index = s.res(v, c.w(2));
      if (s.is_loaded(v, index, kTypeWave)) s.rt.audio().stop_wave(index, s.rt.now(), fade);
    }
    return v.aborted() ? 0 : int32_t(c.len);
  });
  vm.set_handler(0x35, [s](Vm&, CmdView c) {  // MUTE: AUDIOMUTE(int8)
    s.svc("mute", {int8_t(c.b(2))});
    s.rt.audio().mute(int8_t(c.b(2)));
    return int32_t(c.len);
  });
  vm.set_handler(0x50, [s](Vm& v, CmdView c) {  // PLAYMIDI
    playmidi(s, v, c);
    return v.aborted() ? 0 : int32_t(c.len);
  });
  vm.set_handler(0x51, [s](Vm& v, CmdView c) {  // STOPMIDI: no load, no check
    s.rt.audio().stop_midi(c.w(2) ? s.res(v, c.w(2)) : uint16_t(0));
    return int32_t(c.len);
  });
  vm.set_handler(0x5C, [s](Vm& v, CmdView c) {  // SETMIDI
    const uint16_t index = s.res(v, c.w(2));
    if (!s.ensure(v, index, kTypeMidi)) return v.aborted() ? 0 : int32_t(c.len);  // void: goes on
    s.svc("setmidi",
          {index, c.b(4), c.b(5), c.w(6), c.w(8), v.ds().value(c.w(10)), v.ds().value(c.w(12))});
    return int32_t(c.len);
  });
  vm.set_handler(0x5D, [s](Vm&, CmdView c) {  // VOLUME
    s.svc("volume", {c.b(2), c.b(3)});
    s.rt.audio().volume_step(c.b(3), c.b(2) != 0);
    return int32_t(c.len);
  });
}

// Built-ins with no result leave their id in the result slot.
void install_builtins(Vm& vm, Sound s) {
  vm.set_builtin(0x70, [s](Vm&, Span<int16_t> a) -> int16_t {  // audiopause
    const bool on = arg(a, 0) != 0;
    s.svc("audiopause", {on});
    s.rt.audio().pause(on, s.rt.now());
    return 0x70;
  });
  vm.set_builtin(0x97, [s](Vm&, Span<int16_t> a) -> int16_t {  // not popped
    const int16_t v = arg(a, 0);
    s.rt.registries().wave_hook = v ? constant_word(v) : uint16_t(0);
    return v;
  });
  vm.set_builtin(0x99, [s](Vm&, Span<int16_t> a) -> int16_t {  // pausemidi
    const bool on = arg(a, 0) != 0;
    s.svc("pausemidi", {on});
    s.rt.audio().pause_midi(on, s.rt.now());
    return 0x99;
  });
  vm.set_builtin(0xA4, [s](Vm& v, Span<int16_t> a) -> int16_t {  // wavetime
    const uint16_t index = uint16_t(arg(a, 0));
    if (!s.ensure(v, index, kTypeWave)) return 0;
    Result<WaveInfo> info = s.wave(index);
    return info ? int16_t(wave_duration_ms(info.value())) : int16_t(0);
  });
}

}  // namespace

void install_sound_commands(Vm& vm, Runtime& rt) {
  install_commands(vm, Sound{rt});
  install_builtins(vm, Sound{rt});
}

}  // namespace tg
