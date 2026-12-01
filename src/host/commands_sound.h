// Sound commands and built-ins.
#pragma once

namespace tg {

class Runtime;
class Vm;

// `rt` must outlive `vm`. The commands use rt.audio(), rt.slots() and rt.file().
void install_sound_commands(Vm& vm, Runtime& rt);

}  // namespace tg
