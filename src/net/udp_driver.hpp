// MIT License © 2026 Binary Dice Games
/**
 * @file udp_driver.hpp
 * @brief genie::udp_driver -- the `net_driver` over UDP, built on ENet
 *        (spec/39_networking/DESIGN.md section 5). Built with
 *        `GENIE_ENABLE_NET`.
 *
 * One ENet host per driver: `listen()` binds it to a port; `connect()`
 * creates an unbound host first when the driver does not listen. Channel 0
 * carries reliable (ordered) messages, channel 1 unsequenced unreliable
 * ones. There is no I/O thread: `poll()` services the ENet host, so the
 * session's frame rate paces retransmissions and keep-alives. Use one
 * driver from one thread.
 */
#pragma once

#include "src/net/net_driver.hpp"

#include <cstdint>
#include <memory>
#include <unordered_map>

typedef struct _ENetHost ENetHost;
typedef struct _ENetPeer ENetPeer;

namespace bdg::genie {

class udp_driver : public net_driver {
 public:
  udp_driver();
  ~udp_driver() override;
  udp_driver(const udp_driver&) = delete;
  udp_driver& operator=(const udp_driver&) = delete;

  /// @brief Bind to @p local (empty address: every interface). Must come
  ///        before the first connect(); false when the port is in use.
  bool listen(const net_endpoint& local) override;
  /// @brief Start connecting to @p remote (a host name or IP address).
  /// @return The link, or 0 when the address cannot be resolved.
  net_link_id connect(const net_endpoint& remote) override;
  /// @brief Disconnect @p link; no disconnected event follows locally.
  void close(net_link_id link) override;
  bool send(net_link_id link, net_channel channel, std::span<const std::byte> payload) override;
  void poll(std::vector<net_driver_event>& out) override;
  size_t max_unreliable_payload() const override { return 1200; }
  net_link_stats stats(net_link_id link) const override;

  /// @brief The bound UDP port (useful after listening on port 0), or 0.
  uint16_t local_port() const;

 private:
  struct link_state {
    ENetPeer* peer = nullptr;
    uint64_t bytes_sent = 0;
    uint64_t bytes_received = 0;
  };

  bool ensure_host(const net_endpoint* bind);

  ENetHost* host_ = nullptr;
  std::unordered_map<net_link_id, link_state> links_;
  net_link_id next_link_ = 1;
};

} // namespace bdg::genie
