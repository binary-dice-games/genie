// MIT License © 2026 Binary Dice Games
/**
 * @file game_time.hpp
 * @brief The per-session game time scale (spec/44_game_ui/DESIGN.md
 *        section 9.5).
 *
 * One `game_time` per session, shared by every simulation manager that
 * measures its own frame time (physics, sprite and property animation,
 * particles, coroutines, scripts): each multiplies its wall-clock frame
 * delta by `scale()`. The UI, audio and music keep unscaled time, so a
 * pause menu (`scale` 0) still animates and plays sounds.
 */
#pragma once

#include <algorithm>
#include <atomic>
#include <memory>

namespace bdg::genie {

/// @brief A session's game time scale; thread-safe (RMI and render threads).
class game_time {
 public:
  /// @brief The current scale: 1 = real time, 0 = paused.
  float scale() const { return scale_.load(std::memory_order_relaxed); }

  /// @brief Set the scale; negative values are clamped to 0.
  void set_scale(float scale) { scale_.store(std::max(0.0f, scale), std::memory_order_relaxed); }

 private:
  std::atomic<float> scale_{1.0f};
};

using game_time_ptr = std::shared_ptr<game_time>;

/// @brief @p dt scaled by @p time (unchanged when no game_time is set).
inline float scaled_dt(const game_time_ptr& time, float dt) {
  return time ? dt * time->scale() : dt;
}

} // namespace bdg::genie
