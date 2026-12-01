// ONKEY, HOTSPOT, BROWSE, SPRCURSOR and the other commands that configure input.
#pragma once

namespace tg {

class Runtime;
class Vm;

void install_input_commands(Vm& vm, Runtime& rt);

}  // namespace tg
