// MIT License © 2026 Binary Dice Games
/**
 * @file delayed_driver.hpp
 * @brief A `net_driver` that adds latency and loss to another one, to try
 *        multiplayer and prediction on one machine
 *        (`net.debug_latency_ms`, `net.debug_loss`).
 */
#pragma once

#include "src/net/net_driver.hpp"

#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <random>

namespace bdg::genie {

/**
 * @brief Holds every outgoing payload for a fixed time before handing it to
 *        the wrapped driver. Only this app's sending side is affected: with
 *        the same setting on both apps, the round trip grows by twice it.
 *
 * Delayed payloads leave on the next `send()` or `poll()`, so the delay is
 * rounded up to the frame.
 */
class delayed_driver : public net_driver {
 public:
  /// @param clock  Milliseconds on a monotonic clock.
  /// @param loss   Fraction of unreliable payloads dropped, 0 to 1.
  delayed_driver(std::unique_ptr<net_driver> inner, std::function<int64_t()> clock, float latency_ms, float loss);

  bool listen(const net_endpoint& local) override { return inner_->listen(local); }
  net_link_id connect(const net_endpoint& remote) override { return inner_->connect(remote); }
  /// @brief Sends what is still held for @p link, then closes it.
  void close(net_link_id link) override;
  bool send(net_link_id link, net_channel channel, std::span<const std::byte> payload) override;
  void poll(std::vector<net_driver_event>& out) override;
  size_t max_unreliable_payload() const override { return inner_->max_unreliable_payload(); }
  net_link_stats stats(net_link_id link) const override { return inner_->stats(link); }

 private:
  struct held {
    int64_t due;
    net_link_id link;
    net_channel channel;
    std::vector<std::byte> payload;
  };
  void flush();

  std::unique_ptr<net_driver> inner_;
  std::function<int64_t()> clock_;
  int64_t latency_ms_;
  float loss_;
  std::mt19937 rng_{1};
  std::deque<held> queue_; ///< in `due` order: the delay is constant
};

} // namespace bdg::genie
