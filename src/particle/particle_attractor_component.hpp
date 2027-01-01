// MIT License © 2026 Binary Dice Games
/**
 * @file particle_attractor_component.hpp
 * @brief genie::particle_attractor_component -- attracts or repels nearby
 *        particles, registered as "ParticleAttractorComponent" in the
 *        "genie" bison namespace.
 */
#pragma once

#include "src/scene/shape_fields.hpp"

namespace bdg::genie {

/**
 * @brief Pulls (or pushes) particles toward the nearest point of its shape's
 *        outline (spec/73_particle_shapes/DESIGN.md section 3.3).
 *
 * The fields are described in `register_particle_attractor_component()`.
 * Holds no live state: `particle_manager` reads it anew every tick.
 */
class particle_attractor_component : public shaped_component {
 public:
  explicit particle_attractor_component(bison::dynamic&& base) : shaped_component(std::move(base)) {}

  /// @brief Manual `clone_ptr()` override so a `particle_attractor_component`
  ///        clone stays a `particle_attractor_component` (see `component`'s
  ///        doc comment).
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<particle_attractor_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /// @brief Cached `get_as<float>("strength"_key, 100.0f)`.
  float strength() const { return cached_field_or<float>(*this, strength_field_, bison::key_t{"strength"}, 100.0f); }
  /// @brief Cached `get_as<float>("falloff_radius"_key, 200.0f)`.
  float falloff_radius() const {
    return cached_field_or<float>(*this, falloff_radius_field_, bison::key_t{"falloff_radius"}, 200.0f);
  }
  /// @brief Cached `get_as<float>("length"_key, 200.0f)`.
  float length() const { return cached_field_or<float>(*this, length_field_, bison::key_t{"length"}, 200.0f); }
  /// @brief `"length"`, which is in world units, in the object's space.
  float shape_line_length() const override;

 private:
  mutable bison::field_cache strength_field_;
  mutable bison::field_cache falloff_radius_field_;
  mutable bison::field_cache length_field_;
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
