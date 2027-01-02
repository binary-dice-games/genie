// MIT License © 2026 Binary Dice Games
/**
 * @file physics_manager.hpp
 * @brief genie::physics_manager -- per-session Box2D simulation driver,
 *        registered as "__GeniePhysicsManager" in the "genie" bison
 *        namespace.
 */
#pragma once

#include <vector>

#include "src/config/game_time.hpp"
#include "src/events/event_manager.hpp"
#include "src/math/shape2d.hpp"
#include "src/math/vec2.hpp"

#include "src/bison/bison_object.hpp"

#include <cstddef>
#include <functional>
#include <memory>
#include <optional>

namespace bdg::genie {

class object;


class scene;

class asset_manager;
class rigidbody_component;
class physics_manager;
using physics_manager_ptr = std::shared_ptr<physics_manager>;

/// @brief What `physics_manager::ray_cast()` considers.
struct ray_cast_options {
  bison::key_t ignore_object{0U}; ///< Usually the caster itself.
  bool include_triggers = false;  ///< Also hit trigger sensors.
  /// The one world to cast in: a floor-plane scene's level, or a vertical-plane
  /// scene's depth row (spec/54_tilemap_levels DESIGN 3.4). When unset, the
  /// one `ignore_object` is simulated in, as bodies of different worlds never
  /// touch; without such a body every world.
  std::optional<int32_t> slice;
  bool all_slices = false; ///< Every world, whatever `slice` and the caster say.
  /// Only shapes on these collision layers, comma-separated; every one when
  /// empty.
  std::string layers;
};

/// @brief The closest hit of a ray.
struct ray_cast_hit {
  bison::key_t object_id{0U};
  vec2 point;            ///< World units.
  vec2 normal;           ///< Unit length, out of the surface hit.
  float distance = 0.0f; ///< From the ray's start.
};

/// @brief The first hit of a moving circle; `distance` is how far it moved.
struct circle_cast_hit : ray_cast_hit {
  vec2 centre; ///< Of the circle when it hits.
};

/**
 * @brief Per-session singleton that simulates every `rigidbody_component`
 * in a scene using Box2D (spec/11_physics/DESIGN.md's "`physics_manager`"
 * section).
 *
 * Registered as `"__GeniePhysicsManager"` in the `"genie"` bison namespace.
 * One instance is created per session (mirrors `asset_manager`/
 * `scene_manager`/`event_manager`/`editor_manager`/`audio_manager`) and
 * reachable as `genie::context::physics_manager`. Takes the session's
 * `event_manager` as a constructor dependency (mirroring
 * `editor_manager::instantiate(scene_manager, event_manager)`'s
 * sibling-manager-dependency shape) so collision-touch events can be
 * published as they're discovered (spec/11_physics/DESIGN.md's "Collision
 * events" section).
 *
 * **Pimpl.** No Box2D type is ever named in this header -- `impl` is an
 * opaque, forward-declared struct defined only in `physics_manager.cpp`,
 * the sole translation unit that includes `<box2d/box2d.h>`. Nothing
 * downstream of `genie_server` needs Box2D visible.
 *
 * **One `b2WorldId` per scene slice, not per session.** `scene_manager` can
 * hold several independent scenes at once; each gets its own Box2D worlds,
 * keyed by scene name: one per level of a floor-plane scene
 * (spec/54_tilemap_levels/DESIGN.md section 3.4), one per depth row of a
 * vertical-plane scene (spec/55_side_view section 3.4), else one. A world is
 * created when a body first needs it. An object whose level (or row)
 * changes has its bodies rebuilt in the new slice's world, keeping their
 * velocity; after each step `FloorAgentComponent`s follow ramps, floors and
 * drops to a new level. Every scene `scene_manager` currently has loaded is simulated
 * every frame -- see `update_session()`'s doc comment
 * (`src/imgui/genie_ui_renderer.cpp`) -- regardless of whether any
 * `Viewport` currently displays it.
 *
 * **`rigidbody_component`/`trigger_component` hold zero live engine
 * state** -- no `b2BodyId` is ever stored on a component. This manager owns
 * the id-keyed (`object::"id"`) maps from object to live body/live trigger
 * body, exactly like `audio_manager::engine_impl::live_sources`. A
 * `trigger_component`'s dedicated sensor body is synced the opposite
 * direction from a rigidbody's -- from the scene graph *into* Box2D, never
 * back -- since a trigger volume has no mass and is never something Box2D's
 * own solver moves (spec/11_physics/DESIGN.md's "Trigger volumes" section).
 *
 * **Box2D is not internally thread-safe** (unlike miniaudio, which
 * `audio_manager` relies on for concurrent access -- see its "Threading"
 * doc comment). So, unlike `audio_manager`, no method here may call any
 * `b2*` function except from inside `tick()`/`debug_step()`. A
 * `rigidbody_component`'s `set_linear_velocity()`/`apply_linear_impulse()`
 * only writes plain bison fields with a monotonic request id; `tick()`
 * detects a new request id since it last looked and applies it then.
 *
 * **Per-frame tick.** `tick()` is called once per loaded scene per frame,
 * from `update_session()` (`src/imgui/genie_ui_renderer.cpp`), the
 * identical call-site shape `audio_manager::tick()` already uses. Each call
 * advances a
 * `std::chrono::steady_clock`-based accumulator kept per scene and steps
 * Box2D in fixed steps, 60 a second unless `set_step_rate()` says otherwise
 * (capped per call to avoid a spiral-of-death after a stall), decoupling the simulation rate from the
 * render framerate. `debug_step()` is a test-only entry point that steps
 * once, immediately, by an exact `dt_seconds`, bypassing the accumulator --
 * so tests are deterministic with no real sleeping.
 */
class physics_manager : public bison::dynamic {
 public:
  /// @brief Construct a new instance (RMI methods, if any are ever added,
  ///        are registered once on the prototype by
  ///        `register_physics_manager()`, not here).
  static physics_manager_ptr instantiate(event_manager_ptr events);

