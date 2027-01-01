// MIT License © 2026 Binary Dice Games
/**
 * @file particle_emitter_component.hpp
 * @brief genie::particle_emitter_component -- emits particles simulated by
 *        `particle_manager`, registered as "ParticleEmitterComponent" in the
 *        "genie" bison namespace.
 */
#pragma once

#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_ref.hpp"
#include "src/math/color.hpp"
#include "src/math/curve.hpp"
#include "src/math/field_array_view.hpp"
#include "src/math/rect.hpp"
#include "src/math/vec2.hpp"
#include "src/scene/shape_fields.hpp"
#include "src/scene/texture_filter_field.hpp"

#include <memory>
#include <optional>
#include <span>
#include <string>
#include <utility>

namespace bdg::genie {

/**
 * @brief Marks a `std::vector<float>` field as a flat `(time, value...)`
 * keyframe curve the Inspector should stamp a `"CurveEditor"` widget for
 * (milestone (g)) instead of the generic comma-text editor every other
 * `std::vector<float>` field gets.
 *
 * Carries every display/interaction hint the widget needs, set once per
 * field at registration time (not auto-derived from the field's current
 * keyframes -- auto-fit would rescale the plot while a user is actively
 * dragging, which reads as broken). `domain_max`/`value_min`/`value_max`
 * bound the widget's visible plot area only, not the underlying data: a
 * keyframe authored outside this range (e.g. by editing the field some
 * other way) simply isn't reachable by dragging in the visible area --
 * accepted as a known v1 limitation, not fixed here.
 */
class ParticleCurve : public bison::attribute {
 public:
  ParticleCurve(curve_interpolation mode, int32_t value_components, float domain_max, float value_min, float value_max)
      : mode_(mode),
        value_components_(value_components),
        domain_max_(domain_max),
        value_min_(value_min),
        value_max_(value_max) {}

  /// @brief Matches the interpolation the field is actually evaluated with
  ///        at runtime (`particle_manager.cpp`'s hardcoded per-field choice)
  ///        -- kept here too so the drawn curve visually matches it.
  curve_interpolation mode() const { return mode_; }

  /// @brief Value channels per keyframe, excluding time -- 1 for
  ///        `"frame_curve"`, 4 for `"tint_curve"` (r,g,b,a).
  int32_t value_components() const { return value_components_; }

  /// @brief The widget's visible time-axis range, `[0, domain_max]`.
  float domain_max() const { return domain_max_; }

  /// @brief The widget's visible value-axis range.
  float value_min() const { return value_min_; }
  float value_max() const { return value_max_; }

 private:
  curve_interpolation mode_;
  int32_t value_components_;
  float domain_max_;
  float value_min_;
  float value_max_;
};

/**
 * @brief Emits particles from a shape, simulated by `particle_manager`
 *        (spec/19_particles/DESIGN.md, spec/73_particle_shapes/DESIGN.md).
 *
 * The fields and their meaning are in `register_particle_emitter_component()`
 * and in docs/particles.md. Most "value with variance" fields are a `vec2`
 * (min, max), sampled once per particle.
 *
 * Holds no live particles: `particle_manager` owns the pools. What a method
 * asks for (`play()`, `burst()`) waits here for the manager's next tick, as
 * the impulses of a body do.
 */
class particle_emitter_component : public shaped_component {
 public:
  explicit particle_emitter_component(bison::dynamic&& base) : shaped_component(std::move(base)) {}

  /// @brief Manual `clone_ptr()` override so a `particle_emitter_component`
  ///        clone stays a `particle_emitter_component` (see `component`'s
  ///        doc comment).
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<particle_emitter_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /// @brief Set the `"image"` reference and invalidate the cached
  ///        `atlas_asset` pointer -- mirrors
  ///        `animated_sprite_component::set_image()`.
  void set_image(const std::string& reference, asset_manager& manager);

  /// @brief The `atlas_asset` named by the part of `"image"` before `#`,
  ///        resolving and caching it via @p manager on first access --
  ///        mirrors `animated_sprite_component::resolved_atlas()` exactly.
  /// @return The resolved asset, or `nullptr` if `"image"` is empty, has no
  ///         `#`, or the atlas path doesn't resolve.
  atlas_asset* resolved_atlas(asset_manager& manager);

  /// @brief `"image"`'s `"sprite_animation"`, or the image itself without
  ///        one, resolved as `animated_sprite_component::source()`.
  const atlas_ref& source(asset_manager& manager);

  /// @brief The base image name (the part of `"image"` after `#`).
  std::string base_name() const;

  /// @brief The atlas path (the part of `"image"` before `#`).
  std::string atlas_path() const;

