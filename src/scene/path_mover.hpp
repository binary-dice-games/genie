// MIT License © 2026 Binary Dice Games
/**
 * @file path_mover.hpp
 * @brief Moves the objects with a `path_follower_component`
 *        (spec/74_shapes/DESIGN.md section 3.4).
 */
#pragma once

#include "src/bison/bison_object.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <utility>
#include <vector>

namespace bdg::genie {

class event_manager;
class game_time;
class object;
class path_follower_component;
class pose_component;
class scene;

/**
 * @brief Advances every follower of a scene once per frame, after scripts and
 *        before animation and physics, on the game clock. Render-thread only.
 *
 * Followers with a `Kinematic` body go with the physics steps instead. Holds
 * nothing per object: that is in the component.
 */
class path_mover {
 public:
  explicit path_mover(std::shared_ptr<event_manager> events) : events_(std::move(events)) {}

  /// @brief Advance by the time since the last tick (clamped).
  void tick(scene& sc);
  /// @brief Advance by exactly @p dt seconds (tests, single steps).
  void debug_step(scene& sc, float dt);
  /// @brief Moves the objects with a `Kinematic` body: for physics to call
  ///        before each of its steps of @p dt seconds
  ///        (`physics_manager::set_before_step()`), so that a body ends each
  ///        step exactly on its path. tick() leaves these out.
  void step_bodies(scene& sc, float dt);
  /// @brief Restart the frame clock (see animation_manager::reset_clock()).
  void reset_clock(float preroll_seconds = 0.0f);
  /// @brief The session's game time scale; null = real time.
  void set_game_time(std::shared_ptr<game_time> time) {
    game_time_ = std::move(time);
  }
  /// @brief Which objects another machine moves (spec/39_networking).
  void set_remote_query(std::function<bool(const object&)> fn) {
    is_remote_ = std::move(fn);
  }

  /// @brief Before a save game copies the objects @p find resolves from
  ///        @p ids: their progress goes with them.
  void prepare_save(const std::vector<std::uint32_t>& ids, const std::function<object*(bison::key_t)>& find);

 private:
  void turn(object& obj, pose_component& pose, path_follower_component& path);
  void warn_once(const object& obj, path_follower_component& path, const char* message);

  std::shared_ptr<event_manager> events_;
  std::shared_ptr<game_time> game_time_;
  std::function<bool(const object&)> is_remote_;
  /// Ends reached in step_bodies(): told at the next tick(), outside physics.
  std::vector<std::pair<bison::key_t, int>> arrived_;
  std::chrono::steady_clock::time_point last_{};
  bool has_last_ = false;
  bool stored_ = false; ///< prepare_save() left progress in the components.
};

} // namespace bdg::genie
