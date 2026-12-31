// MIT License © 2026 Binary Dice Games
/**
 * @file trigger_component.hpp
 * @brief genie::trigger_component -- Box2D sensor shape configuration,
 *        registered as "TriggerComponent" in the "genie" bison namespace.
 */
#pragma once

#include "src/math/vec2.hpp"
#include "src/scene/component.hpp"

namespace bdg::genie {

/**
 * @brief Configures a Box2D sensor shape for the owning `object`
 * (spec/11_physics/DESIGN.md's "Trigger volumes" section). Simulated by
 * `physics_manager` alongside `rigidbody_component`, but tracked independently
 * -- a `trigger_component` needs no `rigidbody_component` on the same object
 * (the common "invisible pickup/zone volume" case), and the two coexist without
 * interfering when both are present on the same object.
 *
 * Fields (registered by `register_trigger_component()`):
 *  - `"shape"` (`key_t`, default `"Box"_key`) -- `"Box"_key`/`"Circle"_key`.
 *  - `"offset"` (`vec2`, default 0, 0) -- the shape's centre in the object's
 *    local space, as on a `rigidbody_component`.
 *  - `"width"`/`"height"` (`float`, default `1.0`) -- box full extents,
 *    matching `rigidbody_component`'s own convention. Ignored unless
 *    `"shape"` is `"Box"_key`.
 *  - `"radius"` (`float`, default `0.5`) -- circle radius. Ignored unless
 *    `"shape"` is `"Circle"_key`.
 *  - `"collision_layer"`/`"collides_with"` (string) -- as on a
 *    `rigidbody_component`.
 *
 * **Holds zero live engine state** -- no `b2BodyId` is ever stored here,
 * the same principle `rigidbody_component` follows for its own live body.
 * `physics_manager` owns the id-keyed map from owning object to live
 * trigger body.
 *
 * **Always a static sensor, one-way position sync.** Unlike a
 * `rigidbody_component`'s `Dynamic`/`Kinematic` body (simulated by Box2D,
 * then synced *back* into `pose_component`), a trigger's own dedicated
 * Box2D body is always `b2_staticBody` and is re-positioned *from* the
 * owning object's `world_transform()` every `physics_manager` sub-step
 * (`b2Body_SetTransform()`, skipped when the transform hasn't actually
 * changed since the last sub-step -- see physics_manager.cpp's own doc
 * comment on why, given `b2Body_SetTransform()`'s "fairly expensive"
 * warning). This is the opposite sync direction from a rigidbody: a
 * trigger volume's authoritative position is always whatever the scene
 * graph says it is (script/animation/editor-driven `pose_component`), never
 * something Box2D's own solver computes -- a trigger has no mass and never
 * "falls" or gets pushed.
 *
 * ## Receiving trigger events
 *
 * Two independent, complementary notification paths fire when a shape
 * enters or exits this trigger's sensor volume (spec/11_physics/DESIGN.md's
 * "Trigger volumes" section):
 *
 * 1. **Direct bison method calls.** `physics_manager` calls
 *    `on_enter`/`on_exit` (params: `"other_id"` (`key_t`)) on *both* the
 *    object carrying this `trigger_component` and the object whose shape
 *    entered/exited it -- via plain `bison::dynamic::call()`, entirely
 *    in-process, no RMI/event_manager involved. An object "receives" the
 *    callback simply by having a method of that name reachable through
 *    `findMethod()` -- either a class-level method (a scripted `object`
 *    subclass registering `on_enter`/`on_exit` via `addMethod()` in its own
 *    `register_*()` function, the same pattern
 *    `object.hpp`'s "Subclassing for scripting/extension" section
 *    documents) or a one-off per-instance method attached directly with
 *    `obj.addMethod("on_enter"_rkey, method{...})`. An object with neither
 *    simply doesn't get called -- `physics_manager` checks `findMethod()`
 *    first, so this is never an error.
 * 2. **`event_manager` channels.** `physics_manager` also publishes
 *    `"trigger_enter"_key`/`"trigger_exit"_key` events through the
 *    session's `event_manager` -- one per side, `source_id` = one object's
 *    id, `params["other_id"]` = the other's, mirroring
 *    `rigidbody_component`'s own `"collision_begin"`/`"collision_end"`
 *    events exactly. This is for code that isn't the object itself (e.g. a
 *    HUD, a quest tracker) but still wants to react to a specific object
 *    entering/exiting a trigger, via `event_manager::subscribe()`.
 */
class trigger_component : public component {
 public:
  explicit trigger_component(bison::dynamic&& base) : component(std::move(base)) {}

  /// @brief Manual `clone_ptr()` override so a `trigger_component` clone
  ///        stays a `trigger_component` (see `component`'s doc comment).
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<trigger_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /// @brief Cached `"offset"` field: the shape's centre, local.
  vec2 offset() const;

  /// @brief Cached `get_as<string>("collision_layer"_key, "")`: the layer it
  ///        is on (`collision_layers`).
  std::string collision_layer() const {
    return cached_field_or<std::string>(*this, collision_layer_field_, bison::key_t{"collision_layer"}, "");
  }
  /// @brief Cached `get_as<string>("collides_with"_key, "")`: the layers it
  ///        touches, comma-separated; empty for every one.
  std::string collides_with() const {
    return cached_field_or<std::string>(*this, collides_with_field_, bison::key_t{"collides_with"}, "");
  }

 private:
  mutable bison::field_cache offset_field_;
  mutable bison::field_cache collision_layer_field_;
  mutable bison::field_cache collides_with_field_;
};

/**
 * @brief Register `trigger_component` as `"TriggerComponent"` in the
 *        `"genie"` bison namespace, with parent `"Component"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_trigger_component();

} // namespace bdg::genie
