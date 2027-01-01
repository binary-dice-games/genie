// MIT License © 2026 Binary Dice Games
/**
 * @file particle_emitter_component.hpp
 * @brief genie::particle_emitter_component -- spawns particles simulated by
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
#include "src/scene/component.hpp"
#include "src/scene/texture_filter_field.hpp"

#include <memory>
#include <optional>
#include <span>
#include <string>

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
 * @brief Spawns particles at this object's world position, simulated by
 * `particle_manager` (spec/19_particles/DESIGN.md).
 *
 * **Milestone (g) field set** -- adds `ParticleCurve` attributes to
 * `"frame_curve"`/`"tint_curve"` so the Inspector can stamp a drag-editable
 * curve widget for them (see that attribute's doc comment). No new fields
 * beyond milestone (e)'s.
 * Every "value + variance" field below is a `vec2` packing `(min, max)` --
 * one call to `particle_manager`'s `seeded_rng` per spawned particle picks a
 * value uniformly within that range (`min == max`, every field's default,
 * reproduces milestone (a)'s fixed behavior exactly):
 *  - `"image"` (`std::string`, default `""`) -- a `"<atlas path>#<image
 *    name>"` reference (`atlas_asset.hpp`'s `split_atlas_reference()`),
 *    naming the base atlas image. When `"sprite_animation"` is empty (the
 *    default), this base name is looked up directly as one static image, as
 *    in milestones (a)/(b).
 *  - `"sprite_animation"` (`std::string`, default `""`) -- an atlas
 *    animation name under `"image"`'s base name (e.g. `"life"`, from source
 *    files named `<base>_<channel>_life_01`, `<base>_<channel>_life_02`,
 *    ...) whose ordered frame list `"frame_curve"` indexes into, reusing
 *    `atlas_asset::animation_frame_names()` exactly the way
 *    `animated_sprite_component` does -- the discrete "sprite changes over a
 *    particle's lifetime" case (e.g. a star becoming a heart) is an ordinary
 *    atlas animation, not a new manifest concept. Empty means no per-particle
 *    frame stepping; every particle just shows `"image"`'s base name.
 *  - `"frame_curve"` (flat `(time, frame_index)` `vec2` pairs via
 *    `vec2_array_view`, default empty) -- **Step** interpolation: at a given
 *    particle age, the frame shown is `"sprite_animation"`'s
 *    `floor(evaluate(age))`-th frame, clamped to the animation's actual
 *    frame count. Empty (the default) always evaluates to frame `0` --
 *    `float_curve::evaluate()`'s own "empty curve returns 0" contract
 *    already produces exactly this without special-casing.
 *  - `"tint_curve"` (flat `(time, r, g, b, a)` `color_curve_key` pairs via
 *    `color_curve_array_view`, default empty) -- **Linear** interpolation,
 *    multiplied over the particle's already-sampled `tint_min`/`tint_max`
 *    base tint at its current age. Empty (the default) evaluates to
 *    identity `{1,1,1,1}`, **not** black -- see
 *    `color4_curve::evaluate_or_identity()`'s doc comment for why: an
 *    unauthored curve must never darken every particle.
 *  - `"size"` (`vec2` min/max, default `{8, 8}`) -- world-space edge length
 *    range of the (square) particle quad, sampled once per spawn.
 *  - `"tint_min"` / `"tint_max"` (`color4`, default `{1,1,1,1}` each) --
 *    per-particle tint range. A spawned particle's tint is
 *    `lerp(tint_min, tint_max, f)` with one shared `f` sampled per spawn
 *    (not four independent per-channel draws), so the range stays a
 *    meaningful line through color space rather than an unpredictable
 *    per-channel scatter.
 *  - `"life"` (`vec2` min/max, default `{2, 2}`) -- seconds range a
 *    particle survives after spawning.
 *  - `"spawn_rate"` (`float`, default `10.0`) -- particles spawned per
 *    second while `"playing"` is true.
 *  - `"max_particles"` (`int32_t`, default `500`) -- hard cap on this
 *    emitter's live particle count; spawns beyond it are dropped silently.
 *  - `"initial_speed"` (`vec2` min/max, default `{0, 0}`) -- speed range a
 *    spawned particle moves at, along its spawn direction (see
 *    `"initial_direction_spread_degrees"` below).
 *  - `"initial_direction_spread_degrees"` (`float`, default `0.0`) -- the
 *    spawn direction is picked uniformly within this many degrees, centered
 *    on the emitter's own local +X direction (world space, via
 *    `object::world_transform()`). `0` (the default) reproduces
 *    milestone (a)'s exact straight-line-along-local-+X behavior; `360`
 *    spawns in a fully random direction (an omnidirectional "explosion").
 *  - `"playing"` (`bool`, default `true`) -- whether spawning is active.
 *    Setting to `false` stops new spawns; already-live particles keep
 *    simulating until they expire.
 *  - `"bounds"` (`rect` via `rect_field_view`, default
 *    `{{-1000,-1000},{1000,1000}}`) -- world-space play area a particle's
 *    position is checked against every tick (`"bounds_mode"` decides what
 *    happens on exit). A generous default, not the engine's own unrelated
 *    `layer.hpp` world extent.
 *  - `"bounds_mode"` (`key_t`, default `"Kill"_key`) -- `"Kill"_key` removes
 *    a particle the tick it leaves `"bounds"`; `"Clamp"_key` keeps it at the
 *    boundary instead, zeroing the outward component of its velocity.
 *  - `"collide_with_geometry"` (`bool`, default `false`) -- when true, each
 *    live particle is checked every tick against `physics_manager`'s Box2D
 *    world (`query_static_overlap()`) and bounces off any overlapping body.
 *    Opt-in: the extra query is only worth paying for emitters that need
 *    it.
 *  - `"collision_bounce"` (`float`, default `0.5`) -- restitution
 *    multiplier applied to a particle's reflected velocity on collision.
 *  - `"emissive"` (`float`, default `0`) -- 0 = the particles are lit by
 *    the scene's lights like any sprite, 1 = they show their own colour
 *    unlit (spec/28_unified_deferred_rendering/DESIGN.md section 3.6).
 *
 * **Holds zero live particle state** -- no particle positions/velocities/
 * ages are stored here, the same "component is pure config, manager owns
 * live state" principle `animated_sprite_component`/`rigidbody_component`
 * follow. `particle_manager` owns the id-keyed map from owning object to
 * live particle pool, including the per-emitter `seeded_rng` these range
 * fields are sampled through.
 *
 * `playing()`/`spawn_rate()`/`max_particles()`/
 * `initial_direction_spread_degrees()`/`initial_speed()`/`tint_min()`/
 * `tint_max()`/`life()`/`size()`/`sprite_animation()`/`frame_curve()`/
 * `tint_curve()`/`bounds()`/`bounds_mode()`/`collide_with_geometry()`/
 * `collision_bounce()` are cached read accessors (`component.hpp`'s "Hot
 * field pointer cache" section) -- `particle_manager::advance()` re-reads
 * the per-emitter ones (`playing()` through `collision_bounce()`) once per
 * emitter every tick, and the per-spawn ones (`initial_direction_spread_
 * degrees()`/`initial_speed()`/`tint_min()`/`tint_max()`/`life()`/`size()`)
 * once per *particle spawned* -- easily hundreds of calls per second for a
 * high spawn-rate emitter.
 */
class particle_emitter_component : public component {
 public:
  explicit particle_emitter_component(bison::dynamic&& base) : component(std::move(base)) {}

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

  /// @brief Cached `"texture_filter"`: how the particle images are sampled; none
  ///        (`"Inherit"`): as the layer says (spec/73_texture_filtering).
  std::optional<genie::texture_filter> filter() const {
    return texture_filter_of(cached_field_or<bison::key_t>(
        *this, texture_filter_field_, bison::key_t{"texture_filter"}, bison::key_t{"Inherit"}));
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
  /// @brief Cached read of `"bounds"` via `as_vector<rect>`.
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
