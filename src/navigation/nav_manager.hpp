// MIT License © 2026 Binary Dice Games
/**
 * @file nav_manager.hpp
 * @brief genie::nav_manager -- per-session navigation-mesh driver, builds
 *        and queries a `nav_grid` per scene from Box2D-adjacent collision
 *        geometry, registered as "__GenieNavManager" in the "genie" bison
 *        namespace.
 */
#pragma once

#include "src/events/event_manager.hpp"
#include "src/math/vec2.hpp"
#include "src/navigation/nav_grid.hpp"

#include "src/bison/bison_object.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace bdg::genie {

class asset_manager;

class scene;

class nav_manager;
using nav_manager_ptr = std::shared_ptr<nav_manager>;

/**
 * @brief Parameters for one `nav_manager::bake()` call -- everything needed
 * to rebuild a scene's grid is passed explicitly rather than read from a
 * fixed set of hardcoded constants, so both a test and (from a later step)
 * `scene`-level persisted config / the navmesh editor window's own controls
 * can drive the same call.
 */
struct nav_bake_params {
  /// World-unit size of one grid cell.
  float cell_size = 32.0f;
  /// Topdown (omnidirectional) or Sideview (ground/jump/fall-aware).
  nav_mode mode = nav_mode::topdown;
  /// Sideview only -- see `nav_grid::platformer_neighbors()`.
  float jump_height = 0.0f;
  /// Sideview only -- see `nav_grid::platformer_neighbors()`.
  float jump_distance = 0.0f;
  /// Grows every blocked cell outward by `ceil(agent_radius / cell_size)`
  /// cells (Minkowski-sum padding), so a point-based A* still respects
  /// agent size without a per-agent-size grid.
  float agent_radius = 0.0f;
  /// World units added around the auto-derived bounds (the union of every
  /// candidate blocking/terrain shape's AABB) before rasterizing -- a scene
  /// with open ground extending past its placed geometry needs some margin
  /// to have any walkable area there at all.
  float bounds_margin = 64.0f;
};

/**
 * @brief Builds a `nav_bake_params` from @p sc's own persisted `"nav_*"`
 * fields (`scene.hpp`'s doc comment) -- so a scene remembers what grid
 * config it was last baked with (e.g. for the navmesh editor window's
 * controls, or to re-bake identically after a scene load) even though the
 * baked grid itself is never serialized. Doesn't require a `nav_manager`
 * instance since it only reads plain scene fields.
 */
nav_bake_params nav_bake_params_from_scene(const scene& sc);

/// @brief One baked cell's state, for editor visualization only
/// (`NavMeshEditorWindow`'s overlay) -- see `nav_manager::for_each_cell_in_view()`.
struct nav_overlay_cell {
  rect world_rect;
  bool walkable = false;
  /// True iff currently blocked by a `nav_blocking_component`, as opposed
  /// to static geometry -- lets the overlay tint the two differently.
  bool dynamically_blocked = false;
  float terrain_cost = 1.0f;
  /// Set in a vertical-plane scene: the world y of the cell's depth row.
  /// `world_rect` is then in (x, -height).
  std::optional<float> depth;
  /// The level of a floor-plane scene the cell is on (spec/54).
  std::int32_t level = 0;
  /// A ramp cell: it rises toward world (ramp_dx, ramp_dy).
  std::int8_t ramp_dx = 0, ramp_dy = 0;
};

/// @brief Handle of an asynchronous path request
///        (`nav_manager::request_path()`); 0 is never issued.
using path_ticket = std::uint64_t;

/// @brief What `nav_manager::take_path()`/`wait_path()` know of a ticket.
struct path_result {
  enum class state {
    pending, ///< Queued or being searched.
    ready,   ///< Answered: `path` holds the waypoints, or nullopt if none.
    unknown, ///< Never issued, already taken, or cancelled.
  };
  state status = state::unknown;
  std::optional<std::vector<nav_point>> path;
};

