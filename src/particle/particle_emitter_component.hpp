// MIT License © 2026 Binary Dice Games
/**
 * @file particle_emitter_component.hpp
 * @brief genie::particle_emitter_component -- spawns particles simulated by
 *        `particle_manager`, registered as "ParticleEmitterComponent" in the
 *        "genie" bison namespace.
 */
#pragma once

#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/math/rect.hpp"
#include "src/scene/component.hpp"

#include <memory>
#include <string>

namespace bdg::genie {

/**
 * @brief Spawns particles at this object's world position, simulated by
 * `particle_manager` (DESIGN.md -- particle subsystem).
 *
 * **Milestone (e) field set** -- adds world-space bounds and optional
 * Box2D collision on top of milestone (d)'s attractors/wind. Later
 * milestones extend this schema (Inspector curve editing) without removing
 * anything below.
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
 *    `animated_mesh_component` does -- the discrete "sprite changes over a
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
 *
 * **Holds zero live particle state** -- no particle positions/velocities/
 * ages are stored here, the same "component is pure config, manager owns
 * live state" principle `animated_mesh_component`/`rigidbody_component`
 * follow. `particle_manager` owns the id-keyed map from owning object to
 * live particle pool, including the per-emitter `seeded_rng` these range
 * fields are sampled through.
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
  ///        `animated_mesh_component::set_image()`.
  void set_image(const std::string& reference, asset_manager& manager);

  /// @brief The `atlas_asset` named by the part of `"image"` before `#`,
  ///        resolving and caching it via @p manager on first access --
  ///        mirrors `animated_mesh_component::resolved_atlas()` exactly.
  /// @return The resolved asset, or `nullptr` if `"image"` is empty, has no
  ///         `#`, or the atlas path doesn't resolve.
  atlas_asset* resolved_atlas(asset_manager& manager);

  /// @brief The base image name (the part of `"image"` after `#`).
  std::string base_name() const;

  /// @brief The atlas path (the part of `"image"` before `#`).
  std::string atlas_path() const;

 private:
  std::shared_ptr<atlas_asset> resolved_atlas_;
};

/**
 * @brief Register `particle_emitter_component` as `"ParticleEmitterComponent"`
 *        in the `"genie"` bison namespace, with parent `"Component"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_particle_emitter_component();

} // namespace bdg::genie
