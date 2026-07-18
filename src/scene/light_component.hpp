// MIT License © 2026 Binary Dice Games
/**
 * @file light_component.hpp
 * @brief genie::light_component -- a light source, registered as
 *        "LightComponent" in the "genie" bison namespace.
 */
#pragma once

#include "src/scene/component.hpp"

namespace bdg::genie {

/**
 * @brief A light source contributing to the deferred lighting pass
 * (DESIGN.md §12).
 *
 * Fields (registered by `register_light_component()`):
 *  - `"light_type"` (`key_t`, default `"Point"_key`) -- `"Point"_key` or
 *    `"Directional"_key`.
 *  - `"color_r"`/`"color_g"`/`"color_b"` (`float`, default `1.0`) -- light
 *    color, following `material_asset`'s `r`/`g`/`b` convention (no packed
 *    vec3).
 *  - `"intensity"` (`float`, default `1.0`) -- brightness multiplier.
 *  - `"range"` (`float`, default `200.0`) -- world-space attenuation radius;
 *    meaningful only for `"Point"_key`, ignored for `"Directional"_key`.
 *
 * Deliberately no position/direction fields: this component's world
 * position comes from the owning `object`'s `world_transform()`, same as
 * every other component. A directional light's direction is likewise
 * derived, not stored -- applying the object's world transform to the
 * canonical local vector `{0, -1}` via `transform2d::apply_vector()`, so
 * rotating the object aims the light instead of a redundant direction field
 * that could desync from the object's actual pose.
 *
 * Lights are not inserted into `layer`'s `quad_tree<mesh_cell_ref>` (that
 * index is mesh-cell-shaped) and have no spatial index of their own: the
 * deferred lighting pass walks every light in the visible layers each frame
 * via `layer::for_each_descendant()`. A deliberate v1 scope limit, revisited
 * if a scene's light count ever makes that walk a bottleneck.
 */
class light_component : public component {
 public:
  explicit light_component(bison::dynamic&& base) : component(std::move(base)) {}

  /// @brief Manual `clone_ptr()` override so a `light_component` clone stays
  ///        a `light_component` (see `component`'s doc comment).
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<light_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }
};

/**
 * @brief Register `light_component` as `"LightComponent"` in the `"genie"`
 *        bison namespace, with parent `"Component"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_light_component();

} // namespace bdg::genie
