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

  // Prediction (spec/46_network_prediction/DESIGN.md section 7).
  float sim_rate = 60.0f;              ///< fixed simulation steps per second
  int32_t input_buffer_ticks = 2;      ///< commands the host holds against jitter
  float input_repeat_ms = 100.0f;      ///< how long a missing command repeats the last one
  float prediction_tolerance = 2.0f;   ///< position error left uncorrected (world units)
  float correction_ms = 100.0f;        ///< time over which a correction is smoothed
  float lag_compensation_ms = 200.0f;  ///< how far back hit tests may rewind (0: off)

  // Testing only: make this app's sending side worse (delayed_driver.hpp).
  float debug_latency_ms = 0.0f;
  float debug_loss = 0.0f;

  /// @brief Read every `net.*` key from `genie::config`, defaults otherwise.
  static net_settings from_config();
};

} // namespace bdg::genie