  /// @brief Construct from a bison base object and the session's event
  ///        manager.
  physics_manager(bison::dynamic&& base, event_manager_ptr events);

  ~physics_manager();

  physics_manager(const physics_manager&) = delete;
  physics_manager& operator=(const physics_manager&) = delete;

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
   * @brief Discards every scene's Box2D world (bodies, velocities, contacts),
   *        so the next tick() rebuilds them from the scene's current field
   *        values. The editor calls this when entering and leaving play mode
   *        so each Play starts from the edit-time state. Thread-safe to call
   *        from any thread: the worlds are destroyed lazily by the next
   *        tick()/debug_step(), on the render thread.
   */
  void reset_worlds();

  /// @brief Drop the runtime state of the objects with these ids (a save
  ///        restore replaces them, spec/43_persistence section 4.3); the next
  ///        tick rebuilds it from their fields.
  void forget_objects(const std::vector<bison::key_t>& ids);

  /**
   * @brief Query telling whether an object is a network replica
   *        (spec/39_networking/DESIGN.md section 10.2): its non-Static body
   *        becomes kinematic, driven by its replicated pose and velocity.
   *        Null: every body is local.
   */
  void set_remote_query(std::function<bool(const object&)> fn) { is_remote_ = std::move(fn); }

  /// @brief Called before each step of @p dt seconds, to move `Kinematic`
  ///        bodies by `set_linear_velocity()` or `teleport()` at the rate of
  ///        physics. It must not add or remove objects or components.
  void set_before_step(std::function<void(scene&, float dt)> fn) { before_step_ = std::move(fn); }

  /**
   * @brief Advance @p sc's physics world by however much wall-clock time
   *        has elapsed since this scene was last ticked, in fixed
   *        steps of 1 / `step_rate()` -- called once per loaded scene per frame (see the
   *        class doc comment).
   * @param sc  The scene to advance.
   */
  void tick(scene& sc);

