// Core built-in functions (the engine's built-in dispatcher and the
// math helper library). Arguments arrive in push order. Built-ins that leave their result
// slot untouched in the original (null string arguments) return their own function id, because
// the id is what is still sitting in that stack slot.
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

#include "services/ini.h"
#include "vm/strings.h"
#include "vm/vm.h"

namespace tg {

namespace {

// The sine table, 0..90 degrees in 0.1 degree steps: round(10000 * sin) with pi taken as 3.1415,
// as the engine's angle maths does. Built once, on first use.
const std::array<int16_t, 901>& sine_table() {
  static const std::array<int16_t, 901> table = [] {
    std::array<int16_t, 901> t{};
    for (size_t i = 0; i < t.size(); i++)
      t[i] = int16_t(std::lround(10000.0 * std::sin(double(i) * 3.1415 / 1800.0)));
    return t;
  }();
  return table;
}

// NORMALIZEANGLE
int16_t normalize_angle(int16_t a) {
  int16_t r = int16_t(a % 3600);
  if (r < 0) r = int16_t(r + 3600);
  return r;
}

// SINE
int16_t sine(int16_t angle) {
  int16_t p = normalize_angle(angle);
  const bool neg = p > 0x707;
  if (neg) p = int16_t(p - 0x708);
  int idx = p % 900;
  if (p > 899) idx = 900 - idx;
  const int16_t v = sine_table()[size_t(idx)];
  return neg ? int16_t(-v) : v;
}

// COSINE
int16_t cosine(int16_t angle) {
  int16_t p = normalize_angle(int16_t(angle - 900));
  int idx = p % 900;
  const bool neg = p < 0x708;
  if (!neg) p = int16_t(p - 0x708);
  if (p > 899) idx = 900 - idx;
  const int16_t v = sine_table()[size_t(idx)];
  return neg ? int16_t(-v) : v;
}

// GETANGLE: fpatan(dx, dy) * 572.9746936176986 (about 1800/3.1415),
// truncated, negatives wrapped by 3600. 0 points along +dy, 900 along +dx.
int16_t get_angle(int16_t dx, int16_t dy) {
  const long double a = atan2l((long double)dx, (long double)dy) * (long double)572.9746936176986;
  int16_t r = int16_t(int32_t(truncl(a)));
  if (r < 0) r = int16_t(r + 3600);
  return r;
}

int16_t arg_at(Span<int16_t> args, size_t i) { return i < args.size() ? args[i] : int16_t(0); }
uint16_t harg(Span<int16_t> args, size_t i) { return uint16_t(arg_at(args, i)); }

}  // namespace

void install_core_builtins(Vm& vm, SceneStrings& strings) {
  // lo + rand() % (hi - lo + 1), arguments in either order.
  vm.set_builtin(0x2E, [](Vm& v, Span<int16_t> a) -> int16_t {
    int32_t lo = arg_at(a, 0), hi = arg_at(a, 1);
    if (lo > hi) std::swap(lo, hi);
    uint32_t n = uint32_t(uint16_t(hi - lo + 1));
    if (n == 0) n = 0x10000;
    return int16_t(lo + int32_t(v.random() % n));
  });
  // GETANGLE(x2 - x1, y2 - y1) for arguments (x1, y1, x2, y2).
  vm.set_builtin(0x31, [](Vm&, Span<int16_t> a) -> int16_t {
    return get_angle(int16_t(arg_at(a, 2) - arg_at(a, 0)), int16_t(arg_at(a, 3) - arg_at(a, 1)));
  });
  // lstrcmp(s1, s2) / lstrcmpi; a null string leaves the function id as the result.
  for (uint16_t id : {uint16_t(0x39), uint16_t(0x3A)}) {
    vm.set_builtin(id, [&strings, id](Vm&, Span<int16_t> a) -> int16_t {
      const uint16_t s1 = harg(a, 0), s2 = harg(a, 1);
      if (!strings.valid(s1) || !strings.valid(s2)) return int16_t(id);
      return int16_t(lstrcmp_sign(strings.get(s1), strings.get(s2), id == 0x3A));
    });
  }
  vm.set_builtin(0x41, [](Vm&, Span<int16_t> a) -> int16_t { return cosine(arg_at(a, 0)); });
  vm.set_builtin(0x42, [](Vm&, Span<int16_t> a) -> int16_t { return sine(arg_at(a, 0)); });
  vm.set_builtin(0x62, [](Vm&, Span<int16_t> a) -> int16_t {
    const int16_t x = arg_at(a, 0);
    return int16_t(x < 0 ? -int32_t(x) : x);
  });
  vm.set_builtin(0x63, [&strings](Vm&, Span<int16_t> a) -> int16_t {
    const uint16_t h = harg(a, 0);
    if (!strings.valid(h)) return 0x63;
    return int16_t(strings.get(h).size());
  });
  // strstr(s, sub, start): index of the first match at or after `start`, else -1 (case 100).
  vm.set_builtin(0x64, [&strings](Vm&, Span<int16_t> a) -> int16_t {
    const uint16_t hs = harg(a, 0), hsub = harg(a, 1);
    const int16_t start = arg_at(a, 2);
    if (!strings.valid(hs) || !strings.valid(hsub)) return -1;
    const std::string s = strings.get(hs), sub = strings.get(hsub);
    const size_t from = start < 0 ? 0 : size_t(start);
    if (int32_t(s.size()) <= start) return -1;
    const size_t at = s.find(sub, from);
    return at == std::string::npos ? int16_t(-1) : int16_t(at);
  });
  // strchar(s, i): character code (signed), 0 past the end.
  vm.set_builtin(0x74, [&strings](Vm&, Span<int16_t> a) -> int16_t {
    const uint16_t h = harg(a, 0);
    const int16_t i = arg_at(a, 1);
    if (!strings.valid(h) || i < 0) return 0;
    const std::string s = strings.get(h);
    if (size_t(i) >= s.size()) return 0;
    return int16_t(int8_t(s[size_t(i)]));
  });
  // strsetchar(s, i, c): string variables only, index < 127.
  vm.set_builtin(0x75, [&strings](Vm&, Span<int16_t> a) -> int16_t {
    const uint16_t h = harg(a, 0);
    const uint16_t i = harg(a, 1);
    const char c = char(arg_at(a, 2));
    if ((h & 0x8000) || !strings.writable(h) || i >= 0x7F) return 0x75;
    std::string s = strings.get(h);
    if (i < s.size()) {
      s[i] = c;
      if (c == 0) s.resize(i);
    } else if (i == s.size() && c != 0) {
      s.push_back(c);
    }
    strings.set(h, s);
    return 0x75;
  });
  vm.set_builtin(0x76, [&strings](Vm&, Span<int16_t> a) -> int16_t {
    const uint16_t h = harg(a, 0);
    if (!strings.valid(h)) return 0;
    return profile_atoi(strings.get(h));
  });
  // DISTANCE: floor(sqrt(dx^2 + dy^2)) with 32-bit wrap-around of the sum.
  vm.set_builtin(0x7E, [](Vm&, Span<int16_t> a) -> int16_t {
    const int32_t dx = int16_t(arg_at(a, 2) - arg_at(a, 0)), dy = int16_t(arg_at(a, 3) - arg_at(a, 1));
    const int32_t sum = int32_t(uint32_t(dx * dx) + uint32_t(dy * dy));
    if (sum < 0) return 0;
    return int16_t(int32_t(truncl(sqrtl((long double)sum))));
  });
  // SQUAREROOT; negative input gives the FPU's "indefinite" whose low word is 0.
  vm.set_builtin(0x80, [](Vm&, Span<int16_t> a) -> int16_t {
    const int16_t x = arg_at(a, 0);
    if (x < 0) return 0;
    return int16_t(int32_t(truncl(sqrtl((long double)x))));
  });
  vm.set_builtin(0x87, [](Vm&, Span<int16_t> a) -> int16_t {
    return arg_at(a, 0) > arg_at(a, 1) ? arg_at(a, 1) : arg_at(a, 0);
  });
  vm.set_builtin(0x88, [](Vm&, Span<int16_t> a) -> int16_t {
    return arg_at(a, 1) > arg_at(a, 0) ? arg_at(a, 1) : arg_at(a, 0);
  });
  // The high word of a free-memory figure measured at start-up - a plausible constant.
  vm.set_builtin(0x8C, [](Vm&, Span<int16_t>) -> int16_t { return 1000; });
  // GetVersion minor byte == 0x5F (Windows 95) ? 95 : 31. We always report Windows 3.1.
  vm.set_builtin(0x90, [](Vm&, Span<int16_t>) -> int16_t { return 0x1F; });
}

}  // namespace tg
