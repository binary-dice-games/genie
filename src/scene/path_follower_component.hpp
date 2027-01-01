// MIT License © 2026 Binary Dice Games
/**
 * @file path_follower_component.hpp
 * @brief genie::path_follower_component -- moves its object along a shape,
 *        registered as "PathFollowerComponent" in the "genie" bison namespace.
 */
#pragma once

#include "src/math/vec2.hpp"
#include "src/math/vec3.hpp"
#include "src/scene/component.hpp"
#include "src/scene/shape_fields.hpp"

#include <optional>

namespace bdg::genie {

/**
 * @brief Patrols, moving platforms, saws, camera rails
 *        (spec/74_shapes/DESIGN.md section 3.4, docs/shapes.md).
 *
 * The way is anchored where the object is at its first step: from then on the
 * shape stays there instead of moving with the object it moves. The anchor and
 * what a step leaves for the next are runtime state of this instance: a clone
 * has none, and only save games keep them (`store_progress()`).
 *
 * Advanced by `path_mover`.
 */
class path_follower_component : public shaped_component {
 public:
  enum class end_mode { once, loop, ping_pong };
  enum class turn_mode { none, face, rotate };

  explicit path_follower_component(bison::dynamic&& base) : shaped_component(std::move(base)) {}

  /// @brief Keeps the type; the runtime state is not copied, and
  ///        `"distance"` is the one this one started with.
  bison::dynamic_ptr clone_ptr() const override;

  /// @brief Units per second; negative goes backwards.
  float speed() const {
    return cached_field_or<float>(*this, speed_field_, bison::key_t{"speed"}, 50.0f);
  }
  float wait() const {
    return cached_field_or<float>(*this, wait_field_, bison::key_t{"wait"}, 0.0f);
  }
  float distance() const {
    return cached_field_or<float>(*this, distance_field_, bison::key_t{"distance"}, 0.0f);
  }
  bool playing() const {
    return cached_field_or<bool>(*this, playing_field_, bison::key_t{"playing"}, true);
  }
  end_mode mode() const;
  turn_mode turn() const;

  /// @brief Takes the object's present pose as the anchor and starts again.
  void restart();

  // ── Driven by path_mover ───────────────────────────────────────────────

  /// @brief Anchors the way if it is not yet, where the object is or where a
  ///        loaded game had it.
  void ensure_anchor();
  bool anchored() const {
    return anchor_.has_value();
  }

  /**
   * @brief Goes on by @p dt seconds: `"distance"`, waiting, turning round,
   *        and `"playing"` at the end of a `Once`.
   * @return How often an end was reached.
   */
  int advance(float dt);

  /// @brief The place at `"distance"`, in the scene plane.
  vec2 place() const;
  /// @brief The direction of travel there in the parent's space: the plane's
  ///        y is down, also in a vertical scene.
  vec2 heading() const;

  /// @brief Writes the runtime state into hidden fields for a save game, and
  ///        takes it out again.
  void store_progress();
  void clear_progress();

  transform2d shape_transform() const override;
  float shape_across() const override;
  bool shape_starts_at_object() const override;
  bool shape_has_direction() const override {
    return true;
  }

  /// Set by path_mover while it moves this object's body by velocity: where to.
  std::optional<vec2> driven_to;
  /// The distance path_mover put the object at: another one was set since.
  float placed_at = 0.0f;
  bool warned = false; ///< About a body it cannot move.

 private:
  /// The object's pose, relative to its parent, when it started.
  struct anchor {
    vec3 position;
    float rotation = 0.0f;
    vec2 scale{1.0f, 1.0f};
  };
  std::optional<anchor> pose_now() const;
  /// The next place it stops at, going with @p sign; none when it can go on.
  std::optional<float> next_stop(float from, float sign, bool points) const;

  std::optional<anchor> anchor_;
  float started_at_ = 0.0f; ///< `"distance"` when anchored.
  float waiting_ = 0.0f; ///< Seconds left to stand still.
  bool returning_ = false; ///< A PingPong on its way back.
  bool jump_ = false; ///< A Loop that goes to the other end next.
  bool arrived_ = false; ///< A Once at its end: played again, it starts over.

  mutable bison::field_cache speed_field_;
  mutable bison::field_cache mode_field_;
  mutable bison::field_cache wait_field_;
  mutable bison::field_cache turn_field_;
  mutable bison::field_cache distance_field_;
  mutable bison::field_cache playing_field_;
};

/// @brief Register `"PathFollowerComponent"` in the `"genie"` namespace.
void register_path_follower_component();

} // namespace bdg::genie
