// MIT License © 2026 Binary Dice Games
/**
 * @file net_config.hpp
 * @brief `net.*` configuration (spec/39_networking/DESIGN.md section 13.2).
 */
#pragma once

#include <cstdint>

namespace bdg::genie {

/// @brief Networking settings; defaults are DESIGN 13.2's.
struct net_settings {
  float tick_rate = 30.0f;            ///< net ticks per second
  float interp_delay_ms = 100.0f;     ///< interpolation delay behind host time
  float max_extrapolation_ms = 0.0f;  ///< extrapolate at most this far past the newest sample (0: hold)
  float snap_distance = 256.0f;       ///< jumps larger than this snap
  int32_t timeout_ms = 5000;          ///< silent peers are dropped after this
  int32_t max_packets_per_tick = 4;   ///< unreliable state packets per peer per net tick
  int32_t max_peers = 16;
  int32_t port = 27015;

  /// @brief Read every `net.*` key from `genie::config`, defaults otherwise.
  static net_settings from_config();
};

} // namespace bdg::genie
