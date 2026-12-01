// The injected millisecond clock: nothing in the core reads a real clock.
#pragma once

#include <cstdint>
#include <functional>

namespace tg {

struct Clock {
  std::function<uint32_t()> now;
};

}  // namespace tg
