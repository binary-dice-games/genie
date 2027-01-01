// MIT License © 2026 Binary Dice Games
/**
 * @file particle_manager.hpp
 * @brief genie::particle_manager -- per-session driver of every
 *        `particle_emitter_component`'s live particle pool, registered as
 *        "__GenieParticleManager" in the "genie" bison namespace.
 */
#pragma once

#include "src/math/rect.hpp"
#include "src/math/shape2d.hpp"
#include "src/math/transform2d.hpp"
#include "src/particle/emitter_cycle.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/config/game_time.hpp"
#include "src/events/event_manager.hpp"
#include "src/math/color.hpp"
#include "src/math/random.hpp"
#include "src/math/vec2.hpp"
#include "src/physics/physics_manager.hpp"

#include "src/bison/bison_object.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace bdg::genie {

class scene;
class layer;
class object;
class particle_emitter_component;

class particle_manager;
using particle_manager_ptr = std::shared_ptr<particle_manager>;

/**
 * @brief Per-session singleton that spawns and simulates every
 * `particle_emitter_component`'s particles, owning the live particle pools
 * that component deliberately holds none of -- mirrors `animation_manager`/
 * `physics_manager`'s own "component holds zero live engine state, this
 * manager owns the id-keyed map" convention.
 *
 * Registered as `"__GenieParticleManager"` in the `"genie"` bison namespace.
 * One instance is created per session (mirrors `asset_manager`/
 * `scene_manager`/.../`animation_manager`) and reachable as
 * `genie::context::particle_manager`. Takes the session's `event_manager`
 * (to publish `"particle_burst_complete"`), `asset_manager` (to resolve
 * `"sprite_animation"`'s atlas frame list, milestone (c)), and
 * `physics_manager` (to resolve `"collide_with_geometry"` bounces against
 * Box2D, milestone (e)) as constructor dependencies, mirroring
 * `animation_manager::instantiate(events, assets)`'s identical
 * sibling-manager-dependency shape. `physics_manager` is nullable --
 * `"collide_with_geometry"` silently no-ops without it, the same
 * guarded-absence convention every cross-manager dependency in this engine
 * already uses.
 *
 * **Per-frame tick.** `tick()` is called once per loaded scene per frame,
 * from `genie::update_session()` (`src/imgui/genie_ui_renderer.cpp`),
 * immediately after `animation_manager::tick()` and *before*
 * `render_viewport_deferred()` draw anything
 * this frame -- a particle's position/size/tint must be current the very
 * same frame it is drawn, the same reasoning `animation_manager`'s own doc
 * comment gives for its identical placement.
 *
 * **Object ids are session-global**, not scoped to one scene, so this
 * manager keeps one flat id-keyed track map, mirroring
 * `animation_manager::tracks_`.
 */
class particle_manager : public bison::dynamic {
 public:
  /// @brief Construct a new instance (no RMI methods to register on the
  ///        prototype). @p physics may be null (see the class doc comment).
  static particle_manager_ptr instantiate(
      event_manager_ptr events, asset_manager_ptr assets, physics_manager_ptr physics);

  /// @brief Construct from a bison base object, the session's event
  ///        manager, its asset manager, and its physics manager (may be
  ///        null -- see the class doc comment).
  particle_manager(
      bison::dynamic&& base, event_manager_ptr events, asset_manager_ptr assets, physics_manager_ptr physics);

  /**
   * @brief Restarts this manager's frame clock: the next tick() measures its
   *        time step from now minus @p preroll_seconds instead of from the
   *        previous tick(), so time spent paused (editor play mode, spec/
   *        21_editor_ux/DESIGN.md section 11) is not simulated in one jump.
   *        Call from the render thread, like tick().
   */
  void reset_clock(float preroll_seconds = 0.0f);
  /// @brief The session's game time scale (spec/44_game_ui section 9.5):
  ///        frame deltas are multiplied by it. Null = real time.
  void set_game_time(game_time_ptr time) { game_time_ = std::move(time); }

  /**
   * @brief Spawn and advance every `particle_emitter_component` in @p sc by
   *        however much wall-clock time has elapsed since @p sc was last
   *        ticked, firing `on_particle_burst_complete` (bison method call)
   *        and publishing `"particle_burst_complete"` through
   *        `event_manager` when a paused emitter's pool fully drains --
   *        called once per loaded scene per frame (see the class doc
   *        comment).
   * @param sc  The scene to advance.
   */
  void tick(scene& sc);

  /// @brief Discard every live particle: the active scene changed
  ///        (spec/35_async_loading/DESIGN.md section 4).
  void release_scene_state();

