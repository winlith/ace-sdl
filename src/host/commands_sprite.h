// Sprite and resource script commands, the sprite built-ins and the sprite message bridge.
#pragma once

#include <cstdint>
#include <functional>
#include <string_view>

#include "core/clock.h"

namespace tg {

class ResourceSlots;
class Vm;
class World;

struct SpriteCommandHooks {
  // Queue op 20: PostMessage(0x4C8), the deferred LINK run; receives the sprite id.
  std::function<void(uint16_t sprite)> post_link;
  // Receives "svc <name> <args...>" for every stubbed service call.
  std::function<void(std::string_view)> trace;
  // Queues a run message with raw operand words (the end of a text entry).
  std::function<void(uint16_t script, uint16_t a1, uint16_t a2)> post_raw;
  // Drops the WM_CHAR characters still waiting for the window procedure.
  std::function<void()> drop_chars;
};

// Also makes the VM's data segment the World's variable table and installs the World's message
// proc and its cel and COMP_TO_BKG hooks, which call back into the VM: `world` must not animate
// after the VM is gone, and the other references must outlive both.
void install_sprite_commands(Vm& vm, ResourceSlots& slots, World& world, Clock& clock,
                             SpriteCommandHooks hooks = {});

}  // namespace tg
