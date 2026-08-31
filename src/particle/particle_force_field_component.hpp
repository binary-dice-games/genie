// MIT License © 2026 Binary Dice Games
/**
 * @file particle_force_field_component.hpp
 * @brief genie::particle_force_field_component -- a uniform "wind" applied
 *        to every live particle, registered as "ParticleForceFieldComponent"
 *        in the "genie" bison namespace.
 */
#pragma once

#include "src/math/vec2.hpp"
#include "src/scene/component.hpp"

namespace bdg::genie {

/**
 * @brief A global, position-independent force ("wind") applied to every
 * live particle every tick, regardless of distance -- unlike
 * `particle_attractor_component` (inherently positional, falls off from a
 * point/line), this component's owning object exists only to hold its
 * fields; its own position/shape play no role.
 *
 * Fields (registered by `register_particle_force_field_component()`):
 *  - `"direction"` (`vec2`, default `{1, 0}`) -- wind direction, normalized
 *    by `particle_manager` each tick (not required to be pre-normalized).
 *  - `"strength"` (`float`, default `50.0`) -- acceleration magnitude along
 *    `"direction"`.
 *  - `"turbulence"` (`float`, default `0.0`) -- optional per-tick random
 *    jitter added on top of the steady directional force, sampled from the
 *    affected particle's own emitter's `seeded_rng` (deterministic and
 *    reproducible, the same source spawn variance already uses).
 *
 * **Holds zero live state** -- a force field is a pure, stateless force
 * source re-evaluated fresh every tick from its own fields, the same
 * "stateless, not tracked across ticks" principle
 * `particle_attractor_component` follows.
 *
 * `direction()`/`strength()`/`turbulence()` are cached read accessors
 * (`component.hpp`'s "Hot field pointer cache" section) --
 * `particle_manager::step_scene()` re-reads all of them from every
 * ParticleForceFieldComponent every tick.
 */
class particle_force_field_component : public component {
 public:
  explicit particle_force_field_component(bison::dynamic&& base) : component(std::move(base)) {}

  /// @brief Manual `clone_ptr()` override so a
  ///        `particle_force_field_component` clone stays a
  ///        `particle_force_field_component` (see `component`'s doc
  ///        comment).
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<particle_force_field_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /// @brief Cached read of `"direction"` via `as_vector<vec2>`.
  vec2 direction() const;
  /// @brief Cached `get_as<float>("strength"_key, 50.0f)`.
  float strength() const { return cached_field_or<float>(*this, strength_field_, bison::key_t{"strength"}, 50.0f); }
  /// @brief Cached `get_as<float>("turbulence"_key, 0.0f)`.
  float turbulence() const {
    return cached_field_or<float>(*this, turbulence_field_, bison::key_t{"turbulence"}, 0.0f);
  }

 private:
  mutable bison::field* direction_field_ = nullptr;
  mutable bison::field* strength_field_ = nullptr;
  mutable bison::field* turbulence_field_ = nullptr;
};

/**
 * @brief Register `particle_force_field_component` as
 *        `"ParticleForceFieldComponent"` in the `"genie"` bison namespace,
 *        with parent `"Component"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_particle_force_field_component();

} // namespace bdg::genie