  /// @brief What methods asked for since the manager's last tick.
  struct requests {
    bool start = false;
    bool stop = false;
    bool clear = false;
    int32_t burst = 0;
  };
  /// @brief Begins a cycle anew: its burst, then its spawn rate.
  void play();
  /// @brief Ends the cycle; @p clear also removes the particles in the air.
  void stop(bool clear = false);
  /// @brief Adds @p count particles at the next tick, also while stopped.
  void burst(int32_t count);
  /// @brief The manager's: takes what was asked for.
  requests take_requests() { return std::exchange(requests_, {}); }
  /// @brief Writes `"playing"`.
  void set_playing(bool playing);

  /// @brief Upright unless it lies flat on the ground.
  bool shape_upright() const override { return !flat_on_ground() && shaped_component::shape_upright(); }

  /// @brief `"emit_from"` is `Edge`.
  bool from_edge() const { return key_is(emit_from_field_, "emit_from", "Edge"); }
  /// @brief `"emit_direction"` is `Outward`.
  bool outward() const { return key_is(emit_direction_field_, "emit_direction", "Outward"); }
  /// @brief Particles (min, max) born when a cycle starts.
  vec2 burst_count() const { return pair(burst_count_field_, "burst_count"); }
  float duration() const { return number(duration_field_, "duration", 0.0f); }
  bool loop() const { return cached_field_or<bool>(*this, loop_field_, bison::key_t{"loop"}, true); }
  bool destroy_when_done() const {
    return cached_field_or<bool>(*this, destroy_when_done_field_, bison::key_t{"destroy_when_done"}, false);
  }
  /// @brief `"curve_time"` is `Life`: 0 at birth, 1 at death.
  bool curves_over_life() const { return key_is(curve_time_field_, "curve_time", "Life"); }
  /// @brief (time, factor) pairs; empty = 1.
  std::span<const vec2> size_curve() const;
  vec2 rotation_degrees() const { return pair(rotation_degrees_field_, "rotation_degrees"); }
  vec2 spin_degrees() const { return pair(spin_degrees_field_, "spin_degrees"); }
  bool align_to_velocity() const {
    return cached_field_or<bool>(*this, align_to_velocity_field_, bison::key_t{"align_to_velocity"}, false);
  }
  vec2 gravity() const { return pair(gravity_field_, "gravity"); }
  float drag() const { return number(drag_field_, "drag", 0.0f); }
  float force_influence() const { return number(force_influence_field_, "force_influence", 1.0f); }

  /// @brief Cached `"texture_filter"`: how the particle images are sampled; none
  ///        (`"Inherit"`): as the layer says (spec/73_texture_filtering).
  std::optional<genie::texture_filter> filter() const {
    return texture_filter_of(*this, texture_filter_field_);
  }

  /// @brief Cached `get_as<bool>("playing"_key, true)`.
  bool playing() const { return cached_field_or<bool>(*this, playing_field_, bison::key_t{"playing"}, true); }
  /// @brief Cached `get_as<float>("spawn_rate"_key, 10.0f)`.
  float spawn_rate() const {
    return cached_field_or<float>(*this, spawn_rate_field_, bison::key_t{"spawn_rate"}, 10.0f);
  }
  /// @brief Cached `get_as<int32_t>("max_particles"_key, 500)`.
  std::int32_t max_particles() const {
    return cached_field_or<std::int32_t>(*this, max_particles_field_, bison::key_t{"max_particles"}, 500);
  }
  /// @brief Cached `get_as<float>("initial_direction_spread_degrees"_key, 0.0f)`.
  float initial_direction_spread_degrees() const {
    return cached_field_or<float>(
        *this, initial_direction_spread_degrees_field_, bison::key_t{"initial_direction_spread_degrees"}, 0.0f);
  }
  /// @brief Cached `(min, max)` read of `"initial_speed"` via `as_vector<vec2>`.
  vec2 initial_speed() const;
  /// @brief Cached `(min, max)` read of `"life"` via `as_vector<vec2>`.
  vec2 life() const;
  /// @brief Cached `(min, max)` read of `"size"` via `as_vector<vec2>`.
  vec2 size() const;
  /// @brief Cached read of `"tint_min"` via `as_vector<color4>`.
  color4 tint_min() const;
  /// @brief Cached read of `"tint_max"` via `as_vector<color4>`.
  color4 tint_max() const;
  /// @brief Cached `get_as<std::string>("sprite_animation"_key, "")`.
  const std::string& sprite_animation() const {
    return cached_field(*this, sprite_animation_field_, bison::key_t{"sprite_animation"})->as<std::string>();
  }
  /// @brief Cached read of `"frame_curve"` via `as_array<vec2>`.
  std::span<const vec2> frame_curve() const;
  /// @brief Cached read of `"tint_curve"` via `as_array<color_curve_key>`.
  std::span<const color_curve_key> tint_curve() const;
  /// @brief Cached read of `"bounds"` via `as_vector<rect>`. Without width
  ///        or height there is no limit.
  rect bounds() const;
  /// @brief Cached `get_as<key_t>("bounds_mode"_key, "Kill"_key)`.
  bison::key_t bounds_mode() const {
    return cached_field_or<bison::key_t>(*this, bounds_mode_field_, bison::key_t{"bounds_mode"}, bison::key_t{"Kill"});
  }
  /// @brief Cached `get_as<bool>("collide_with_geometry"_key, false)`.
  bool collide_with_geometry() const {
    return cached_field_or<bool>(*this, collide_with_geometry_field_, bison::key_t{"collide_with_geometry"}, false);
  }
  /// @brief Cached `get_as<float>("collision_bounce"_key, 0.5f)`.
  float collision_bounce() const {
    return cached_field_or<float>(*this, collision_bounce_field_, bison::key_t{"collision_bounce"}, 0.5f);
  }
  /// @brief `"emissive"` clamped to [0, 1]; read once per emitter per frame
  ///        by the geometry pass.
  float emissive() const {
    const float e = cached_field_or<float>(*this, emissive_field_, bison::key_t{"emissive"}, 0.0f);
    return e < 0.0f ? 0.0f : (e > 1.0f ? 1.0f : e);
  }

