// MIT License © 2026 Binary Dice Games
/// @file delayed_driver.cpp
#include "src/net/delayed_driver.hpp"

#include <algorithm>

namespace bdg::genie {

delayed_driver::delayed_driver(
    std::unique_ptr<net_driver> inner, std::function<int64_t()> clock, float latency_ms, float loss)
    : inner_(std::move(inner)),
      clock_(std::move(clock)),
      latency_ms_(static_cast<int64_t>(std::max(0.0f, latency_ms))),
      loss_(std::clamp(loss, 0.0f, 1.0f)) {}

void delayed_driver::close(net_link_id link) {
  for (auto it = queue_.begin(); it != queue_.end();) {
    if (it->link != link) {
      ++it;
      continue;
    }
    inner_->send(it->link, it->channel, it->payload);
    it = queue_.erase(it);
  }
  inner_->close(link);
}

bool delayed_driver::send(net_link_id link, net_channel channel, std::span<const std::byte> payload) {
  if (channel == net_channel::unreliable) {
    if (payload.size() > inner_->max_unreliable_payload())
      return false;
    if (loss_ > 0.0f && std::uniform_real_distribution<float>{0.0f, 1.0f}(rng_) < loss_)
      return true;
  }
  queue_.push_back({clock_() + latency_ms_, link, channel, {payload.begin(), payload.end()}});
  flush();
  return true;
}

void delayed_driver::poll(std::vector<net_driver_event>& out) {
  flush();
  inner_->poll(out);
}

void delayed_driver::flush() {
  const int64_t t = clock_();
  while (!queue_.empty() && queue_.front().due <= t) {
    inner_->send(queue_.front().link, queue_.front().channel, queue_.front().payload);
    queue_.pop_front();
  }
}

} // namespace bdg::genie
