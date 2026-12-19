// MIT License © 2026 Binary Dice Games
/**
 * @file pose_component.hpp
 * @brief genie::pose_component -- position/rotation/scale component,
 *        registered as "PoseComponent" in the "genie" bison namespace.
 */
#pragma once

#include "src/math/transform2d.hpp"
#include "src/math/vec3.hpp"
#include "src/scene/component.hpp"

namespace bdg::genie {

/**
 * @brief Local position, rotation, and scale of an `object`.
 *
 * Fields (registered by `register_pose_component()`):
 *  - `"position"` (`vec3`, a single vector field -- see
 *    `spec/02_math/DESIGN.md`, default `{0, 0, 0}`) -- local position in
 *    world units: `x` sideways, `y` depth on the floor, `z` height
 *    (spec/56_scene_grid/DESIGN.md 3.2). Rotation and scale act on `(x, y)`;
 *    `z` only adds along the parent chain. A two-component value (older
 *    content) reads as `z = 0`.
 *  - `"rotation"` (`float`, default `0`) -- local rotation, radians.
 *  - `"scale"` (`vec2`, a single vector field, default `{1, 1}`) -- local
 *    scale.
 *  - `"depth"` (`float`, default `0`) -- the sort key of a layer whose
 *    `"sort_mode"` is `"Depth"`: larger is further back and drawn first
 *    (`sort_cells()`, spec/28_unified_deferred_rendering/DESIGN.md section
 *    3.5). On a light it is the light's height above the scene plane. There
 *    is no depth buffer: draw order alone decides overlap. Unlike
 *    position/rotation/scale, this has no dedicated setter:
 *    it doesn't affect the XY culling AABB `layer`'s quad-tree tracks, so
 *    there's nothing to mark dirty -- write it as a plain field, the same as
 *    `sprite_component`'s `width`/`height`; read it via the cached `depth()`
 *    accessor below.
 *  - `"sort_order"` (`int32_t`, default `0`) -- primary sort key in a
 *    layer whose `"sort_mode"` is not `"Depth"`: higher is drawn in front.
 *    Among a group's children it orders them before hierarchy order
 *    (spec/27_sprite_sorting/DESIGN.md section 3.2).
 *  - `"sort_offset"` (`vec2`, default `{0, 0}`) -- local-space offset from
 *    the object origin to its sort point (`genie::sort_point()` in
 *    `sort_order.hpp`).
 *
 * Per the vector-field decision in spec/01_core_architecture/DESIGN.md's
 * "Architectural decisions" section, a vector-shaped value is always one field,
 * not one field per component -- `position`/`scale` are accessed via
 * `field_vector_view`/`vec2_field_view` (`src/math/field_vector_view.hpp`).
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
  ///        rotation/scale fields via `transform2d::from_trs()`. Not `const`:
  ///        `vec2_field_view` needs a mutable `bison::field&` to coerce an
  ///        unset "position"/"scale" field to a zero-initialized vec2 on
  ///        first access (see `spec/02_math/DESIGN.md`).
  transform2d local_transform();

  /**
   * @brief Sets local position, then marks the owning `layer`'s affected
   * mesh cells dirty: this object's own mesh cells, plus every descendant's
   * in its `"children"` subtree (the dirty-propagation rule in
   * spec/07_rendering/DESIGN.md's "Quad-tree culling" section -- a moved
   * parent's world transform change invalidates every descendant's world AABB
   * too).
   *
   * This is the resolution documented in spec/04_scene_graph/DESIGN.md's "Core
   * types" section: a plain write to `"position"` (e.g. during deserialization
   * or direct test construction) does **not** trigger dirty-tracking -- use
   * this setter whenever a live scene's quad-tree culling index needs to stay
   * in sync. A no-op (writes the fields, marks nothing dirty) if this
   * component's owning object isn't yet linked to a `layer` (see
   * `object::set_component()`/`layer::link_objects()`).
   */
  void set_position(float x, float y);

  /// @brief Sets all three coordinates, with `set_position()`'s dirty
  ///        tracking.
  void set_position(float x, float y, float z);

  /// @brief Sets the height `z` (world units), keeping `x` and `y`. Height
  ///        does not move the object in the culling index.
  void set_z(float z);

  /// @brief Local height `z` (world units, default 0).
  float z() const { return position().z; }

  /// @brief Same dirty-tracking contract as `set_position()`, for rotation.
  void set_rotation(float radians);

  /// @brief Same dirty-tracking contract as `set_position()`, for scale.
  void set_scale(float x, float y);

  /// @brief `"position"` (default `{0, 0, 0}`), read without writing.
  vec3 position() const;

  /// @brief Local translation added when drawing only, never serialized:
  ///        smooths predicted motion (spec/46_network_prediction section 4).
  ///        `local_transform()`, collision and picking ignore it.
  vec2 draw_offset() const { return draw_offset_; }
  /// @brief Same dirty-tracking contract as `set_position()`.
  void set_draw_offset(vec2 offset) {
    if (offset.x == draw_offset_.x && offset.y == draw_offset_.y)
      return;
    draw_offset_ = offset;
    mark_owner_dirty();
  }

  /// @brief Cached `get_as<float>("depth"_key, 0.0f)`. Read for every object
  ///        carrying a `PoseComponent` on (nearly) every render pass -- see
  ///        `component.hpp`'s "Hot field pointer cache" section.
  float depth() const { return cached_field_or<float>(*this, depth_field_, bison::key_t{"depth"}, 0.0f); }

  /// @brief Cached `"sort_order"` (default `0`).
  int32_t sort_order() const {
    return cached_field_or<int32_t>(*this, sort_order_field_, bison::key_t{"sort_order"}, 0);
  }

  /// @brief `"sort_offset"` (default `{0, 0}`), read without writing.
  vec2 sort_offset() const;

 private:
  /// @brief Looks up this component's owning object (via `component_owner`
  ///        userdata) and its owning layer (via `object_parent` userdata),
  ///        then calls `layer::mark_dirty()`. No-op if either link is
  ///        missing.
  void mark_owner_dirty() const;

  vec2 draw_offset_{0.0f, 0.0f};

  // Hot field pointer cache (component.hpp) for local_transform()/depth()/
  // the set_*() setters -- position/rotation/scale/depth are read or
  // written on (nearly) every frame for every object in the scene.
  mutable bison::field* position_field_ = nullptr;
  mutable bison::field* rotation_field_ = nullptr;
  mutable bison::field* scale_field_ = nullptr;
  mutable bison::field* depth_field_ = nullptr;
  mutable bison::field* sort_order_field_ = nullptr;
  mutable bison::field* sort_offset_field_ = nullptr;
};

/**
 * @brief Register `pose_component` as `"PoseComponent"` in the `"genie"`
 *        bison namespace, with parent `"Component"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_pose_component();

} // namespace bdg::genie
