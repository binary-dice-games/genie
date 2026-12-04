// MIT License © 2026 Binary Dice Games
/**
 * @file net_session.hpp
 * @brief Network session data: states, peers and links
 *        (spec/39_networking/DESIGN.md sections 3 and 10).
 *
 * The session logic (handshake, join snapshots, timeouts, routing) is part
 * of `network_manager` and lives in `net_session.cpp`; this header holds
 * the data it works on.
 */
#pragma once

#include "src/net/net_driver.hpp"
#include "src/net/net_protocol.hpp"

#include <cstdint>
#include <set>
#include <string>

namespace bdg::genie {

/// @brief The host's peer id (DESIGN 2).
inline constexpr uint8_t kHostPeer = 1;

/// @brief Where this app is in a network session.
enum class net_state : uint8_t {
  offline,    ///< no session: the app is host and owner of everything
  hosting,    ///< peer 1 of a session
  connecting, ///< link open or handshake sent, no welcome yet
  loading,    ///< welcomed; loading the scene or receiving the snapshot
  connected,  ///< joined and in sync
};

/// @brief Name of @p s as reported by `network_manager.state()`.
const char* to_string(net_state s);

/// @brief One remote peer as this app knows it.
struct net_peer {
  uint8_t id = 0;
  std::string name;
  net_endpoint endpoint;     ///< where it accepts direct links (P2P)
  net_link_id link = 0;      ///< direct link, 0 = none (traffic goes through the host)
  bool link_up = false;      ///< the direct link is connected and identified
  int64_t link_started_ms = 0;
  bool link_failed = false;  ///< P2P: the direct link never came up; relay
  int64_t last_heard_ms = 0; ///< latest message on its direct link
  // Host side.
  bool welcomed = false;     ///< handshake done
  bool ready = false;        ///< loaded the current scene and got its snapshot
  uint32_t load_id = 0;      ///< scene load it was sent
  std::set<uint8_t> direct;  ///< P2P: peers it reports direct links to
  uint32_t violations = 0;   ///< invalid messages received (DESIGN 14)
  // Both sides.
  bool owe_ack = false;      ///< received state since our last packet to it
};

} // namespace bdg::genie
