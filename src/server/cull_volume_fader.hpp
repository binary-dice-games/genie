// MIT License © 2026 Binary Dice Games
/**
 * @file cull_volume_fader.hpp
 * @brief Moves the weight of every cull volume toward what its `"enabled"`
 *        asks for (spec/67_cull_volumes/DESIGN.md section 4).
 */
#pragma once

#include "src/config/game_time.hpp"

#include <chrono>
#include <memory>
#include <optional>
#include <utility>

namespace bdg::genie {

class scene;

/**
 * @brief The one writer of `cull_volume_component::fade()`.
 *
 * `tick()` runs after the scripts' late phase and before rendering. A volume
 * met for the first time takes its final weight at once. Not thread-safe:
 * used on the frame thread under the session lock.
 */
class cull_volume_fader {
 public:
  void set_game_time(game_time_ptr time) { time_ = std::move(time); }

  /// @brief Advances @p sc's volumes by the time since the last tick, scaled
  ///        by the game time.
  void tick(scene& sc);
  /// @brief `tick()` with an explicit step in (scaled) seconds.
  void tick(scene& sc, float dt);

  /// @brief Restarts the clock: the next tick steps @p preroll seconds.
  void reset_clock(float preroll = 0.0f);

  /// @brief Forgets every weight of @p sc (play mode stopped).
  void reset(scene& sc);

 private:
  game_time_ptr time_;
  std::optional<std::chrono::steady_clock::time_point> last_tick_;
  float preroll_ = 0.0f;
};

using cull_volume_fader_ptr = std::shared_ptr<cull_volume_fader>;

} // namespace bdg::genie