  /// @brief Whether `"ground_orientation"` is `"Flat"`: every particle lies in the
  ///        ground under camera perspective (spec/49_fake_perspective)
  ///        instead of standing on it (the default, `"Upright"`).
  bool flat_on_ground() const {
    return cached_field_or<bison::key_t>(
               *this, ground_orientation_field_, bison::key_t{"ground_orientation"}, bison::key_t{"Upright"})
               .id == bison::key_t{"Flat"}.id;
  }

 private:
  bool key_is(bison::field_cache& cache, const char* name, const char* value) const {
    return cached_field_or<bison::key_t>(*this, cache, bison::key_t{name}, bison::key_t{}).id ==
        bison::key_t{value}.id;
  }
  float number(bison::field_cache& cache, const char* name, float otherwise) const {
    return cached_field_or<float>(*this, cache, bison::key_t{name}, otherwise);
  }
  vec2 pair(bison::field_cache& cache, const char* name) const;

  requests requests_;
  atlas_ref source_;
  atlas_ref image_ref_; ///< The plain image, while the animation has no frames.

  mutable bison::field_cache image_field_;
  mutable bison::field_cache ground_orientation_field_;
  mutable bison::field_cache playing_field_;
  mutable bison::field_cache spawn_rate_field_;
  mutable bison::field_cache max_particles_field_;
  mutable bison::field_cache initial_direction_spread_degrees_field_;
  mutable bison::field_cache initial_speed_field_;
  mutable bison::field_cache life_field_;
  mutable bison::field_cache size_field_;
  mutable bison::field_cache tint_min_field_;
  mutable bison::field_cache tint_max_field_;
  mutable bison::field_cache sprite_animation_field_;
  mutable bison::field_cache frame_curve_field_;
  mutable bison::field_cache tint_curve_field_;
  mutable bison::field_cache bounds_field_;
  mutable bison::field_cache bounds_mode_field_;
  mutable bison::field_cache collide_with_geometry_field_;
  mutable bison::field_cache collision_bounce_field_;
  mutable bison::field_cache emissive_field_;
  mutable bison::field_cache emit_from_field_;
  mutable bison::field_cache emit_direction_field_;
  mutable bison::field_cache burst_count_field_;
  mutable bison::field_cache duration_field_;
  mutable bison::field_cache loop_field_;
  mutable bison::field_cache destroy_when_done_field_;
  mutable bison::field_cache curve_time_field_;
  mutable bison::field_cache size_curve_field_;
  mutable bison::field_cache rotation_degrees_field_;
  mutable bison::field_cache spin_degrees_field_;
  mutable bison::field_cache align_to_velocity_field_;
  mutable bison::field_cache gravity_field_;
  mutable bison::field_cache drag_field_;
  mutable bison::field_cache force_influence_field_;
  mutable bison::field_cache texture_filter_field_;
};

/**
 * @brief Register `particle_emitter_component` as `"ParticleEmitterComponent"`
 *        in the `"genie"` bison namespace, with parent `"Component"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_particle_emitter_component();

} // namespace bdg::genie
