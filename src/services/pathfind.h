// PATHFIND.R16: a greedy best-first search on a grid whose walkability is
// asked from the script through RTRUNMSG. Quirks of the original are kept (the newest open-list
// entry is never picked, the backtrack goes by the lowest cost, ...); its buffer overflows are not
// (nothing is ever read or written outside the port's own buffers).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "services/plugins.h"

namespace tg {

class PathFind : public Plugin {
 public:
  static constexpr int kMaxNodes = 2000;

  explicit PathFind(PluginContext& ctx) : ctx_(ctx) {}
  bool call(const std::string& name, Span<int16_t> args, int16_t& result) override;
  void init() override { free_best_path(); }  // RtLibInit: a new instance owns no buffers

  // INITBESTPATH: false (nothing allocated) when the size is not 1..32767 cells (what the
  // original's 16-bit near offsets address) or maxNodes not 1..2000; numDirs is clamped to
  // 0..8. A previous allocation is replaced.
  bool init_best_path(int16_t w, int16_t h, int16_t max_out, int16_t max_nodes, int16_t num_dirs);
  void free_best_path();
  // The number of points emitted through the output script, or -10 (not initialised), -50 (start
  // == goal), -20 (open list full / too long), -30 (no path; also a callback that aborted the VM
  // or re-initialised the pathfinder).
  int16_t get_best_path(int16_t sx, int16_t sy, int16_t ex, int16_t ey, uint16_t walk,
                        uint16_t out, int16_t emit_all);

 private:
  struct Node {
    int16_t x, y, h, dir;
  };
  struct Step {
    int16_t x, y, dir;
  };

  PluginContext& ctx_;
  bool ready_ = false;
  int w_ = 0, h_ = 0, max_out_ = 0, max_nodes_ = 0, num_dirs_ = 0;
  std::vector<int16_t> cost_;
  std::vector<Node> open_;
  std::vector<Step> path_;
  uint32_t generation_ = 0;  // bumped by INIT/FREE (and a nested GET): a callback changed things
  bool busy_ = false;
};

}  // namespace tg
