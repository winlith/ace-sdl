// Timer, run-message, contact and scene-request commands and the matching built-ins.
#pragma once

namespace tg {

class Runtime;
class Vm;

// `rt` must outlive `vm`.
void install_runtime_commands(Vm& vm, Runtime& rt);

}  // namespace tg
