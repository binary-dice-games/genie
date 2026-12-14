// MIT License © 2026 Binary Dice Games
/// @file prediction.cpp
/// @brief Input buffer and prediction history
///        (spec/46_network_prediction/DESIGN.md section 4).
#include "src/net/prediction.hpp"

#include <algorithm>

namespace bdg::genie {

// ── input_buffer ───────────────────────────────────────────────────────────

void input_buffer::push(command c) {
  if (c.tick <= consumed_)
    return; // a redundant copy, or too late
  queue_.try_emplace(c.tick, std::move(c));
  while (queue_.size() > kMaxQueued)
    drop_oldest();
}

void input_buffer::drop_oldest() {
  consumed_ = queue_.begin()->first;
  queue_.erase(queue_.begin());
  ++dropped_;
}

input_buffer::result input_buffer::take(size_t target, int repeat_ticks) {
  target = std::max<size_t>(1, target);
  result out;
  if (!started_) {
    if (queue_.size() < target)
      return out;
    started_ = true;
  }
  if (queue_.empty()) {
    ++starved_;
    debt_ = std::min<uint32_t>(debt_ + 1, static_cast<uint32_t>(kMaxQueued));
    if (starved_ <= repeat_ticks) {
      out.type = kind::repeat;
      out.value = last_;
    } else {
      out.type = kind::neutral;
    }
    return out;
  }
  starved_ = 0;
  // Stale commands: their time was already simulated while starved.
  while (debt_ > 0 && queue_.size() > target) {
    drop_oldest();
    --debt_;
  }
  if (queue_.size() > target + kSlack)
    while (queue_.size() > target)
      drop_oldest();
  auto it = queue_.begin();
  last_ = std::move(it->second);
  queue_.erase(it);
  consumed_ = last_.tick;
  out.type = kind::real;
  out.value = last_;
  return out;
}

// ── prediction_history ─────────────────────────────────────────────────────

void prediction_history::push(entry e) {
  entries_.push_back(std::move(e));
  while (entries_.size() > kCapacity)
    entries_.pop_front();
}

const prediction_history::entry* prediction_history::find(uint32_t tick) const {
  for (const auto& e : entries_)
    if (e.tick == tick)
      return &e;
  return nullptr;
}

void prediction_history::drop_through(uint32_t tick) {
  while (!entries_.empty() && entries_.front().tick <= tick)
    entries_.pop_front();
}

} // namespace bdg::genie
