// MIT License © 2026 Binary Dice Games
/**
 * @file loopback_driver.hpp
 * @brief genie::loopback_driver -- in-process `net_driver` over a shared
 *        hub, with seeded impairment (spec/39_networking/DESIGN.md
 *        section 5).
 *
 * Every driver created on the same `loopback_hub` can listen on an endpoint
 * (the address is just a name) and connect to the others. The hub delays
 * every delivery by `latency_ms`; on the unreliable channel it also adds
 * seeded jitter, loss, duplication and reordering, so tests are
 * deterministic for a fixed seed. Reliable messages are never lost and
 * arrive in order. A link between two blocked driver names never connects
 * (for peer-to-peer relay-fallback tests).
 *
 * Time comes from the hub: real time by default, or a manual clock advanced
 * by `advance()` (tests). Thread-safe; always built (it is the wasm build's
 * only driver).
 */
#pragma once

#include "src/net/net_driver.hpp"

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace bdg::genie {

/// @brief Simulated network conditions of a `loopback_hub`.
struct loopback_impairment {
  double latency_ms = 0.0;   ///< one-way delay, both channels
  double jitter_ms = 0.0;    ///< extra uniform [0, jitter) delay, unreliable only
  double loss = 0.0;         ///< drop probability, unreliable only
  double duplicate = 0.0;    ///< duplicate probability, unreliable only
  double reorder = 0.0;      ///< probability of an extra 1-3x latency delay, unreliable only
  uint32_t seed = 1;         ///< RNG seed
};

/// @brief Shared in-memory network connecting `loopback_driver`s.
class loopback_hub : public std::enable_shared_from_this<loopback_hub> {
 public:
  /// @param manual_clock  true: time only moves with `advance()`.
  explicit loopback_hub(bool manual_clock = false);

  /// @brief Replace the impairment settings (reseeds the RNG).
  void set_impairment(const loopback_impairment& imp);
  /// @brief Current time in milliseconds.
  int64_t now_ms() const;
  /// @brief Move the manual clock forward (no-op with real time).
  void advance(int64_t ms);
  /// @brief Set the manual clock (no-op with real time).
  void set_time(int64_t ms);
  /// @brief A clock function reading this hub's time (for managers).
  std::function<int64_t()> clock();
  /// @brief Links between drivers named @p a and @p b never connect.
  void block(const std::string& a, const std::string& b);
  void unblock(const std::string& a, const std::string& b);

  /// @brief Unreliable packets handed to the hub / delivered (statistics).
  uint64_t unreliable_sent() const;
  uint64_t unreliable_delivered() const;

 private:
  friend class loopback_driver;
  struct link_end {
    uint32_t driver = 0;
    net_link_id peer_link = 0;
    uint32_t peer_driver = 0;
    bool open = false;
    double last_reliable_at = 0.0;
    uint64_t bytes_sent = 0;
    uint64_t bytes_received = 0;
  };
  struct pending {
    double deliver_at = 0.0;
    uint64_t order = 0;
    uint32_t driver = 0; ///< receiving driver
    net_driver_event event;
  };
  struct driver_state {
    std::string name;
    std::set<net_endpoint> listening;
    std::map<net_link_id, link_end> links;
    net_link_id next_link = 1;
  };

  uint32_t add_driver(const std::string& name);
  void remove_driver(uint32_t driver);
  bool listen(uint32_t driver, const net_endpoint& ep);
  net_link_id connect(uint32_t driver, const net_endpoint& remote);
  void close(uint32_t driver, net_link_id link);
  bool send(uint32_t driver, net_link_id link, net_channel channel, std::span<const std::byte> payload);
  void poll(uint32_t driver, std::vector<net_driver_event>& out);
  net_link_stats stats(uint32_t driver, net_link_id link) const;

  double now_locked() const;
  void enqueue(double at, uint32_t driver, net_driver_event ev);
  bool blocked(const std::string& a, const std::string& b) const;

  mutable std::mutex mtx_;
  bool manual_;
  int64_t manual_now_ = 0;
  int64_t start_ms_ = 0;
  loopback_impairment imp_;
  std::mt19937 rng_;
  std::map<uint32_t, driver_state> drivers_;
  uint32_t next_driver_ = 1;
  std::deque<pending> queue_;
  uint64_t order_ = 0;
  std::set<std::pair<std::string, std::string>> blocked_;
  uint64_t unreliable_sent_ = 0;
  uint64_t unreliable_delivered_ = 0;
};

using loopback_hub_ptr = std::shared_ptr<loopback_hub>;

/// @brief A `net_driver` endpoint on a `loopback_hub`.
class loopback_driver : public net_driver {
 public:
  /// @param name  Name for `loopback_hub::block()`; unique per hub.
  loopback_driver(loopback_hub_ptr hub, std::string name);
  ~loopback_driver() override;

  bool listen(const net_endpoint& local) override;
  net_link_id connect(const net_endpoint& remote) override;
  void close(net_link_id link) override;
  bool send(net_link_id link, net_channel channel, std::span<const std::byte> payload) override;
  void poll(std::vector<net_driver_event>& out) override;
  size_t max_unreliable_payload() const override { return 1200; }
  net_link_stats stats(net_link_id link) const override;

  const std::string& name() const { return name_; }

 private:
  loopback_hub_ptr hub_;
  std::string name_;
  uint32_t id_ = 0;
};

} // namespace bdg::genie