  /// @brief Drop the runtime state of the objects with these ids (a save
  ///        restore replaces them, spec/43_persistence section 4.3); the next
  ///        tick rebuilds it from their fields.
  void forget_objects(const std::vector<bison::key_t>& ids);

  struct pool_memory {
    bison::key_t emitter{}; ///< The emitter object's id.
    std::size_t particles = 0;
    uint64_t bytes = 0;
  };
  /// @brief The live particle pools, for the performance panel's memory report.
  std::vector<pool_memory> memory_usage() const;

  /**
   * @brief Advances, in edit mode, only the emitters on the objects
   *        @p selected or below them (spec/73_particle_shapes/DESIGN.md
   *        section 5), as if they were playing, and drops every other pool.
   *        Changes nothing in the scene: writes no field, sends no event,
   *        removes nothing. Effects that end start again after a second.
   *        The next tick() starts from empty pools.
   * @param dt  Seconds; 0 while the preview is paused.
   * @return Whether there is anything to preview.
   */
  bool preview(scene& sc, const std::vector<bison::key_t>& selected, float dt);
  /// @brief Starts the previewed effects anew.
  void restart_preview();

  /// @brief Objects whose effect is over and that asked to be removed then
  ///        (`"destroy_when_done"`) since the last call. The caller removes
  ///        them when scripts' removals are applied.
  std::vector<bison::key_t> take_finished() { return std::exchange(finished_, {}); }

  /**
   * @brief Test-only: advance every `particle_emitter_component` in @p sc by
   *        exactly @p dt_seconds, immediately, bypassing the wall-clock
   *        accumulator `tick()` otherwise uses -- mirrors
   *        `animation_manager::debug_step()`.
   */
  void debug_step(scene& sc, float dt_seconds);

  /// @brief One live particle's renderer-facing display state, as of the
  ///        most recent `tick()`/`debug_step()` call.
  struct particle_draw_info {
    /// In the plane its emitter simulates in: (x, y), or (x, -height) for an
    /// upright one in a vertical-plane scene (`shaped_component::shape_upright()`).
    vec2 world_position;
    /// Edge length now, after `"size_curve"`.
    float size = 0.0f;
    /// This tick's tint: the particle's sampled base tint (milestone (b))
    /// multiplied by `"tint_curve"`'s value at its current age.
    color4 tint{1.0f, 1.0f, 1.0f, 1.0f};
    /// This tick's frame of `particle_emitter_component::source()` (from
    /// `"frame_curve"`, milestone (c)); 0 for an emitter without a
    /// `"sprite_animation"`, whose source is its plain image.
    int32_t frame = 0;
    /// Seconds since this particle spawned. The renderer draws an
    /// emitter's particles oldest first (largest age first), so newer ones
    /// cover older ones (spec/28_unified_deferred_rendering/DESIGN.md 3.6).
    float age = 0.0f;
    /// Angle of the image in radians, clockwise; with `"align_to_velocity"`
    /// added to the direction of `heading` as the view shows it.
    float rotation = 0.0f;
    vec2 heading{1.0f, 0.0f}; ///< Its last motion, of any length.
  };

  /// @brief Invokes @p fn once per live particle currently tracked for
  ///        @p emitter_object_id, in no particular order (removal swaps
  ///        with the last particle). `render_viewport_deferred()` uses this
  ///        to build one draw quad per particle, sorted by `age`. A no-op if @p emitter_object_id isn't
  ///        currently tracked.
  void for_each_live_particle(bison::key_t emitter_object_id,
      const std::function<void(const particle_draw_info&)>& fn) const;

  /// @brief The rectangle the live particles of @p emitter_object_id cover,
  ///        as of the last tick and in its plane (see
  ///        `particle_draw_info::world_position`); `std::nullopt` with none. The renderer culls
  ///        the whole emitter with it (spec/66 REN-7).
  std::optional<rect> live_bounds(bison::key_t emitter_object_id) const;

  /// @brief Number of particles currently live for @p emitter_object_id.
  ///        Test-only introspection hook.
  std::size_t debug_live_particle_count(bison::key_t emitter_object_id) const;

  /// @brief Live particles across every emitter (performance counter).
  std::size_t live_particle_total() const;

