// MIT License © 2026 Binary Dice Games
/// @file net_config.cpp
#include "src/net/net_config.hpp"
#include "src/config/config.hpp"

namespace bdg::genie {

net_settings net_settings::from_config() {
  net_settings s;
  s.tick_rate = config::get_as<float>("net.tick_rate", s.tick_rate);
  s.interp_delay_ms = config::get_as<float>("net.interp_delay_ms", s.interp_delay_ms);
  s.max_extrapolation_ms = config::get_as<float>("net.max_extrapolation_ms", s.max_extrapolation_ms);
  s.snap_distance = config::get_as<float>("net.snap_distance", s.snap_distance);
  s.timeout_ms = config::get_as<int32_t>("net.timeout_ms", s.timeout_ms);
  s.max_packets_per_tick = config::get_as<int32_t>("net.max_packets_per_tick", s.max_packets_per_tick);
  s.max_peers = config::get_as<int32_t>("net.max_peers", s.max_peers);
  s.port = config::get_as<int32_t>("net.port", s.port);
  if (s.tick_rate <= 0.0f)
    s.tick_rate = 30.0f;
  if (s.max_packets_per_tick < 1)
    s.max_packets_per_tick = 1;
  return s;
}

} // namespace bdg::genie