  /**
   * @brief Test-only: step @p sc's physics world once, immediately, by
   *        exactly @p dt_seconds, bypassing the wall-clock accumulator
   *        `tick()` otherwise uses.
   * @param sc          The scene to step.
   * @param dt_seconds  Exact time step to advance by.
   */
  void debug_step(scene& sc, float dt_seconds);

  /**
   * @brief Sets how many threads solve each world step, the stepping thread
   * included (spec/59_main_loop_performance/DESIGN.md section 4.3): 1 is
   * serial, 0 picks min(hardware threads - 1, 4), others are clamped to
   * [1, 8]. Defaults to config `"physics.workers"`, else 1: workers pay only
   * for large worlds (thousands of awake bodies). Box2D's results do not
   * depend on the count.
   * @throws std::runtime_error once a scene has physics state (call it
   *         before the first step, or after `reset_worlds()` took effect).
   */
  void set_workers(int32_t workers);

  /**
   * @brief Sets the fixed steps a second, clamped to [30, 7680]. Defaults to
   * config `"physics.step_rate"`, else 60. Collisions are found once a step,
   * so a small body that moves a large part of its own size in one is
   * deflected in a wrong direction, or passes through: raise the rate for
   * small, fast bodies. The cost grows with it. Takes effect on the next tick.
   */
  void set_step_rate(int32_t steps_per_second);

  /**
   * @brief Sets how many world units make a metre for the solver. Defaults to
   * config `"physics.units_per_meter"`, else 1. It scales the solver's
   * tolerances and its limits (the top speed, 400 metres a second), not the
   * game's numbers: a game drawn in pixels sets the pixels of about a metre.
   * Box2D holds it for the whole process: with several managers, the last one
   * to start wins.
   * @throws std::runtime_error once a scene has physics state.
   */
  void set_units_per_meter(float units);

  /// @brief The fixed steps a second in use.
  int32_t step_rate();

  /// @brief The threads that solve each step, the stepping thread included.
  std::size_t worker_count();

  /// @brief Number of `rigidbody_component`s @p sc currently has a live
  ///        Box2D body for. Test-only introspection hook, mirroring
  ///        `audio_manager::debug_live_source_count()`.
  std::size_t debug_live_body_count(scene& sc) const;

  /// @brief Number of `trigger_component`s @p sc currently has a live
  ///        Box2D sensor body for (spec/11_physics/DESIGN.md's "Trigger
  ///        volumes" section). Test-only introspection hook, mirroring
  ///        `debug_live_body_count()`.
  std::size_t debug_live_trigger_count(scene& sc) const;

  /// @brief Contacts in @p sc's world (performance counter).
  std::size_t live_contact_count(scene& sc) const;

  /// @brief Fixed sub-steps the last step of @p sc's world ran.
  int32_t last_step_count(scene& sc) const;

  /// @brief Number of Box2D shapes built for tilemap @p object_id's tile
  ///        collision (spec/30_tilemaps/DESIGN.md section 5.3), 0 if none.
  std::size_t debug_tilemap_shape_count(scene& sc, bison::key_t object_id) const;

  /// @brief Number of times a tilemap chunk's shapes were (re)built in
  ///        @p sc since its world was created (test introspection).
  std::size_t debug_tilemap_chunk_builds(scene& sc) const;

  /// @brief Number of times a tilemap was skipped by its sync memo (nothing
  ///        changed since the last tick, spec/59_main_loop_performance/
  ///        DESIGN.md section 4.2) in @p sc since its world was created
  ///        (test introspection).
  std::size_t debug_tilemap_skips(scene& sc) const;

  /// @brief Number of body poses written back from the simulation in @p sc
  ///        since its world was created: awake bodies each step, sleeping
  ///        ones never (spec/59_main_loop_performance/DESIGN.md section 4.1;
  ///        test introspection).
  std::size_t debug_bodies_written(scene& sc) const;

