// MIT License © 2026 Binary Dice Games
/**
 * @file interpolator.hpp
 * @brief genie::interpolator and net_clock -- clock sync and snapshot
 *        interpolation of `Interpolated` fields
 *        (spec/39_networking/DESIGN.md section 11).
 *
 * Received values of `Interpolated` fields are not written at once: they
 * are stored with the host time they were sent at, and each frame the
 * displayed value is the blend at `render_time = host_time - interp_delay`.
 * Past the newest sample the value holds: only changes are sent, so silence
 * usually means the object stopped, and extrapolating would overshoot and
 * jump back. `max_extrapolation_ms` > 0 opts into linear extrapolation. A
 * jump larger than `snap_distance` snaps.
 */
#pragma once

#include "src/scene/network_component.hpp"

#include <cstdint>
#include <deque>
#include <optional>
#include <unordered_map>
#include <vector>

namespace bdg::genie {

/**
 * @brief Host clock estimate from ping/pong round trips (DESIGN 11.1).
 *
 * Each sample's offset is `host_time + rtt / 2 - local_receive_time`; the
 * estimate uses the sample with the lowest round trip among the latest
 * `kWindow`, whose offset error is bounded by the asymmetry of that trip.
 */
class net_clock {
 public:
  static constexpr size_t kWindow = 16;

  /// @brief Record one pong: we sent at @p sent_ms, the host stamped
  ///        @p host_ms, we received at @p received_ms (local clock).
  void add_sample(int64_t sent_ms, int64_t host_ms, int64_t received_ms);
  /// @brief host time = local time + offset.
  int64_t offset() const { return offset_; }
  bool synced() const { return !samples_.empty(); }
  /// @brief Round trip of the sample in use (ms), or -1.
  int64_t best_rtt() const { return best_rtt_; }
  void reset();

 private:
  struct sample {
    int64_t rtt;
    int64_t offset;
  };
  std::deque<sample> samples_;
  int64_t offset_ = 0;
  int64_t best_rtt_ = -1;
};

/// @brief Interpolation settings (from `net_settings`).
struct interp_settings {
  float max_extrapolation_ms = 0.0f;
  float snap_distance = 256.0f;
};

/**
 * @brief Sample buffers per (object, field) of float or float-vector
 *        values.
 */
class interpolator {
 public:
  static constexpr size_t kMaxSamples = 32;

  /**
   * @brief Store a received value.
   * @param angle  The value is an angle in radians (blend the short way).
   * @return false when @p value is not a float or float vector.
   */
  bool add(const net_id& id, uint64_t slot, int64_t host_time, const std::vector<float>& value, bool angle,
      const interp_settings& s);

  /// @brief Displayed value at @p render_time, or nullopt with no samples.
  std::optional<std::vector<float>> sample(const net_id& id, uint64_t slot, int64_t render_time,
      const interp_settings& s) const;

  /// @brief Drop every buffer of @p id (destroyed, or now authority).
  void forget(const net_id& id);
  void clear() { buffers_.clear(); }
  bool empty() const { return buffers_.empty(); }

  /// @brief Visit every buffer: (id, slot).
  template <typename Fn>
  void for_each(Fn&& fn) const {
    for (const auto& [key, b] : buffers_)
      fn(key.id, key.slot);
  }

 private:
  struct key {
    net_id id;
    uint64_t slot = 0;
    bool operator==(const key& o) const { return id == o.id && slot == o.slot; }
  };
  struct key_hash {
    size_t operator()(const key& k) const { return net_id_hash{}(k.id) ^ (k.slot * 0x9E3779B97F4A7C15ull); }
  };
  struct timed {
    int64_t t;
    std::vector<float> v;
  };
  struct buffer {
    std::deque<timed> samples;
    bool angle = false;
  };
  std::unordered_map<key, buffer, key_hash> buffers_;
};

/// @brief Shortest signed difference @p b - @p a between two angles (radians).
float angle_delta(float a, float b);

} // namespace bdg::genie
