// The script variable table as seen by other subsystems (the sprite library reads and
// writes script globals through it).
#pragma once

#include <cstdint>

namespace tg {

class VarTable {
 public:
  virtual ~VarTable() = default;
  virtual int16_t get(uint16_t idx) const = 0;
  virtual void set(uint16_t idx, int16_t v) = 0;
};

}  // namespace tg