  /// @brief Sets the asset manager tilemaps resolve their tilesets through
  ///        (held weakly; without one, only tilesets another system already
  ///        resolved are used).
  void set_asset_manager(std::weak_ptr<asset_manager> assets) {
    assets_ = std::move(assets);
  }

  /**
   * @brief The closest shape on the segment @p from - @p to: rigidbodies,
   *        tilemap collision and, on request, triggers
   *        (spec/11_physics/DESIGN.md "Ray casting").
   *
   * A shape containing @p from is not reported. Sees the world as of the last
   * step. Call with the session lock held, never during a step.
   * @return nullopt on a miss, a zero-length segment, or a scene without a
   *         physics world yet.
   */
  std::optional<ray_cast_hit> ray_cast(
      scene& sc, vec2 from, vec2 to, const ray_cast_options& options = {}) const;

  /**
   * @brief The first shape a circle of @p radius meets when its centre moves
   *        from @p from to @p to: the path of a ball. Same rules as
   *        `ray_cast()`, except that a shape the circle touches at the start
   *        is a hit at distance 0 if it moves into it.
   */
  std::optional<circle_cast_hit> circle_cast(
      scene& sc, vec2 from, vec2 to, float radius, const ray_cast_options& options = {}) const;

  /// @brief True if any body's shape in @p sc overlaps a small AABB
  ///        (`point` +/- `radius` on each axis) -- used by
  ///        `particle_manager`'s optional "collide_with_geometry" bounce
  ///        (spec/19_particles/DESIGN.md). @p out_body_center is set to
  ///        the overlapping body's own position, giving the caller an
  ///        approximate bounce normal (`point - out_body_center`) -- a v1
  ///        simplification, not a true surface-normal query, upgradeable
  ///        later without an API change. Matches any body (static or
  ///        dynamic); not filtered to `Static` bodies only.
  /// @param sc               The scene to query.
  /// @param point            World-space query center.
  /// @param radius           Half-extent of the query AABB on each axis.
  /// @param out_body_center  Set to the overlapping body's world position
  ///                         when this returns `true`; left unchanged
  ///                         otherwise.
  /// @return `true` if a body was found overlapping the query AABB.
  bool query_static_overlap(scene& sc, vec2 point, float radius, vec2& out_body_center) const;

 private:
  game_time_ptr game_time_; ///< set_game_time()
  event_manager_ptr events_;
  std::function<bool(const object&)> is_remote_;
  std::function<void(scene&, float)> before_step_;
  std::weak_ptr<asset_manager> assets_;

  struct impl;
  std::unique_ptr<impl> impl_;

  void step_scene(scene& sc, float total_dt);
};

/// @brief The collider of a RigidbodyComponent in its object's local space,
///        before the object's scale: a box (`centre`, `half`) or a circle
///        (`centre`, `radius`). The component's "offset" is included.
struct body_collider {
  /// A "Sprite" shape whose atlas is still loading; the rest is the fallback.
  bool pending = false;
  bool circle = false;
  vec2 centre{0.0f, 0.0f};
  vec2 half{0.0f, 0.0f};
  float radius = 0.0f;

  /// @brief As the shape it is.
  shape2d shape() const;
};

/**
 * @brief The shape @p rb builds on @p obj, shared by the simulation, the
 *        editor's physics overlay and the navigation bake.
 *
 * "Sprite" is the collider of the image @p obj's SpriteComponent shows
 * (spec/27_sprite_sorting/DESIGN.md section 3.7). Without one (no sprite,
 * no collider, failed atlas or null @p assets) it is the "width"/"height"
 * box. Starts loading the atlas if needed.
 */
body_collider rigidbody_collider(object& obj, const rigidbody_component& rb, asset_manager* assets);

/**
 * @brief Register `"__GeniePhysicsManager"` in the `"genie"` bison
 *        namespace.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_physics_manager();

} // namespace bdg::genie
