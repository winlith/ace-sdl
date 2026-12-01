#include "host/registries.h"

#include <algorithm>
#include <utility>

namespace tg {

// ---- TimerList -----------------------------------------------------------------------

bool TimerList::set(uint16_t id, uint16_t script, uint32_t delay, bool repeat, uint32_t now) {
  auto it = std::find_if(timers_.begin(), timers_.end(),
                         [id](const ScriptTimer& t) { return t.id == id; });
  if (it == timers_.end()) {
    if (timers_.size() >= kMax) return false;
    it = timers_.insert(timers_.end(), ScriptTimer{});
  }
  *it = ScriptTimer{id, script, now + delay, delay, repeat};
  return true;
}

void TimerList::remove(size_t i) {
  timers_.erase(timers_.begin() + std::ptrdiff_t(i));
  if (int(i) <= cursor_) cursor_--;
}

void TimerList::kill(uint16_t id) {
  for (size_t i = 0; i < timers_.size(); i++) {
    if (timers_[i].id == id) {
      remove(i);
      return;
    }
  }
}

void TimerList::clear() { timers_.clear(); }

void TimerList::reset_for_scene() {
  timers_.clear();
  paused_ = false;
}

void TimerList::pause_shift(uint32_t dt) {
  for (ScriptTimer& t : timers_) t.due += dt;
}

void TimerList::set_paused(bool on, uint32_t now) {
  paused_ = on;
  if (on)
    paused_at_ = now;
  else
    pause_shift(now - paused_at_);
}

void TimerList::service(uint32_t now, const std::function<void(uint16_t script)>& run) {
  if (paused_) return;
  for (cursor_ = 0; cursor_ < int(timers_.size()); cursor_++) {
    ScriptTimer& t = timers_[size_t(cursor_)];
    if (now < t.due) continue;  // plain compare: assumes no 32-bit ms wrap (49.7 days up)
    const uint16_t script = t.script;
    if (t.repeat)
      t.due = now + t.interval;
    else
      remove(size_t(cursor_));
    run(script);
  }
}

// ---- RunQueue ------------------------------------------------------------------------

bool RunQueue::post(uint16_t script, uint16_t a1, uint16_t a2) {
  if (msgs_.size() >= kMax) return false;
  msgs_.push_back(RunMessage{script, a1, a2});
  return true;
}

void RunQueue::drain(const std::function<void(const RunMessage&)>& run) {
  const size_t n = msgs_.size();
  for (size_t i = 0; i < n; i++) {
    const RunMessage m = msgs_[i];  // `run` may post, which can move the storage
    run(m);
  }
  msgs_.erase(msgs_.begin(), msgs_.begin() + std::ptrdiff_t(n));
}

// ---- IdleTimer -----------------------------------------------------------------------

void IdleTimer::arm(uint16_t script_word, uint16_t period_ms, uint32_t now) {
  script = script_word;
  if (script == 0) return;
  ms = period_ms;
  deadline = now + ms;
}

void IdleTimer::note_input(uint32_t now) {
  if (script != 0) deadline = now + ms;
}

// ---- ContactList ---------------------------------------------------------------------

bool ContactList::set(Contact c) {
  if (c.b < c.a) {
    std::swap(c.a, c.b);
    std::swap(c.hidden_a, c.hidden_b);
  }
  for (size_t i = 0; i < count_; i++) {
    if (store_[i].a == c.a && store_[i].b == c.b) {
      store_[i] = c;
      return true;
    }
  }
  if (count_ >= kMax) return false;
  if (count_ < store_.size())
    store_[count_] = c;
  else
    store_.push_back(c);
  count_++;
  return true;
}

void ContactList::remove(uint16_t a, uint16_t b) {
  if (b < a) std::swap(a, b);
  for (size_t i = 0; i < count_; i++) {
    if (store_[i].a == a && store_[i].b == b) {
      erase(int(i));
      return;
    }
  }
}

void ContactList::clear() {
  store_.clear();
  count_ = 0;
}

int ContactList::erase(int i) {
  if (size_t(i) >= count_) return 0;
  count_--;
  std::copy(store_.begin() + i + 1, store_.begin() + std::ptrdiff_t(count_) + 1, store_.begin() + i);
  return size_t(i) < count_ ? i - 1 : i;
}

void ContactList::service(const std::function<bool(const Contact&)>& hit,
                          const std::function<bool(const Contact&)>& post) {
  size_t walk = 0;
  for (int i = 0; i < int(count_) && walk < store_.size(); i++, walk++) {
    const Contact c = store_[walk];
    if (!hit(c)) continue;
    if (!c.keep) i = erase(i);
    if (!post(c)) return;
  }
}

// ---- Registries ----------------------------------------------------------------------

void Registries::clear() {
  const uint16_t kept_link = link;
  TimerList kept_timers = std::move(timers);
  *this = Registries{};
  link = kept_link;
  timers = std::move(kept_timers);
  timers.reset_for_scene();
}

}  // namespace tg
