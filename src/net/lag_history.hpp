// MIT License © 2026 Binary Dice Games
/**
 * @file lag_history.hpp
 * @brief Recent positions of hit targets, so a hit can be judged against
 *        what the shooter saw (spec/46_network_prediction/DESIGN.md
 *        section 6).
 */
#pragma once

#include "src/math/transform2d.hpp"

#include <cstdint>
#include <deque>
#include <optional>
#include <unordered_map>

namespace bdg::genie {

/// @brief Timed positions per object (keyed by local object id).
class lag_history {
 public:
  /// @brief How much of the past is kept.
  static constexpr int64_t kKeepMs = 500;

  /// @brief Record where @p id is at @p time_ms (non-decreasing per object).
  void record(uint32_t id, int64_t time_ms, vec2 position);
  /// @brief Position at @p time_ms, blended between samples and clamped to
  ///        the recorded range; empty with no samples.
  std::optional<vec2> at(uint32_t id, int64_t time_ms) const;
  void forget(uint32_t id) { samples_.erase(id); }
  void clear() { samples_.clear(); }
  size_t size() const { return samples_.size(); }

 private:
  struct sample {
    int64_t time;
    vec2 position;
  };
  std::unordered_map<uint32_t, std::deque<sample>> samples_;
};

} // namespace bdg::genie
