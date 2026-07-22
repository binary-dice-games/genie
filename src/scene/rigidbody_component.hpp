// MIT License © 2026 Binary Dice Games
/**
 * @file rigidbody_component.hpp
 * @brief genie::rigidbody_component -- Box2D body/shape configuration,
 *        registered as "RigidbodyComponent" in the "genie" bison namespace.
 */
#pragma once

#include "src/scene/component.hpp"

#include <cstdint>

namespace bdg::genie {

/**
 * @brief Configures a Box2D rigid body + collider for the owning `object`
 * (DESIGN.md §14.2). Simulated by `physics_manager`.
 *
 * Fields (registered by `register_rigidbody_component()`):
 *  - `"body_type"` (`key_t`, default `"Static"_key`) -- one of
 *    `"Static"_key`/`"Dynamic"_key`/`"Kinematic"_key`, mapped to
 *    `b2BodyType` by `physics_manager`.
 *  - `"shape"` (`key_t`, default `"Box"_key`) -- `"Box"_key`/`"Circle"_key`.
 *  - `"width"`/`"height"` (`float`, default `1.0`) -- box full extents
 *    (matches `mesh_component::"width"/"height"`'s convention; halved by
 *    `physics_manager` for `b2MakeBox()`'s half-extent params). Ignored
 *    unless `"shape"` is `"Box"_key`.
 *  - `"radius"` (`float`, default `0.5`) -- circle radius. Ignored unless
 *    `"shape"` is `"Circle"_key`.
 *  - `"density"` (`float`, default `1.0`), `"friction"` (`float`, default
 *    `0.6`), `"restitution"` (`float`, default `0.0`) -- match Box2D's own
 *    `b2DefaultShapeDef()` defaults.
 *  - `"fixed_rotation"` (`bool`, default `false`) -- maps to
 *    `b2BodyDef::motionLocks.angularZ`.
 *  - `"gravity_scale"` (`float`, default `1.0`).
 *  - `"linear_damping"`/`"angular_damping"` (`float`, default `0.0`).
 *  - `"velocity_x"`/`"velocity_y"` (`float`, default `0.0`) --
 *    **read-only observability**: overwritten every `physics_manager` tick
 *    from `b2Body_GetLinearVelocity()`. A plain write here is inert (see
 *    `set_linear_velocity()` below for the actual command path).
 *  - `"pending_velocity_x"`/`"pending_velocity_y"` (`float`, default `0.0`)
 *    + `"velocity_request_id"` (`int32_t`, default `0`) -- written by
 *    `set_linear_velocity()`.
 *  - `"pending_impulse_x"`/`"pending_impulse_y"` (`float`, default `0.0`)
 *    + `"impulse_request_id"` (`int32_t`, default `0`) -- written by
 *    `apply_linear_impulse()`.
 *
 * **Holds zero live engine state** -- no `b2BodyId` is ever stored here.
 * `physics_manager` owns the id-keyed map from owning object to live body,
 * the same principle `audio_source` established for its live `ma_sound`
 * (DESIGN.md §13.3): a live body is mutable, per-session runtime state, not
 * a re-derivable cache, so it cannot safely ride along as a component
 * member.
 *
 * **Commands, not direct calls.** `set_linear_velocity()`/
 * `apply_linear_impulse()` only write plain fields and bump a monotonic
 * request id -- mirroring `audio_source::"play_request_id"` -- rather than
 * touching Box2D directly. Box2D is not internally thread-safe (unlike
 * miniaudio), so no `b2*` call may happen outside `physics_manager::tick()`
 * (DESIGN.md §14.3); `tick()` detects a new request id since it last looked
 * and applies the pending value then.
 */
class rigidbody_component : public component {
 public:
  explicit rigidbody_component(bison::dynamic&& base) : component(std::move(base)) {}

  /// @brief Manual `clone_ptr()` override so a `rigidbody_component` clone
  ///        stays a `rigidbody_component` (see `component`'s doc comment).
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<rigidbody_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /// @brief Request an authoritative linear velocity override, applied by
  ///        `physics_manager` on its next tick via `b2Body_SetLinearVelocity()`.
  ///        Writes `"pending_velocity_x"/"pending_velocity_y"` and bumps
  ///        `"velocity_request_id"`.
  void set_linear_velocity(float x, float y);

  /// @brief Request a one-shot linear impulse, applied by `physics_manager`
  ///        on its next tick via `b2Body_ApplyLinearImpulseToCenter()`.
  ///        Writes `"pending_impulse_x"/"pending_impulse_y"` and bumps
  ///        `"impulse_request_id"`.
  void apply_linear_impulse(float x, float y);
};

/**
 * @brief Register `rigidbody_component` as `"RigidbodyComponent"` in the
 *        `"genie"` bison namespace, with parent `"Component"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_rigidbody_component();

} // namespace bdg::genie
