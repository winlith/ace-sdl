#include "services/pathfind.h"

#include <algorithm>

namespace tg {

namespace {

constexpr int16_t kUnvisited = 29999;
constexpr int kBacktrackLimit = 2000;  // the original's global direction buffer

// Neighbour order of the original: N, E, S, W, NW, NE, SE, SW with their direction values.
struct Nb {
  int8_t dir, dx, dy;
};
constexpr Nb kOrder[8] = {{0, 0, -1}, {2, 1, 0}, {4, 0, 1}, {6, -1, 0},
                          {7, -1, -1}, {1, 1, -1}, {3, 1, 1}, {5, -1, 1}};
constexpr int8_t kDx[8] = {0, 1, 1, 1, 0, -1, -1, -1};
constexpr int8_t kDy[8] = {-1, -1, 0, 1, 1, 1, 0, -1};
constexpr int8_t kOpposite[8] = {4, 5, 6, 7, 0, 1, 2, 3};

int16_t dist2(int x, int y, int gx, int gy) {
  const uint32_t dx = uint32_t(gx - x), dy = uint32_t(gy - y);  // unsigned: no overflow UB
  return int16_t(uint16_t(dx * dx + dy * dy));                  // truncated like 16-bit math
}

int16_t arg(Span<int16_t> a, size_t i) { return i < a.size() ? a[i] : int16_t(0); }

}  // namespace

bool PathFind::init_best_path(int16_t w, int16_t h, int16_t max_out, int16_t max_nodes,
                              int16_t num_dirs) {
  free_best_path();
  if (w <= 0 || h <= 0 || int(w) * int(h) > 32767 || max_nodes <= 0 || max_nodes > kMaxNodes)
    return false;
  w_ = w;
  h_ = h;
  max_out_ = max_out;
  max_nodes_ = max_nodes;
  num_dirs_ = std::clamp<int>(num_dirs, 0, 8);
  cost_.assign(size_t(w_) * size_t(h_), kUnvisited);
  open_.assign(size_t(max_nodes_) + 8, Node{0, 0, kUnvisited, 0});  // one expansion pushes <= 8
  path_.assign(size_t(max_nodes_), Step{0, 0, 0});
  ready_ = true;
  return true;
}

void PathFind::free_best_path() {
  generation_++;
  ready_ = false;
  cost_ = {};
  open_ = {};
  path_ = {};
}

int16_t PathFind::get_best_path(int16_t sx, int16_t sy, int16_t ex, int16_t ey, uint16_t walk,
                                uint16_t out, int16_t emit_all) {
  if (busy_) {  // called from one of our own callbacks: the outer search ends
    generation_++;
    return -10;
  }
  if (!ready_) return -10;
  if (sx == ex && sy == ey) return -50;

  struct Busy {
    bool& f;
    explicit Busy(bool& b) : f(b) { f = true; }
    ~Busy() { f = false; }
  } busy(busy_);
  const uint32_t gen = generation_;
  // After a callback: false when the VM aborted or INIT/FREE/GET ran (the buffers are gone).
  auto alive = [&] { return generation_ == gen && !(ctx_.aborted && ctx_.aborted()); };

  const auto in_grid = [&](int x, int y) { return x >= 0 && x < w_ && y >= 0 && y < h_; };
  std::fill(cost_.begin(), cost_.end(), kUnvisited);
  std::fill(open_.begin(), open_.end(), Node{0, 0, kUnvisited, 0});
  size_t count = 1;
  open_[0] = Node{sx, sy, dist2(sx, sy, ex, ey), 0};
  // The original writes cost[sy*w+sx] = 0 unconditionally, in 16-bit arithmetic on the byte
  // offset: the word index is the 16-bit sum & 0x7FFF. Off the grid it can still land on a real
  // cell (which then is never pushed); outside cost[] the port keeps the 0 in cost_at() instead.
  const size_t start_cell = size_t(uint16_t(sy * w_ + sx) & 0x7FFF);
  if (start_cell < cost_.size()) cost_[start_cell] = 0;
  const auto cost_at = [&](int x, int y) -> int16_t {
    if (in_grid(x, y)) return cost_[size_t(y) * size_t(w_) + size_t(x)];
    return (x == sx && y == sy) ? int16_t(0) : kUnvisited;
  };

  bool found = false, none = false;
  while (!found) {
    if (none) return -30;
    if (count >= size_t(max_nodes_)) return -20;
    size_t best = 0;
    for (size_t i = 0; i + 1 < count; i++)  // the last entry is never examined
      if (open_[i].h < open_[best].h) best = i;
    const Node p = open_[best];
    open_[best] = open_[count - 1];
    count--;
    const int16_t pcost = cost_at(p.x, p.y);
    for (int k = 0; k < num_dirs_; k++) {
      const int nx = p.x + kOrder[k].dx, ny = p.y + kOrder[k].dy;
      bool blocked = true;
      if (in_grid(nx, ny)) {
        const int16_t idx = int16_t(ny * w_ + nx);
        int16_t args[3] = {int16_t(nx), int16_t(ny), idx};
        int16_t r = ctx_.run_msg ? ctx_.run_msg(walk, Span<const int16_t>(args, 3)) : int16_t(1);
        if (!alive()) return -30;
        blocked = r != 0;
      }
      if (!blocked && cost_[size_t(ny) * size_t(w_) + size_t(nx)] == kUnvisited) {
        cost_[size_t(ny) * size_t(w_) + size_t(nx)] = int16_t(pcost + 1);
        open_[count++] = Node{int16_t(nx), int16_t(ny), dist2(nx, ny, ex, ey), kOrder[k].dir};
      }
      if (nx == ex && ny == ey) {
        found = true;
        break;
      }
    }
    if (count == 0) none = true;
  }

  // Backtrack from the goal by the lowest cost; the direction is not reset per step.
  std::vector<int8_t> dirs;
  int cx = ex, cy = ey, d = 0;
  while ((cx != sx || cy != sy) && int(dirs.size()) < max_nodes_) {
    int best = kUnvisited, bx = cx, by = cy;
    for (int k = 0; k < num_dirs_; k++) {
      const int x = cx + kOrder[k].dx, y = cy + kOrder[k].dy;
      if (in_grid(x, y) && cost_[size_t(y) * size_t(w_) + size_t(x)] < best) {
        best = cost_[size_t(y) * size_t(w_) + size_t(x)];
        bx = x;
        by = y;
        d = kOrder[k].dir;
      }
    }
    cx = bx;
    cy = by;
    dirs.push_back(kOpposite[d]);
  }
  const int steps = int(dirs.size());
  if (steps == kBacktrackLimit) return -20;
  int px = sx, py = sy;
  for (int i = 0; i < steps; i++) {
    const int dv = dirs[size_t(steps - 1 - i)];
    px += kDx[dv];
    py += kDy[dv];
    path_[size_t(i)] = Step{int16_t(px), int16_t(py), int16_t(dv)};
  }

  int emitted = 0;
  for (int i = 0; i < steps; i++) {
    // For the last step the original reads one past the path; it counts as different anyway.
    const bool differs = i == steps - 1 || path_[size_t(i)].dir != path_[size_t(i + 1)].dir;
    if (differs || emit_all != 0) {
      if (max_out_ <= emitted) return int16_t(emitted);
      const Step s = path_[size_t(i)];  // the callback may free path_
      int16_t args[3] = {s.x, s.y, s.dir};
      if (ctx_.run_msg) ctx_.run_msg(out, Span<const int16_t>(args, 3));
      if (!alive()) return -30;
      emitted++;
    }
  }
  return int16_t(emitted);
}

bool PathFind::call(const std::string& name, Span<int16_t> a, int16_t& r) {
  r = 0;
  if (name == "INITBESTPATH") {
    r = init_best_path(arg(a, 0), arg(a, 1), arg(a, 2), arg(a, 3), arg(a, 4)) ? 1 : 0;
  } else if (name == "FREEBESTPATH") {
    free_best_path();
    r = 1;
  } else if (name == "GETBESTPATH") {
    r = get_best_path(arg(a, 0), arg(a, 1), arg(a, 2), arg(a, 3), uint16_t(arg(a, 4)),
                      uint16_t(arg(a, 5)), arg(a, 6));
  } else {
    return false;
  }
  return true;
}

}  // namespace tg
