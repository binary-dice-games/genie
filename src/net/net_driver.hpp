// MIT License © 2026 Binary Dice Games
/**
 * @file net_driver.hpp
 * @brief genie::net_driver -- moves bytes between peers
 *        (spec/39_networking/DESIGN.md section 5).
 *
 * A driver knows nothing about objects: it opens links, sends payloads on a
 * reliable (ordered, retransmitted) or unreliable (may be lost, duplicated
 * or reordered; never fragmented) channel, and reports connect, disconnect
 * and receive events through `poll()`, which is called on the render
 * thread. Implementations: `loopback_driver` (in-process, always built) and
 * `udp_driver` (ENet, `GENIE_ENABLE_NET`).
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace bdg::genie {

/// @brief Driver-local link handle; 0 is never a valid link.
using net_link_id = uint32_t;

/// @brief The two delivery channels.
enum class net_channel : uint8_t {
  reliable,   ///< ordered, retransmitted until delivered
  unreliable, ///< may be lost, duplicated or reordered; never fragmented
};

/// @brief Where a driver listens or connects: an address and a port. The
///        loopback driver treats the address as a name in its hub.
struct net_endpoint {
  std::string address;
  uint16_t port = 0;

  bool operator==(const net_endpoint& o) const { return address == o.address && port == o.port; }
  bool operator<(const net_endpoint& o) const {
    return address != o.address ? address < o.address : port < o.port;
  }
  /// @brief `address:port`.
  std::string to_string() const { return address + ":" + std::to_string(port); }
};

/// @brief One event reported by `net_driver::poll()`.
struct net_driver_event {
  enum class kind { connected, disconnected, received } type = kind::received;
  net_link_id link = 0;
  net_channel channel = net_channel::reliable;
  std::vector<std::byte> payload; ///< received only
  net_endpoint remote;            ///< connected only: the other side's endpoint
};

/// @brief Per-link statistics.
struct net_link_stats {
  float rtt_ms = 0.0f;
  float loss = 0.0f; ///< fraction of unreliable packets lost, when known
  uint64_t bytes_sent = 0;
  uint64_t bytes_received = 0;
};

/**
 * @brief Byte transport between peers.
 *
 * `connect()` is asynchronous: the link exists immediately, and a
 * `connected` event follows once the other side accepted it (or a
 * `disconnected` event if it never does). `send()` on an unknown or closed
 * link is ignored.
 */
class net_driver {
 public:
  virtual ~net_driver() = default;
  /// @brief Accept incoming links on @p local. @return false on failure.
  virtual bool listen(const net_endpoint& local) = 0;
  /// @brief Start opening a link to @p remote; 0 on immediate failure.
  virtual net_link_id connect(const net_endpoint& remote) = 0;
  /// @brief Close @p link; the other side sees `disconnected`.
  virtual void close(net_link_id link) = 0;
  /// @brief Queue @p payload on @p link. An unreliable payload larger than
  ///        `max_unreliable_payload()` is rejected (dropped, returns false).
  virtual bool send(net_link_id link, net_channel channel, std::span<const std::byte> payload) = 0;
  /// @brief Move every pending event into @p out (appending).
  virtual void poll(std::vector<net_driver_event>& out) = 0;
  /// @brief Largest unreliable payload in bytes (e.g. 1200).
  virtual size_t max_unreliable_payload() const = 0;
  /// @brief Statistics of @p link (zeroes for an unknown link).
  virtual net_link_stats stats(net_link_id link) const = 0;
};

/// @brief The build's default driver: a `udp_driver` with
///        `GENIE_ENABLE_NET`, otherwise null (no networking).
std::unique_ptr<net_driver> make_default_net_driver();

} // namespace bdg::genie
