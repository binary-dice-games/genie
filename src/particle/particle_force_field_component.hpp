// MIT License © 2026 Binary Dice Games
/**
 * @file particle_force_field_component.hpp
 * @brief genie::particle_force_field_component -- a uniform "wind" applied
 *        to every live particle, registered as "ParticleForceFieldComponent"
 *        in the "genie" bison namespace.
 */
#pragma once

#include "src/math/vec2.hpp"
#include "src/scene/shape_fields.hpp"

namespace bdg::genie {

/**
 * @brief Wind for particles: everywhere (`"shape"` is `"Global"`, the
 *        default), or inside an area (spec/73_particle_shapes/DESIGN.md
 *        section 3.2).
 *
 * The fields are described in `register_particle_force_field_component()`.
 * Holds no live state: `particle_manager` reads it anew every tick.
 */
class particle_force_field_component : public shaped_component {
 public:
  explicit particle_force_field_component(bison::dynamic&& base) : shaped_component(std::move(base)) {}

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
  /// @brief Distance inside the edge, in the object's space, over which the
  ///        wind rises to full strength.
  float falloff() const { return cached_field_or<float>(*this, falloff_field_, bison::key_t{"falloff"}, 0.0f); }
  /// @brief Whether `"direction"` turns with the object.
  bool local_direction() const {
    return cached_field_or<bison::key_t>(*this, direction_space_field_, bison::key_t{"direction_space"}, {}).id ==
        bison::key_t{"Local"}.id;
  }

 private:
  mutable bison::field_cache falloff_field_;
  mutable bison::field_cache direction_space_field_;
  mutable bison::field_cache direction_field_;
  mutable bison::field_cache strength_field_;
  mutable bison::field_cache turbulence_field_;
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