/**
 * @brief Per-session singleton that bakes and queries a `nav_grid` per
 * scene, mirroring `physics_manager`'s own shape
 * (spec/17_navigation/DESIGN.md).
 *
 * Registered as `"__GenieNavManager"` in the `"genie"` bison namespace. One
 * instance per session, reachable as `genie::context::nav_manager`. Takes
 * the session's `event_manager` as a constructor dependency, mirroring
 * `physics_manager::instantiate(event_manager)`, so dynamic-obstacle
 * changes can be published as `"nav_grid_changed"_key` events.
 *
 * **One `nav_grid` per scene, not per session** -- same reasoning as
 * `physics_manager`'s one-`b2WorldId`-per-scene design: a scene never
 * baked is simply never pathable, consistent with the render-loop-driven
 * rest of the engine.
 *
 * **Rasterizes scene geometry directly, not through `physics_manager`.**
 * `physics_manager` deliberately keeps every Box2D type behind its own
 * pimpl boundary with no public shape accessor -- `bake()` instead reads
 * `rigidbody_component`/`nav_terrain_component` fields and
 * `object::world_transform()` directly, the same information
 * `physics_manager::sync_pre_step()` itself reads to build Box2D shapes,
 * without depending on `physics_manager` at all.
 *
 * **Static bake, mutable dynamic overlay, no separate query-time layering.**
 * `bake()` rasterizes every `Static` `rigidbody_component` and
 * `nav_terrain_component` into the grid. `tick()` then keeps the *same*
 * grid's cells in sync with every currently-blocking `nav_blocking_component`
 * every frame: a cell newly covered by an obstacle has its prior state
 * saved and is marked blocked; a cell no longer covered by any obstacle has
 * its saved state restored exactly. This means `find_path()` itself needs
 * no separate overlay-aware logic -- the grid it queries is always already
 * the union of static and current dynamic blocking.
 *
 * **In-flight replanning is out of scope.** `find_path()` is a
 * point-in-time query; an agent already mid-path is not automatically
 * notified or re-routed when a cell along its remaining path becomes
 * blocked. `tick()` publishes `"nav_grid_changed"_key` (source id unset --
 * a scene-wide event, not tied to one object) whenever the dynamic overlay
 * actually changes, with the changed cells' world bounds as params
 * (`"min_x"`, `"min_y"`, `"max_x"`, `"max_y"`), so calling code that wants
 * to react can subscribe and re-query only when its path crosses them -- no
 * automatic replanning is implemented. An obstacle is re-rasterized only
 * when its transform, shape or row changed (spec/59_main_loop_performance/
 * DESIGN.md section 5.4).
 */
class nav_manager : public bison::dynamic {
 public:
  /// @brief Sets the asset manager `bake()` resolves tilemaps' tilesets
  ///        through (held weakly; without one, only already-resolved
  ///        tilesets are baked). spec/30_tilemaps/DESIGN.md section 5.3.
  void set_asset_manager(std::weak_ptr<asset_manager> assets) {
    assets_ = std::move(assets);
  }

  /// @brief Construct a new instance.
  static nav_manager_ptr instantiate(event_manager_ptr events);

  /// @brief Construct from a bison base object and the session's event
  ///        manager.
  nav_manager(bison::dynamic&& base, event_manager_ptr events);

  ~nav_manager();

  nav_manager(const nav_manager&) = delete;
  nav_manager& operator=(const nav_manager&) = delete;

  /**
   * @brief Rebuilds @p sc's grid from scratch using @p params, rasterizing
   *        every `Static` `rigidbody_component` and `nav_terrain_component`
   *        currently in the scene. Explicit only -- never called
   *        automatically on a timer or from `tick()`; static geometry only
   *        changes in the editor, not at runtime, so continuous re-baking
   *        would be pure waste.
   *
   *        Discards this scene's previous bake (including its dynamic
   *        overlay -- `tick()` will rebuild it from the current
   *        `nav_blocking_component` set on its next call).
   */
  void bake(scene& sc, const nav_bake_params& params = {});

