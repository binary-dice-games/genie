// MIT License © 2026 Binary Dice Games
/**
 * @file rigidbody_component.hpp
 * @brief genie::rigidbody_component -- Box2D body/shape configuration,
 *        registered as "RigidbodyComponent" in the "genie" bison namespace.
 */
#pragma once

#include "src/math/vec2.hpp"
#include "src/scene/component.hpp"

#include <cstdint>

namespace bdg::genie {

/**
 * @brief Configures a Box2D rigid body + collider for the owning `object`
 * (spec/11_physics/DESIGN.md's "`rigidbody_component`" section). Simulated by
 * `physics_manager`.
 *
 * Fields (registered by `register_rigidbody_component()`):
 *  - `"body_type"` (`key_t`, default `"Static"_key`) -- one of
 *    `"Static"_key`/`"Dynamic"_key`/`"Kinematic"_key`, mapped to
 *    `b2BodyType` by `physics_manager`.
 *  - `"shape"` (`key_t`, default `"Box"_key`) -- `"Box"_key`/`"Circle"_key`/
 *    `"Sprite"_key` (the shown atlas image's collider on the object's
 *    `SpriteComponent` quad, spec/27_sprite_sorting/DESIGN.md section 3.7;
 *    the body waits for the atlas to load, and falls back to `"Box"` when
 *    the image has no collider).
 *  - `"offset"` (`vec2`, default `{0, 0}`) -- collider centre relative to the
 *    object origin, in object-local space (scaled with the object).
 *  - `"width"`/`"height"` (`float`, default `1.0`) -- box full extents
 *    (matches `sprite_component::"width"/"height"`'s convention; halved by
 *    `physics_manager` for `b2MakeBox()`'s half-extent params). Ignored
 *    unless `"shape"` is `"Box"_key`.
 *  - `"radius"` (`float`, default `0.5`) -- circle radius. Ignored unless
 *    `"shape"` is `"Circle"_key`.
 *  - `"density"` (`float`, default `1.0`), `"friction"` (`float`, default
 *    `0.6`), `"restitution"` (`float`, default `0.0`) -- match Box2D's own
 *    `b2DefaultShapeDef()` defaults.
 *  - `"restitution_combine"` (`key_t`, default `"Maximum"_key`) -- how two
 *    touching bodies' restitutions make one: `"Maximum"_key`/`"Average"_key`/
 *    `"Multiply"_key`/`"Minimum"_key`. When the two differ, the later one in
 *    that list is used, so any choice beats the default.
 *  - `"linear_friction"` (`float`, default `0.0`) -- speed lost each second,
 *    in world units per second, whatever the speed: a body rolling or sliding
 *    on the ground of a top-down scene. Damping takes a share instead.
 *  - `"collision_layer"` (string) and `"collides_with"` (string, comma-separated)
 *    -- the layer it is on and those it touches, named by the project setting
 *    `physics.layers` (spec/11_physics/DESIGN.md's "Collision layers"). Two
 *    shapes touch when each one's list has the other's layer.
 *  - `"fixed_rotation"` (`bool`, default `false`) -- maps to
 *    `b2BodyDef::motionLocks.angularZ`.
 *  - `"gravity_scale"` (`float`, default `1.0`).
 *  - `"linear_damping"`/`"angular_damping"` (`float`, default `0.0`).
 *  - `"velocity"` (`vec2`, a single vector field -- see
 *    `spec/02_math/DESIGN.md`, default `{0, 0}`) --
 *    **read-only observability**: overwritten every `physics_manager` step
 *    from `b2Body_GetLinearVelocity()`, and by `set_linear_velocity()`, so
 *    that it reads back at once. A plain write here is inert (see
 *    `set_linear_velocity()` below for the actual command path).
 *  - `"pending_velocity"` (`vec2`, default `{0, 0}`) + `"velocity_request_id"`
 *    (`int32_t`, default `0`) -- written by `set_linear_velocity()`.
 *  - `"pending_impulse"` (`vec2`, default `{0, 0}`) + `"impulse_request_id"`
 *    (`int32_t`, default `0`) -- written by `apply_linear_impulse()`.
 *  - `"pending_position"` (`vec2`, default `{0, 0}`) + `"position_request_id"`
 *    (`int32_t`, default `0`) -- written by `teleport()`.
 *
 * `density()`/`friction()`/`restitution()`/`gravity_scale()`/
 * `linear_damping()`/`angular_damping()`/`fixed_rotation()`/
 * `velocity_request_id()`/`impulse_request_id()`/`pending_velocity()`/
 * `pending_impulse()` are cached read accessors (`component.hpp`'s "Hot
 * field pointer cache" section) -- `physics_manager::resync_body()` re-reads
 * all nine scalar ones from every RigidbodyComponent on every fixed Box2D
 * sub-step (up to `kSubStepCount` per tick), not just once at body creation.
 * `observe_velocity()` is the cached-write counterpart for `"velocity"`,
 * called once per Dynamic/Kinematic body every step. `"body_type"`/
 * `"shape"`/`"width"`/`"height"`/`"radius"` are read only once, at body
 * creation, so they stay plain `get_as()` calls in `physics_manager.cpp`.
 *
 * **Holds zero live engine state** -- no `b2BodyId` is ever stored here.
 * `physics_manager` owns the id-keyed map from owning object to live body,
 * the same principle `audio_source` established for its live `ma_sound`
 * (spec/10_audio/DESIGN.md's "`audio_source`" section): a live body is mutable,
 * per-session runtime state, not a re-derivable cache, so it cannot safely ride
 * along as a component member.
 *
 * **Commands, not direct calls.** `set_linear_velocity()`/
 * `apply_linear_impulse()` only write plain fields and bump a monotonic
 * request id -- mirroring `audio_source::"play_request_id"` -- rather than
 * touching Box2D directly. Box2D is not internally thread-safe (unlike
 * miniaudio), so no `b2*` call may happen outside `physics_manager::tick()`
 * (spec/11_physics/DESIGN.md's "`physics_manager`" section); `tick()` detects a
 * new request id since it last looked and applies the pending value then.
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
  ///        Writes `"pending_velocity"` and bumps `"velocity_request_id"`;
  ///        `"velocity"` reads as the new value at once.
  void set_linear_velocity(float x, float y);

  /// @brief Request a one-shot linear impulse, applied by `physics_manager`
  ///        on its next tick via `b2Body_ApplyLinearImpulseToCenter()`.
  ///        Writes `"pending_impulse"` and bumps `"impulse_request_id"`.
  void apply_linear_impulse(float x, float y);

  /// @brief Request to put the body at world position (@p x, @p y), applied
  ///        by `physics_manager` on its next step. It keeps its velocity and
  ///        does not touch what lies between. A `Dynamic` body ignores a
  ///        changed pose, since physics writes that; before the body exists
  ///        (the object's first step), set the pose instead.
  void teleport(float x, float y);

  /// @brief Writes the last-synced linear velocity `physics_manager`
  ///        observed via `b2Body_GetLinearVelocity()`, once per Dynamic/
  ///        Kinematic body every physics step. The cached-write counterpart
  ///        to `set_linear_velocity()`'s own writes to `"pending_velocity"`.
  void observe_velocity(float x, float y);

  /// @brief Cached `get_as<float>("density"_key, 1.0f)`.
  float density() const { return cached_field_or<float>(*this, density_field_, bison::key_t{"density"}, 1.0f); }
  /// @brief Cached `get_as<float>("friction"_key, 0.6f)`.
  float friction() const { return cached_field_or<float>(*this, friction_field_, bison::key_t{"friction"}, 0.6f); }
  /// @brief Cached `get_as<float>("restitution"_key, 0.0f)`.
  float restitution() const {
    return cached_field_or<float>(*this, restitution_field_, bison::key_t{"restitution"}, 0.0f);
  }
  /// @brief Cached `get_as<float>("gravity_scale"_key, 1.0f)`.
  float gravity_scale() const {
    return cached_field_or<float>(*this, gravity_scale_field_, bison::key_t{"gravity_scale"}, 1.0f);
  }
  /// @brief Cached `get_as<float>("linear_damping"_key, 0.0f)`.
  float linear_damping() const {
    return cached_field_or<float>(*this, linear_damping_field_, bison::key_t{"linear_damping"}, 0.0f);
  }
  /// @brief Cached `get_as<float>("linear_friction"_key, 0.0f)`.
  float linear_friction() const {
    return cached_field_or<float>(*this, linear_friction_field_, bison::key_t{"linear_friction"}, 0.0f);
  }
  /// @brief Cached `get_as<key_t>("restitution_combine"_key, "Maximum"_key)`.
  bison::key_t restitution_combine() const {
    return cached_field_or<bison::key_t>(
        *this, restitution_combine_field_, bison::key_t{"restitution_combine"}, bison::key_t{"Maximum"});
  }
  /// @brief Cached `get_as<float>("angular_damping"_key, 0.0f)`.
  float angular_damping() const {
    return cached_field_or<float>(*this, angular_damping_field_, bison::key_t{"angular_damping"}, 0.0f);
  }
  /// @brief Cached `get_as<bool>("fixed_rotation"_key, false)`.
  bool fixed_rotation() const {
    return cached_field_or<bool>(*this, fixed_rotation_field_, bison::key_t{"fixed_rotation"}, false);
  }
  /// @brief Cached `get_as<key_t>("body_type"_key, "Static"_key)`; read by
  ///        `physics_manager` for every body on every step.
  bison::key_t body_type() const {
    return cached_field_or<bison::key_t>(*this, body_type_field_, bison::key_t{"body_type"}, bison::key_t{"Static"});
  }
  /// @brief Cached `get_as<int32_t>("velocity_request_id"_key, 0)`.
  std::int32_t velocity_request_id() const {
    return cached_field_or<std::int32_t>(*this, velocity_request_id_field_, bison::key_t{"velocity_request_id"}, 0);
  }
  /// @brief Cached `get_as<int32_t>("impulse_request_id"_key, 0)`.
  std::int32_t impulse_request_id() const {
    return cached_field_or<std::int32_t>(*this, impulse_request_id_field_, bison::key_t{"impulse_request_id"}, 0);
  }
  /// @brief Cached `get_as<int32_t>("position_request_id"_key, 0)`.
  std::int32_t position_request_id() const {
    return cached_field_or<std::int32_t>(*this, position_request_id_field_, bison::key_t{"position_request_id"}, 0);
  }
  /// @brief Cached read of `"offset"` (collider centre in object-local space).
  vec2 offset() const;
  /// @brief Cached read of `"pending_velocity"` via `vec2_field_view`.
  vec2 pending_velocity() const;
  /// @brief Cached read of `"pending_impulse"` via `vec2_field_view`.
  vec2 pending_impulse() const;
  /// @brief Cached read of `"pending_position"` via `vec2_field_view`.
  vec2 pending_position() const;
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
  mutable bison::field_cache collision_layer_field_;
  mutable bison::field_cache collides_with_field_;
  mutable bison::field_cache offset_field_;
  mutable bison::field_cache body_type_field_;
  mutable bison::field_cache density_field_;
  mutable bison::field_cache friction_field_;
  mutable bison::field_cache restitution_field_;
  mutable bison::field_cache gravity_scale_field_;
  mutable bison::field_cache linear_damping_field_;
  mutable bison::field_cache angular_damping_field_;
  mutable bison::field_cache fixed_rotation_field_;
  mutable bison::field_cache velocity_field_;
  mutable bison::field_cache pending_velocity_field_;
  mutable bison::field_cache velocity_request_id_field_;
  mutable bison::field_cache pending_impulse_field_;
  mutable bison::field_cache impulse_request_id_field_;
  mutable bison::field_cache linear_friction_field_;
  mutable bison::field_cache restitution_combine_field_;
  mutable bison::field_cache pending_position_field_;
  mutable bison::field_cache position_request_id_field_;
};

/**
 * @brief Register `rigidbody_component` as `"RigidbodyComponent"` in the
 *        `"genie"` bison namespace, with parent `"Component"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_rigidbody_component();

} // namespace bdg::genie
