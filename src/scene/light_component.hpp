// MIT License © 2026 Binary Dice Games
/**
 * @file light_component.hpp
 * @brief genie::light_component -- a light source, registered as
 *        "LightComponent" in the "genie" bison namespace.
 */
#pragma once

#include "src/math/color.hpp"
#include "src/math/transform2d.hpp"
#include "src/math/vec2.hpp"
#include "src/scene/component.hpp"

#include <algorithm>
#include <cstdint>

namespace bdg::genie {

/// @brief Where a Point light is: the floor point it stands on and how high
///        above it the light glows.
struct light_placement {
  vec2 floor{};
  float height = 0.0f;
};

/**
 * @brief A light source contributing to the deferred lighting pass
 * (spec/07_rendering/DESIGN.md's "Lighting pass" section).
 *
 * Fields (registered by `register_light_component()`):
 *  - `"light_type"` (`key_t`, default `"Point"_key`) -- `"Point"_key` or
 *    `"Directional"_key`.
 *  - `"color"` (`color3`, a single vector field -- see
 * `spec/02_math/DESIGN.md`, default `{1, 1, 1}`) -- light color.
 *  - `"intensity"` (`float`, default `1.0`) -- brightness multiplier.
 *  - `"range"` (`float`, default `200.0`) -- the outer radius: world-space
 *    attenuation radius; meaningful only for `"Point"_key`.
 *  - `"inner_range"` (`float`, default `0`) -- the inner radius: full
 *    brightness inside it, linear fade to 0 at `"range"`.
 *  - `"outer_angle"`/`"inner_angle"` (degrees, default `360`) -- spot cone
 *    (Unity 2D point light model): full brightness within `inner_angle`,
 *    fading to 0 at `outer_angle`, centered on the object's local `{0, -1}`
 *    (rotate the object to aim it). 360 is an ordinary round point light.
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
 *
 * `light_type()`/`color()`/`intensity()`/`range()` are cached read
 * accessors (`component.hpp`'s "Hot field pointer cache" section) --
 * `render_viewport_deferred()`'s lighting-uniform pack reads all four from
 * every visible LightComponent every frame.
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

  /// @brief Whether the last view lit used this light, which favours it
  ///        again (`select_lights()`). Never serialized.
  bool chosen() const {
    return chosen_;
  }
  void set_chosen(bool chosen) {
    chosen_ = chosen;
  }

  /// @brief Cached `get_as<key_t>("light_type"_key, "Point"_key)`.
  bison::key_t light_type() const {
    return cached_field_or<bison::key_t>(*this, light_type_field_, bison::key_t{"light_type"}, bison::key_t{"Point"});
  }
  /// @brief Cached read of `"color"` via `color3_field_view`.
  color3 color() const;
  /// @brief Cached `get_as<float>("intensity"_key, 1.0f)`.
  float intensity() const {
    return cached_field_or<float>(*this, intensity_field_, bison::key_t{"intensity"}, 1.0f);
  }
  /// @brief Cached `get_as<float>("range"_key, 200.0f)`.
  float range() const { return cached_field_or<float>(*this, range_field_, bison::key_t{"range"}, 200.0f); }
  /// @brief `"inner_range"` (Point only): radius inside which the light is at
  ///        full brightness, clamped to [0, range()]. 0 fades from the center.
  float inner_range() const {
    return std::clamp(
        cached_field_or<float>(*this, inner_range_field_, bison::key_t{"inner_range"}, 0.0f), 0.0f, std::max(range(), 0.0f));
  }
  /// @brief `"outer_angle"` (degrees, Point only): full opening of the spot
  ///        cone, clamped to [0, 360]; 360 is a full circle (no cone).
  float outer_angle() const {
    return std::clamp(cached_field_or<float>(*this, outer_angle_field_, bison::key_t{"outer_angle"}, 360.0f), 0.0f, 360.0f);
  }
  /// @brief `"inner_angle"` (degrees, Point only): opening of the cone at full
  ///        brightness, clamped to [0, outer_angle()].
  float inner_angle() const {
    return std::clamp(cached_field_or<float>(*this, inner_angle_field_, bison::key_t{"inner_angle"}, 360.0f), 0.0f,
        outer_angle());
  }
  /// @brief Whether this Point light is a spot (`outer_angle() < 360`).
  bool is_spot() const { return outer_angle() < 359.99f; }
  /// @brief `"floor_pivot"` (Point only): object-local offset from the light
  ///        (where it glows) down to the point of the floor it stands on.
  vec2 floor_pivot() const;
  /// @brief Resolves floor point and height for an object at @p world: the
  ///        height is the screen distance down to the floor point, at least 1.
  light_placement placement(const transform2d& world) const;
  /// @brief `"cast_shadows"`: whether this light produces shadows
  ///        (spec/33_2d_shadows/DESIGN.md section 5.1). Ambient lights ignore it.
  bool casts_shadows() const {
    return cached_field_or<bool>(*this, cast_shadows_field_, bison::key_t{"cast_shadows"}, false);
  }
  /// @brief `"shadow_range"` (Point only): casters farther than this from the
  ///        light are skipped. 0 means "use `range()`".
  float shadow_range() const {
    return cached_field_or<float>(*this, shadow_range_field_, bison::key_t{"shadow_range"}, 0.0f);
  }
  /// @brief `"shadow_max_length"`: cap on shadow travel, world units.
  float shadow_max_length() const {
    return cached_field_or<float>(*this, shadow_max_length_field_, bison::key_t{"shadow_max_length"}, 128.0f);
  }
  /// @brief `"shadow_strength"` in [0, 1]: how much of the light a shadow removes.
  float shadow_strength() const {
    return cached_field_or<float>(*this, shadow_strength_field_, bison::key_t{"shadow_strength"}, 1.0f);
  }
  /// @brief `"shadow_softness"`: penumbra width in world units, 0 = hard.
  float shadow_softness() const {
    return cached_field_or<float>(*this, shadow_softness_field_, bison::key_t{"shadow_softness"}, 0.0f);
  }
  /// @brief `"occlusion"`: whether occluders block this light
  ///        (spec/50_light_occlusion/DESIGN.md section 3.7). Ambient lights ignore it.
  bool occludes() const { return cached_field_or<bool>(*this, occlusion_field_, bison::key_t{"occlusion"}, false); }
  /// @brief `"occlusion_mask"`: bit mask; only occluders sharing a bit with it block the light.
  uint32_t occlusion_mask() const {
    return static_cast<uint32_t>(cached_field_or<int32_t>(*this, occlusion_mask_field_, bison::key_t{"occlusion_mask"}, 1));
  }
  /// @brief `"occlusion_strength"` in [0, 1]: how much of the light an occluded point loses.
  float occlusion_strength() const {
    return std::clamp(
        cached_field_or<float>(*this, occlusion_strength_field_, bison::key_t{"occlusion_strength"}, 1.0f), 0.0f, 1.0f);
  }
  /// @brief `"occlusion_softness"`: the light's source radius in world units, 0 = hard edges.
  float occlusion_softness() const {
    return std::max(cached_field_or<float>(*this, occlusion_softness_field_, bison::key_t{"occlusion_softness"}, 0.0f), 0.0f);
  }
  /// @brief `"occlusion_max_distance"` (Directional only): occluders farther
  ///        upstream of the view than this are ignored.
  float occlusion_max_distance() const {
    return std::max(
        cached_field_or<float>(*this, occlusion_max_distance_field_, bison::key_t{"occlusion_max_distance"}, 1024.0f), 0.0f);
  }
  /// @brief `"elevation"` (degrees, Directional only) in radians: 0 is a
  ///        purely horizontal light (lights only slopes of a normal map),
  ///        90 shines straight onto the scene (lights flat surfaces fully).
  float elevation_radians() const {
    return cached_field_or<float>(*this, elevation_field_, bison::key_t{"elevation"}, 0.0f) * 0.017453292519943295f;
  }

 private:
  bool chosen_ = false;
  mutable bison::field* light_type_field_ = nullptr;
  mutable bison::field* color_field_ = nullptr;
  mutable bison::field* intensity_field_ = nullptr;
  mutable bison::field* range_field_ = nullptr;
  mutable bison::field* elevation_field_ = nullptr;
  mutable bison::field* inner_range_field_ = nullptr;
  mutable bison::field* inner_angle_field_ = nullptr;
  mutable bison::field* outer_angle_field_ = nullptr;
  mutable bison::field* floor_pivot_field_ = nullptr;
  mutable bison::field* cast_shadows_field_ = nullptr;
  mutable bison::field* shadow_range_field_ = nullptr;
  mutable bison::field* shadow_max_length_field_ = nullptr;
  mutable bison::field* shadow_strength_field_ = nullptr;
  mutable bison::field* shadow_softness_field_ = nullptr;
  mutable bison::field* occlusion_field_ = nullptr;
  mutable bison::field* occlusion_mask_field_ = nullptr;
  mutable bison::field* occlusion_strength_field_ = nullptr;
  mutable bison::field* occlusion_softness_field_ = nullptr;
  mutable bison::field* occlusion_max_distance_field_ = nullptr;
};

/**
 * @brief Register `light_component` as `"LightComponent"` in the `"genie"`
 *        bison namespace, with parent `"Component"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_light_component();

} // namespace bdg::genie