  /**
   * @brief Keeps @p sc's already-baked grid in sync with every currently-
   *        blocking `nav_blocking_component` (see the class doc comment's
   *        "Static bake, mutable dynamic overlay" section). A no-op if
   *        @p sc has never been `bake()`-d.
   */
  void tick(scene& sc);

  /// @brief Discard every baked grid: the active scene changed
  ///        (spec/35_async_loading/DESIGN.md section 4).
  void release_scene_state();

  /// @brief Finds a cost-weighted path between two arbitrary world points
  ///        in @p sc's already-baked grid (`nav_grid::find_path()`).
  ///
  /// A vertical-plane scene (spec/55_side_view/DESIGN.md section 3.5) has one
  /// grid per depth row: points are (x, -height) and @p depth is the world y
  /// of the row, which paths do not leave. Ignored elsewhere.
  /// @return `std::nullopt` if @p sc has never been `bake()`-d, or if no
  ///         path exists between @p start and @p end.
  std::optional<std::vector<vec2>> find_path(
      scene& sc, vec2 start, vec2 end, bool allow_flight = false, float depth = 0.0f) const;

  /// @brief `find_path()` across the levels of a floor-plane scene
  ///        (spec/54_tilemap_levels DESIGN 3.5, `nav_grid::find_path_3d()`):
  ///        @p start and @p end name their levels, and the path climbs and
  ///        descends ramps. Each waypoint carries its level. Static bodies,
  ///        terrain, dynamic obstacles and walls act on their own level.
  ///        @p allow_flight flies through the air between levels (a volume
  ///        scene's grid is a navigation volume); @p allow_drops lets a
  ///        walker step off a floor's edge and fall to the floor below.
  /// @return `std::nullopt` if @p sc was never baked, is played in the
  ///         vertical plane, or no path connects the points.
  std::optional<std::vector<nav_point>> find_path_3d(
      scene& sc, nav_point start, nav_point end, bool allow_flight = false, bool allow_drops = false) const;

  // ── Asynchronous bake (spec/59_main_loop_performance DESIGN 8) ──

  /**
   * @brief As `bake()`, but only the scene is read now: the grids are built
   * on the navigation worker thread and installed on a later `tick()` (or
   * `take_path()`, `bake_pending()`, `wait_bake()`), which then sends
   * `"nav_baked"` (param `"scene"`, the scene's name).
   *
   * Until then the scene keeps its previous grid, or stays unbaked. The
   * new grid starts without dynamic obstacles; the next `tick()` blocks
   * them again. A later `bake()` or `bake_async()` of the scene supersedes
   * this one; `release_scene_state()` drops it. The worker runs tasks in
   * order, so path requests queued after it wait for it.
   * @return A ticket for `wait_bake()`.
   */
  std::uint64_t bake_async(scene& sc, const nav_bake_params& params);

  /// @brief Blocks until the bake @p ticket has finished and installs it
  ///        (tests, loading screens). Returns at once for a finished,
  ///        superseded or unknown ticket.
  void wait_bake(std::uint64_t ticket);

  /// @brief True while an async bake of @p sc is queued or running.
  bool bake_pending(scene& sc) const;

  // ── Asynchronous paths (spec/59_main_loop_performance DESIGN 5.7) ──

