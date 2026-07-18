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
 *  - `"depth"` (`float`, default `0`) -- base depth for the deferred
 *    rendering pipeline's geometry pass (DESIGN.md §12). The final
 *    per-pixel depth is this value plus a per-pixel offset sampled from the
 *    material's `depth_texture`, so overlapping quads interleave correctly
 *    via a real depth test instead of draw order. Unlike position/rotation/
 *    scale, this has no dedicated setter: it doesn't affect the XY culling
 *    AABB `layer`'s quad-tree tracks, so there's nothing to mark dirty --
 *    read/write it as a plain field, the same as `mesh_component`'s
 *    `width`/`height`.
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

  /**
   * @brief Sets local position, then marks the owning `layer`'s affected
   * mesh cells dirty: this object's own mesh cells, plus every descendant's
   * in its `"children"` subtree (DESIGN.md §7.3's dirty-propagation rule --
   * a moved parent's world transform change invalidates every descendant's
   * world AABB too).
   *
   * This is the resolution of DESIGN.md §8 item 1: a plain write to
   * `"position_x"`/`"position_y"` (e.g. during deserialization or direct
   * test construction) does **not** trigger dirty-tracking -- use this
   * setter whenever a live scene's quad-tree culling index needs to stay
   * in sync. A no-op (writes the fields, marks nothing dirty) if this
   * component's owning object isn't yet linked to a `layer` (see
   * `object::set_component()`/`layer::link_objects()`).
   */
  void set_position(float x, float y);

  /// @brief Same dirty-tracking contract as `set_position()`, for rotation.
  void set_rotation(float radians);

  /// @brief Same dirty-tracking contract as `set_position()`, for scale.
  void set_scale(float x, float y);

 private:
  /// @brief Looks up this component's owning object (via `component_owner`
  ///        userdata) and its owning layer (via `object_parent` userdata),
  ///        then calls `layer::mark_dirty()`. No-op if either link is
  ///        missing.
  void mark_owner_dirty() const;
};

/**
 * @brief Register `pose_component` as `"PoseComponent"` in the `"genie"`
 *        bison namespace, with parent `"Component"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_pose_component();

} // namespace bdg::genie
