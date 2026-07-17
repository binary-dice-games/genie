// MIT License © 2026 Binary Dice Games
/**
 * @file pose_component.hpp
 * @brief genie::pose_component -- position/rotation/scale component,
 *        registered as "PoseComponent" in the "genie" bison namespace.
 */
#pragma once

#include "src/math/transform2d.hpp"
#include "src/scene/component.hpp"

namespace bdg::genie {

/**
 * @brief Local position, rotation, and scale of an `object`.
 *
 * Fields (registered by `register_pose_component()`):
 *  - `"position_x"`/`"position_y"` (`float`, default `0`) -- local position.
 *  - `"rotation"` (`float`, default `0`) -- local rotation, radians.
 *  - `"scale_x"`/`"scale_y"` (`float`, default `1`) -- local scale.
 *
 * bison's `field` has no `vec2` variant, so position/scale are stored as
 * separate `float` fields, consistently named `*_x`/`*_y` -- do not mix in a
 * packed-vec2 scheme for this (or any other) single-vec2 field elsewhere in
 * the engine (see DESIGN.md §5).
 */
class pose_component : public component {
 public:
  explicit pose_component(bison::dynamic&& base) : component(std::move(base)) {}

  /// @brief Manual `clone_ptr()` override so a `pose_component` clone stays
  ///        a `pose_component` (see `component`'s doc comment).
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<pose_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /// @brief This component's local transform, built from its position/
  ///        rotation/scale fields via `transform2d::from_trs()`.
  transform2d local_transform() const;
};

/**
 * @brief Register `pose_component` as `"PoseComponent"` in the `"genie"`
 *        bison namespace, with parent `"Component"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_pose_component();

} // namespace bdg::genie
