// The game's clock (no SDL): the real clock with the long gaps cut out.
#pragma once

#include <cstdint>

namespace tg {

// The game's clock: follows the real clock, but a gap longer than kMaxStepMs between two
// samples advances it by kMaxStepMs only (a load stall must not make the game catch up).
class GameClock {
 public:
  static constexpr uint32_t kMaxStepMs = 100;
  // First call: returns `real` and starts following it. Later calls: the game time.
  uint32_t now(uint32_t real) {
    if (!started_) {
      started_ = true;
      game_ = real;
    } else {
      const uint32_t step = real - real_;  // unsigned: right across the 2^32 wrap
      if (step < 0x80000000u)               // a real clock that went backwards holds the game time
        game_ += step > kMaxStepMs ? kMaxStepMs : step;
    }
    real_ = real;
    return game_;
  }

 private:
  bool started_ = false;
  uint32_t real_ = 0, game_ = 0;
};

}  // namespace tg