 private:
  game_time_ptr game_time_; ///< set_game_time()
  struct live_particle {
    vec2 position;
    vec2 velocity;
    float age = 0.0f;
    float life = 0.0f;
    float size = 0.0f;
    // Sampled once at spawn from tint_min/tint_max (milestone (b)) -- never
    // changes afterward. display_tint below is recomputed from this every
    // tick as tint_curve is evaluated at the particle's current age.
    color4 base_tint{1.0f, 1.0f, 1.0f, 1.0f};
    color4 display_tint{1.0f, 1.0f, 1.0f, 1.0f};
    int32_t frame = 0;
    float drawn_size = 0.0f; ///< `size` times `"size_curve"`.
    float angle = 0.0f;      ///< Radians.
    float spin = 0.0f;       ///< Radians per second.
    vec2 heading{1.0f, 0.0f};
  };

  struct emitter_track {
    std::vector<live_particle> particles; ///< In the order they were born.
    std::optional<rect> drawn;            ///< What they cover (live_bounds()).
    /// The scene whose tick advanced it last: only that scene's tick evicts it.
    const scene* owner = nullptr;
    float spawn_accumulator = 0.0f;
    emitter_cycle cycle;
    bool was_playing = false;
    /// It played and its last particle is gone.
    bool over = false;
    bool removal_asked = false;
    // Set once "playing" goes false and the pool fully drains, so the
    // drain event fires exactly once per drain rather than every tick the
    // pool happens to be empty. Reset to false as soon as "playing"
    // becomes true again.
    bool drained_event_fired = true;
    // Seeded from the emitter object's own id the first time this track is
    // created (see advance()) -- deterministic and reproducible across
    // debug_step() calls with the same object id, so tests never need real
    // randomness to assert on spawn variance. Default-constructed here with
    // seeded_rng's fixed placeholder seed; immediately reseeded on first use.
    seeded_rng rng;
  };

  /// What an attractor does this tick, in both planes: index 0 is (x, y),
  /// index 1 (x, -height), which only vertical-plane scenes use.
  struct live_attractor {
    std::array<std::vector<vec2>, 2> outline; ///< One point: a point.
    std::array<rect, 2> bounds;
    bool closed = false;
    const shape2d* circle = nullptr; ///< Asked instead of an outline.
    std::array<transform2d, 2> to_plane;
    std::array<transform2d, 2> from_plane;
    float strength = 0.0f;
    float falloff_radius = 0.0f;
    const layer* space = nullptr;

    /// The point that pulls @p p.
    vec2 target(size_t plane, vec2 p) const;
  };

  /// What a force field does this tick; planes as in `live_attractor`.
  struct live_wind {
    const shape2d* area = nullptr; ///< Null: everywhere.
    std::array<transform2d, 2> from_plane;
    vec2 acceleration;
    float turbulence = 0.0f;
    float falloff = 0.0f;
    const layer* space = nullptr;
  };

  /// A screen-space layer is a space of its own, null are the world's layers.
  struct forces {
    std::vector<live_attractor> attractors;
    std::vector<live_wind> winds;
  };

  event_manager_ptr events_;
  asset_manager_ptr assets_;
  physics_manager_ptr physics_;

  struct scene_tick_state {
    std::chrono::steady_clock::time_point last_tick;
    bool has_last_tick = false;
    uint64_t clock_generation = 0; ///< last reset_clock() applied
  };
  uint64_t clock_generation_ = 0; ///< bumped by reset_clock()
  float clock_preroll_ = 0.0f;

  std::unordered_map<bison::key_t, emitter_track, bison::key_t, bison::key_t> tracks_;
  // Keyed by scene name -- see animation_manager::scene_tick_state_'s
  // identical field comment for why a single shared cursor is wrong once a
  // session may have more than one loaded scene ticked per frame.
  std::unordered_map<bison::key_t, scene_tick_state, bison::key_t, bison::key_t> scene_tick_state_;

  /// Ids advanced by preview(); null in the game.
  using selection = std::unordered_set<bison::key_t, bison::key_t, bison::key_t>;

  void step_scene(scene& sc, float dt, const selection* previewed = nullptr);
  static forces gather_forces(scene& sc);
  void run_cycle(particle_emitter_component& emitter, emitter_track& track, float dt, bool preview);
  void move_particles(const object& obj, particle_emitter_component& emitter, emitter_track& track, float dt,
      scene& sc, const forces& all);
  static void spawn(particle_emitter_component& emitter, emitter_track& track, float count);
  bool effect_over(const object& obj) const;

  std::vector<bison::key_t> finished_;
  bool previewing_ = false;
  float preview_wait_ = 0.0f; ///< Since every one-shot preview was over.

  void fire_drained_event(object& obj, bison::key_t id);
};

/**
 * @brief Register `"__GenieParticleManager"` in the `"genie"` bison
 *        namespace.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_particle_manager();

} // namespace bdg::genie
