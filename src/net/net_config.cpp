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
  s.sim_rate = config::get_as<float>("net.sim_rate", s.sim_rate);
  s.input_buffer_ticks = config::get_as<int32_t>("net.input_buffer_ticks", s.input_buffer_ticks);
  s.input_repeat_ms = config::get_as<float>("net.input_repeat_ms", s.input_repeat_ms);
  s.prediction_tolerance = config::get_as<float>("net.prediction_tolerance", s.prediction_tolerance);
  s.correction_ms = config::get_as<float>("net.correction_ms", s.correction_ms);
  s.lag_compensation_ms = config::get_as<float>("net.lag_compensation_ms", s.lag_compensation_ms);
  s.debug_latency_ms = config::get_as<float>("net.debug_latency_ms", s.debug_latency_ms);
  s.debug_loss = config::get_as<float>("net.debug_loss", s.debug_loss);
  if (s.sim_rate <= 0.0f)
    s.sim_rate = 60.0f;
  if (s.input_buffer_ticks < 0)
    s.input_buffer_ticks = 0;
  if (s.tick_rate <= 0.0f)
    s.tick_rate = 30.0f;
  if (s.max_packets_per_tick < 1)
    s.max_packets_per_tick = 1;
  return s;
}

} // namespace bdg::genie
