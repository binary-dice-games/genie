// MIT License © 2026 Binary Dice Games
/**
 * @file particle_attractor_component.hpp
 * @brief genie::particle_attractor_component -- attracts or repels nearby
 *        particles, registered as "ParticleAttractorComponent" in the
 *        "genie" bison namespace.
 */
#pragma once

#include "src/scene/component.hpp"

namespace bdg::genie {

/**
 * @brief A point or line force source that pulls (or pushes) every live
 * particle within its `"falloff_radius"` toward (or away from) it, applied
 * by `particle_manager` each tick (DESIGN.md -- particle subsystem).
 *
 * Fields (registered by `register_particle_attractor_component()`):
 *  - `"shape"` (`key_t`, default `"Point"_key`) -- `"Point"_key` (a single
 *    point, this object's own world position) or `"Line"_key` (a segment
 *    starting at this object's world position, extending `"length"` world
 *    units along its local +X direction).
 *  - `"strength"` (`float`, default `100.0`) -- force magnitude at zero
 *    distance. Positive attracts; negative repels.
 *  - `"falloff_radius"` (`float`, default `200.0`) -- linear falloff to
 *    zero force at this distance from the point/segment.
 *  - `"length"` (`float`, default `200.0`) -- `"Line"_key` shape only: how
 *    far the segment extends along local +X. Ignored for `"Point"_key`.
 *
 * Uses this object's own `pose_component`/`world_transform()` for
 * position -- no duplicate position fields, mirroring `rigidbody_component`'s
 * identical "reuse pose_component, don't duplicate position" convention.
 *
 * **Holds zero live state** -- an attractor is a pure, stateless force
 * source re-evaluated fresh every tick from its own fields and world
 * transform; `particle_manager` never tracks attractors across ticks the
 * way it tracks emitters' live particle pools.
 *
 * `shape()`/`strength()`/`falloff_radius()`/`length()` are cached read
 * accessors (`component.hpp`'s "Hot field pointer cache" section) --
 * `particle_manager::step_scene()` re-reads all of them from every
 * ParticleAttractorComponent every tick.
 */
class particle_attractor_component : public component {
 public:
  explicit particle_attractor_component(bison::dynamic&& base) : component(std::move(base)) {}

  /// @brief Manual `clone_ptr()` override so a `particle_attractor_component`
  ///        clone stays a `particle_attractor_component` (see `component`'s
  ///        doc comment).
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<particle_attractor_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /// @brief Cached `get_as<key_t>("shape"_key, "Point"_key)`.
  bison::key_t shape() const {
    return cached_field_or<bison::key_t>(*this, shape_field_, bison::key_t{"shape"}, bison::key_t{"Point"});
  }
  /// @brief Cached `get_as<float>("strength"_key, 100.0f)`.
  float strength() const { return cached_field_or<float>(*this, strength_field_, bison::key_t{"strength"}, 100.0f); }
  /// @brief Cached `get_as<float>("falloff_radius"_key, 200.0f)`.
  float falloff_radius() const {
    return cached_field_or<float>(*this, falloff_radius_field_, bison::key_t{"falloff_radius"}, 200.0f);
  }
  /// @brief Cached `get_as<float>("length"_key, 200.0f)`.
  float length() const { return cached_field_or<float>(*this, length_field_, bison::key_t{"length"}, 200.0f); }

 private:
  mutable bison::field* shape_field_ = nullptr;
  mutable bison::field* strength_field_ = nullptr;
  mutable bison::field* falloff_radius_field_ = nullptr;
  mutable bison::field* length_field_ = nullptr;
};

/**
 * @brief Register `particle_attractor_component` as
 *        `"ParticleAttractorComponent"` in the `"genie"` bison namespace,
 *        with parent `"Component"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_particle_attractor_component();

} // namespace bdg::genie