  /**
   * @brief Queues a path search on the navigation worker thread and
   * returns at once, so a long search never stalls a frame.
   *
   * The worker searches a snapshot of the row's grid as it is now
   * (copies share their cells until the live grid is written), so
   * obstacles that move afterwards do not affect this search: listen to
   * `"nav_grid_changed"` to replan. An identical query on an unchanged
   * grid is answered from the path cache without a search. Parameters as
   * `find_path_3d()`; in a vertical-plane scene @p depth picks the row and
   * the levels are ignored, as in `find_path()`.
   *
   * The answer is collected with `take_path()`; `tick()` also sends
   * `"nav_path_ready"` (params `"ticket"`, `"found"`) for each answer that
   * arrived since the last tick. Answers wait until taken or cancelled.
   * @return A ticket, or 0 if @p sc was never baked (or is unknown).
   */
  path_ticket request_path(scene& sc, nav_point start, nav_point end, bool allow_flight = false,
      bool allow_drops = false, float depth = 0.0f);

  /// @brief The state of @p ticket; a `ready` answer is handed over and the
  ///        ticket forgotten (a later call reports `unknown`). Never blocks.
  path_result take_path(path_ticket ticket);

  /// @brief As `take_path()`, but waits for a pending answer (tests,
  ///        loading screens). Never call it every frame.
  path_result wait_path(path_ticket ticket);

  /// @brief Drops @p ticket: a queued search is skipped and an answer is
  ///        discarded. No-op for an unknown ticket.
  void cancel_path(path_ticket ticket);

  /// @brief Worker tasks (path searches and bakes) queued or running, for
  ///        tests and profiling.
  std::size_t debug_pending_paths() const;

  /// @brief True iff `bake()` has been called for @p sc at least once.
  bool debug_is_baked(scene& sc) const;

  /// @brief Number of cells in @p sc's baked grid (0 if never baked).
  std::size_t debug_cell_count(scene& sc) const;

  /// @brief Whether the cell containing @p world_point is currently
  ///        walkable (static geometry and dynamic obstacles both
  ///        considered). False if @p sc has never been baked.
  bool debug_cell_walkable(scene& sc, vec2 world_point, float depth = 0.0f) const;

  /// @brief Whether the cell containing @p world_point is *currently*
  ///        blocked by a `nav_blocking_component` (as opposed to static
  ///        geometry) -- distinguishes the two blocking sources for tests.
  bool debug_cell_dynamically_blocked(scene& sc, vec2 world_point, float depth = 0.0f) const;

  /// @brief How many times `tick()` rasterized a `nav_blocking_component`
  ///        into @p sc's grid since the last bake: once per obstacle, and
  ///        again only when its transform, shape or row changed
  ///        (spec/59_main_loop_performance/DESIGN.md section 5.4; test
  ///        introspection).
  std::size_t debug_obstacles_rasterized(scene& sc) const;

  /// @brief How many `find_path()`/`find_path_3d()` calls for @p sc were
  ///        answered from the path cache: an identical query (points,
  ///        levels, flags) on an unchanged grid returns the remembered
  ///        answer (spec/59_main_loop_performance/DESIGN.md section 5.5).
  std::size_t debug_path_cache_hits(scene& sc) const;

  /// @brief Calls @p fn with the world polygon of each tile wall baked into
  ///        @p sc's grid (`nav_grid::add_wall()`), for the same overlay.
  void for_each_wall(
      scene& sc, const std::function<void(const std::vector<vec2>&, std::optional<float> depth)>& fn) const;

  /// @brief Calls @p fn once per baked cell in @p sc whose rect overlaps
  ///        @p view_bounds -- for editor visualization only
  ///        (`NavMeshEditorWindow`'s overlay, drawn via
  ///        `render_nav_overlay()` in `src/imgui/genie_ui_renderer.cpp`).
  ///        No-op if @p sc has never been `bake()`-d.
  void for_each_cell_in_view(scene& sc, const rect& view_bounds,
                              const std::function<void(const nav_overlay_cell&)>& fn) const;

 private:
  event_manager_ptr events_;
  std::weak_ptr<asset_manager> assets_;

  struct impl;
  std::unique_ptr<impl> impl_;
};

/**
 * @brief Register `"__GenieNavManager"` in the `"genie"` bison namespace.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_nav_manager();

} // namespace bdg::genie
