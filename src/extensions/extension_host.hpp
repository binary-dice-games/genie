// MIT License © 2026 Binary Dice Games
/**
 * @file extension_host.hpp
 * @brief genie::extension_host -- a session's side of the extensions: scene
 *        start/stop pairing, the frame clock and per-session state.
 */
#pragma once

#include "src/extensions/extension_registry.hpp"

#include <chrono>
#include <map>
#include <memory>
#include <typeindex>
#include <utility>

namespace bdg::genie {

/**
 * @brief Owned by `genie::context::extensions`. All methods run with the
 *        session write lock held.
 */
class extension_host {
 public:
  /// @brief Longest `dt` handed to `on_tick`.
  static constexpr float kMaxDtSeconds = 0.1f;

  /// @brief This session's state of type @p T for @p ext, default-constructed
  ///        on first use.
  template <typename T>
  T& state(const extension& ext) {
    auto& slot = state_[{&ext, std::type_index(typeid(T))}];
    if (!slot)
      slot = std::make_shared<T>();
    return *static_cast<T*>(slot.get());
  }

  void session_created(context& ctx);
  /// @brief Stops the started scene, then `on_session_destroyed`.
  void session_destroyed(context& ctx);

  /// @brief Restart the frame clock, as the managers' `reset_clock()`.
  void reset_clock(float preroll_seconds = 0.0f) {
    clock_started_ = true;
    last_tick_ = std::chrono::steady_clock::now();
    preroll_ = preroll_seconds;
  }

  /// @brief One simulated frame of @p sc, timed by the wall clock.
  void tick(context& ctx, const std::shared_ptr<scene>& sc);

  /// @brief tick() with an exact @p dt_seconds (still capped), for tests.
  void debug_step(context& ctx, const std::shared_ptr<scene>& sc, float dt_seconds);

  /// @brief `on_scene_stop`, if a scene is started.
  void stop_scene(context& ctx);

 private:
  std::map<std::pair<const extension*, std::type_index>, std::shared_ptr<void>> state_;
  std::weak_ptr<scene> started_scene_;
  bool started_ = false;
  std::chrono::steady_clock::time_point last_tick_{};
  bool clock_started_ = false;
  float preroll_ = -1.0f;
};

} // namespace bdg::genie
