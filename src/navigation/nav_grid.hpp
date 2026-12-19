// MIT License © 2026 Binary Dice Games
/**
 * @file nav_grid.hpp
 * @brief bdg::genie::nav_grid -- sparse, cost-weighted grid pathfinding
 *        primitive backing genie's navigation mesh
 *        (spec/17_navigation/DESIGN.md). Dependency-free (no bison/scene
 *        includes), mirroring `src/spatial/quad_tree.hpp`'s own self-contained
 *        design so it is unit-testable in isolation from the scene graph.
 */
#pragma once

#include "src/math/rect.hpp"
#include "src/math/vec2.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <optional>
#include <queue>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace bdg::genie {

/// @brief Integer grid cell coordinate. `level` is the storey of a volume
///        scene's floor plane (spec/54_tilemap_levels DESIGN 3.5); 0 for
///        every other grid.
struct nav_cell_coord {
  std::int32_t cx = 0;
  std::int32_t cy = 0;
  std::int32_t level = 0;

  friend bool operator==(const nav_cell_coord& a, const nav_cell_coord& b) {
    return a.cx == b.cx && a.cy == b.cy && a.level == b.level;
  }
};

/// @brief A waypoint of `nav_grid::find_path_3d()`: a world point and the
///        level it is on.
struct nav_point {
  vec2 point;
  std::int32_t level = 0;
};

/// @brief Hash functor for `nav_cell_coord`, so it can key an
///        `unordered_map` -- the grid's storage is sparse (see the class
///        doc comment), not a dense 2D array.
struct nav_cell_coord_hash {
  std::size_t operator()(const nav_cell_coord& c) const {
    return ((static_cast<std::uint64_t>(static_cast<std::uint32_t>(c.cx)) << 32) |
               static_cast<std::uint32_t>(static_cast<std::uint32_t>(c.cy))) ^
        (static_cast<std::uint64_t>(static_cast<std::uint32_t>(c.level)) * 0x9E3779B97F4A7C15ull);
  }
};

/// @brief One grid cell's baked state.
struct nav_cell {
  /// Present-and-true means traversable. A cell absent from the sparse map
  /// is equivalent to `walkable == false` -- see `nav_grid`'s class comment.
  bool walkable = false;
  /// Multiplier applied to the cost of *entering* this cell (1.0 = neutral,
  /// <1.0 = cheaper/"road", >1.0 = pricier/"rough terrain"). Authored via
  /// `nav_terrain_component` at bake time.
  float terrain_cost = 1.0f;
  /// Sideview mode only: true iff this cell is walkable and the cell
  /// directly below it is not (solid ground underfoot). Computed by
  /// `recompute_standable()`; always false in Topdown mode/before that call.
  bool standable = false;
  /// A ramp cell (`set_ramp()`): the cell step uphill, {0, 0} for none.
  std::int8_t ramp_dx = 0;
  std::int8_t ramp_dy = 0;
  /// A ramp cell's height at its low edge, in levels: cells side by side on
  /// one ramp share it.
  float ramp_low = 0.0f;

  bool is_ramp() const { return ramp_dx != 0 || ramp_dy != 0; }
};

/// @brief Which connectivity rule a baked grid was built for -- see
///        `spec/17_navigation/DESIGN.md` for the reasoning.
enum class nav_mode { topdown, sideview };

/**
 * @brief A sparse, cost-weighted grid over 2D space, with a weighted A*
 * pathfinder and two neighbor-connectivity rules (omnidirectional
 * "Topdown", and ground/jump/fall-aware "Sideview" platformer movement).
 *
 * **Sparse, not dense.** genie's own world extent is effectively unbounded
 * (`layer::kWorldExtent` is +/-1,000,000 world units -- see
 * `src/scene/layer.hpp`), so a dense 2D array sized to the whole world is
 * never safe. Cells are stored in a hash map keyed by integer coordinate;
 * an absent entry is equivalent to `walkable == false` ("blocked"), so
 * baking only ever needs to insert entries for cells actually inside the
 * navigable area, not the grid's nominal bounds.
 *
 * **Callers must pre-fill their whole navigable bounds before relying on
 * `segment_clear()` (used by jump-edge feasibility and string-pulling
 * alike).** It scans every cell in a query's bounding box, and treats an
 * *absent* cell exactly like an explicitly blocked one -- correct once the
 * bake has marked every in-bounds cell one way or the other (see
 * `nav_manager::bake()`'s two-pass "mark_open() the whole bounds, then
 * mark_blocked() the obstacle-covered cells" order), but a caller that only
 * ever calls `mark_open()` on a handful of specific cells (e.g. a
 * sparsely-populated test grid) will see "obstructions" from cells nobody
 * ever opened, not real geometry.
 *
 * **Cost model.** There is no separate edge-cost table -- the cost of
 * moving into a cell is `distance * destination_cell.terrain_cost`
 * (`distance` is 1 for an orthogonal step, sqrt(2) for a diagonal one, or
 * the actual cell-space Euclidean distance for a Sideview jump/fall edge).
 * This gives per-edge weighting (a "road" cell costs less to enter, "rough
 * terrain" costs more) without a second graph structure alongside the grid.
 * The A* heuristic (octile distance) does *not* account for `terrain_cost`
 * multipliers below 1.0, so a very cheap "road" cell can make the search
 * mildly non-admissible in principle -- acceptable for game pathfinding,
 * where "a good path, found quickly" matters more than a formal optimality
 * proof.
 *
 * **Sideview movement model** (see `platformer_neighbors()`) is a
 * simplified *reachability* rule, not a physically simulated jump arc: a
 * jump edge connects two standable cells whenever they're within the
 * configured horizontal/vertical reach and a coarse line check finds no
 * obstruction between them. A true parabolic-arc validation (derived from
 * the scene's actual Box2D gravity) is a stated follow-up, not implemented
 * here.
 */
class nav_grid {
 public:
  nav_grid(float cell_size, nav_mode mode) : cell_size_(cell_size), mode_(mode) {}

  float cell_size() const { return cell_size_; }
  nav_mode mode() const { return mode_; }
  std::size_t cell_count() const { return cells_.size(); }

  // ── Coordinate conversion ────────────────────────────────────────────

  nav_cell_coord world_to_cell(vec2 world, std::int32_t level = 0) const {
    return {static_cast<std::int32_t>(std::floor(world.x / cell_size_)),
            static_cast<std::int32_t>(std::floor(world.y / cell_size_)), level};
  }

  vec2 cell_to_world(nav_cell_coord c) const {
    return {(static_cast<float>(c.cx) + 0.5f) * cell_size_, (static_cast<float>(c.cy) + 0.5f) * cell_size_};
  }

  rect cell_rect(nav_cell_coord c) const {
    vec2 min{static_cast<float>(c.cx) * cell_size_, static_cast<float>(c.cy) * cell_size_};
    return {min, {min.x + cell_size_, min.y + cell_size_}};
  }

  // ── Baking API (used by nav_manager::bake()) ────────────────────────

  /// @brief Discards every cell, keeping `cell_size()`/`mode()`.
  void clear() {
    cells_.clear();
    walls_.clear();
    blocked_x_.clear();
    blocked_y_.clear();
  }

  /// @brief Marks @p c walkable with a neutral (1.0) terrain cost. Bake
  ///        order: mark every in-bounds cell open first, then
  ///        `mark_blocked()` the ones covered by blocking geometry, then
  ///        `apply_terrain_cost()` the ones covered by a cost zone.
  void mark_open(nav_cell_coord c) { cells_[c].walkable = true; }

  /// @brief Marks @p c blocked (removes it from the sparse map).
  void mark_blocked(nav_cell_coord c) { cells_.erase(c); }

  /// @brief Multiplies @p c's terrain cost by `max(current, multiplier)`
  ///        (so overlapping cost zones don't stack multiplicatively). No-op
  ///        if @p c isn't currently walkable.
  void apply_terrain_cost(nav_cell_coord c, float multiplier) {
    auto it = cells_.find(c);
    if (it != cells_.end() && it->second.walkable)
      it->second.terrain_cost = std::max(it->second.terrain_cost, multiplier);
  }

  /// @brief Makes the walkable cell @p c part of a ramp rising one step
  ///        @p rise_dx / @p rise_dy (one of them +-1, the other 0) per cell
  ///        uphill, whose low edge is at height @p low levels
  ///        (spec/54_tilemap_levels DESIGN 3.5). A ramp cell is entered and
  ///        left only along its rise: from below on its own level, from the
  ///        level above at its top end, or sideways from a cell of the same
  ///        ramp at the same height. No-op if @p c is not walkable.
  void set_ramp(nav_cell_coord c, int rise_dx, int rise_dy, float low) {
    auto it = cells_.find(c);
    if (it == cells_.end() || !it->second.walkable)
      return;
    it->second.ramp_dx = static_cast<std::int8_t>(rise_dx);
    it->second.ramp_dy = static_cast<std::int8_t>(rise_dy);
    it->second.ramp_low = low;
  }

  /// @brief Adds a thin obstacle, a convex polygon in world space (a tile
  ///        wall, spec/53_view_directions/DESIGN.md section 3.7): steps and
  ///        segments crossing it are refused, and cells whose centre it
  ///        covers are blocked. Call after the `mark_open()` pass.
  void add_wall(std::vector<vec2> polygon, std::int32_t level = 0) {
    if (polygon.size() < 3)
      return;
    wall w;
    w.level = level;
    w.bounds = {polygon[0], polygon[0]};
    for (vec2 p : polygon) {
      w.bounds.min = {std::min(w.bounds.min.x, p.x), std::min(w.bounds.min.y, p.y)};
      w.bounds.max = {std::max(w.bounds.max.x, p.x), std::max(w.bounds.max.y, p.y)};
    }
    w.polygon = std::move(polygon);
    const nav_cell_coord lo = world_to_cell(w.bounds.min);
    const nav_cell_coord hi = world_to_cell(w.bounds.max);
    for (std::int32_t cy = lo.cy - 1; cy <= hi.cy + 1; ++cy)
      for (std::int32_t cx = lo.cx - 1; cx <= hi.cx + 1; ++cx) {
        const vec2 centre = cell_to_world({cx, cy});
        if (crosses(w, centre, cell_to_world({cx + 1, cy})))
          blocked_x_.insert({cx, cy, level});
        if (crosses(w, centre, cell_to_world({cx, cy + 1})))
          blocked_y_.insert({cx, cy, level});
        if (crosses(w, centre, centre))
          mark_blocked({cx, cy, level});
      }
    walls_.push_back(std::move(w));
  }

  /// @brief Calls @p fn with each `add_wall()` polygon, for editor overlays.
  void for_each_wall(const std::function<void(const std::vector<vec2>&)>& fn) const {
    for (const wall& w : walls_)
      fn(w.polygon);
  }

  /// @brief False iff a wall lies between the orthogonally adjacent cells
  ///        @p a and @p b of one level.
  bool step_open(nav_cell_coord a, nav_cell_coord b) const {
    if (a.cy == b.cy)
      return blocked_x_.count({std::min(a.cx, b.cx), a.cy, a.level}) == 0;
    return blocked_y_.count({a.cx, std::min(a.cy, b.cy), a.level}) == 0;
  }

  /// @brief Recomputes every walkable cell's `standable` flag (Sideview
  ///        mode only -- see `nav_cell::standable`). Call once after every
  ///        `mark_open()`/`mark_blocked()` bake pass, before pathing.
  void recompute_standable() {
    for (auto& [coord, cell] : cells_) {
      if (!cell.walkable)
        continue;
      cell.standable = !is_walkable({coord.cx, coord.cy + 1});
    }
  }

  // ── Queries ───────────────────────────────────────────────────────

  /// @brief Calls @p fn once per baked cell, in unspecified order --
  ///        for editor visualization (e.g. an overlay drawing walkable/
  ///        blocked/cost-tinted cells) or other whole-grid introspection.
  ///        Never called by pathfinding itself.
  void for_each_cell(const std::function<void(nav_cell_coord, const nav_cell&)>& fn) const {
    for (const auto& [coord, cell] : cells_)
      fn(coord, cell);
  }

  const nav_cell* find_cell(nav_cell_coord c) const {
    auto it = cells_.find(c);
    return it == cells_.end() ? nullptr : &it->second;
  }

  bool is_walkable(nav_cell_coord c) const {
    auto it = cells_.find(c);
    return it != cells_.end() && it->second.walkable;
  }

  /// @brief Directly overwrites @p c's full state (including `standable`),
  ///        bypassing the `mark_open()`/`mark_blocked()`/
  ///        `apply_terrain_cost()` bake-time API and without a full
  ///        `recompute_standable()` pass. Used by `nav_manager`'s dynamic-
  ///        obstacle overlay to restore a cell to exactly what `find_cell()`
  ///        previously returned, once every obstacle covering it clears.
  void set_cell_state(nav_cell_coord c, const nav_cell& state) { cells_[c] = state; }

  /// @brief One neighbor-expansion result: the cell reached and the cost of
  ///        entering it from the cell `topdown_neighbors()`/
  ///        `platformer_neighbors()` was called with.
  struct nav_edge {
    nav_cell_coord to;
    float cost;
  };

  /// @brief 8-way omnidirectional neighbor expansion (Topdown mode, and any
  ///        `allow_flight` query even in Sideview mode). A diagonal move is
  ///        only included when *both* orthogonal cells adjacent to that
  ///        diagonal are also walkable ("corner-cutting prevention") -- an
  ///        agent may not path through the corner of two blocked cells that
  ///        don't actually touch.
  void topdown_neighbors(nav_cell_coord from, std::vector<nav_edge>& out) const {
    out.clear();
    static constexpr int kOffsets[8][2] = {
        {1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}};
    constexpr float kSqrt2 = 1.41421356f;
    const nav_cell* here = find_cell(from);
    for (const auto& off : kOffsets) {
      int dx = off[0], dy = off[1];
      if (dx == 0 || dy == 0) {
        if (const auto to = orthogonal_step(from, here, dx, dy))
          out.push_back({*to, find_cell(*to)->terrain_cost});
        continue;
      }
      // No diagonal step starts or ends on a ramp (spec/54 DESIGN 3.5).
      if (here && here->is_ramp())
        continue;
      nav_cell_coord to{from.cx + dx, from.cy + dy, from.level};
      const nav_cell* cell = find_cell(to);
      if (!plain(cell))
        continue;
      const nav_cell_coord side_x{from.cx + dx, from.cy, from.level}, side_y{from.cx, from.cy + dy, from.level};
      if (!plain(find_cell(side_x)) || !plain(find_cell(side_y)))
        continue; // corner-cutting prevention
      if (!step_open(from, side_x) || !step_open(side_x, to) || !step_open(from, side_y) || !step_open(side_y, to))
        continue; // no diagonal past a wall end
      out.push_back({to, kSqrt2 * cell->terrain_cost});
    }
  }

  /// @brief Ground/jump/fall-aware neighbor expansion (Sideview mode,
  ///        non-flight queries). No-op (empty @p out) unless @p from is
  ///        itself standable -- an agent mid-air (falling/jumping) is
  ///        represented by the edge that got it there, not by further
  ///        expansion from a non-standable cell.
  ///
  ///        Three edge kinds, all only ever connecting two *standable*
  ///        cells (see `nav_cell::standable`):
  ///         - **Walk**: to the standable left/right neighbor at the same
  ///           height or one cell up (a single stair-step). A one-cell step
  ///           *down* is deliberately not a separate walk offset -- it's
  ///           already exactly what the fall-edge case below produces for a
  ///           1-cell-deep drop, and including both would generate two
  ///           edges to the same cell.
  ///         - **Fall**: when the adjacent column (left/right) is open at
  ///           `from`'s height (no wall to walk into), scans straight down
  ///           that column for the first standable landing cell.
  ///         - **Jump**: to any other standable cell within
  ///           @p jump_distance (world units, horizontal) and
  ///           @p jump_height (world units, maximum *rise* -- a same-height
  ///           or descending jump is never height-limited), whose straight
  ///           line to `from` isn't obstructed (`segment_clear()`).
  /// @param jump_height    Maximum vertical rise a jump edge may cover,
  ///                       world units. Descending/level jumps are
  ///                       unrestricted by this parameter.
  /// @param jump_distance  Maximum horizontal reach a jump edge may cover,
  ///                       world units.
  void platformer_neighbors(nav_cell_coord from, float jump_height, float jump_distance,
                             std::vector<nav_edge>& out) const {
    out.clear();
    const nav_cell* from_cell = find_cell(from);
    if (!from_cell || !from_cell->walkable || !from_cell->standable)
      return;

    // Walk edges: left/right, same height or a one-cell step up (a step
    // down is the fall-edge case below, not a walk offset -- see the doc
    // comment above on why duplicating it here would double up the edge).
    static constexpr int kWalkOffsets[4][2] = {{1, 0}, {-1, 0}, {1, -1}, {-1, -1}};
    for (const auto& off : kWalkOffsets) {
      nav_cell_coord to{from.cx + off[0], from.cy + off[1]};
      const nav_cell* tc = find_cell(to);
      if (!tc || !tc->walkable || !tc->standable)
        continue;
      float dist = std::sqrt(static_cast<float>(off[0] * off[0] + off[1] * off[1]));
      out.push_back({to, dist * tc->terrain_cost});
    }

    // Fall edges: step into an open, non-standable adjacent cell (nothing
    // blocking the step, but no ground right there either -- a ledge) and
    // land on the first standable cell reached scanning straight down from
    // it. A *blocked* adjacent cell is a wall (no step possible at all); a
    // *standable* adjacent cell is already covered by the walk edges above.
    constexpr std::int32_t kMaxFallCells = 256;
    for (int dir : {1, -1}) {
      nav_cell_coord adjacent{from.cx + dir, from.cy};
      const nav_cell* ac = find_cell(adjacent);
      if (!ac || !ac->walkable || ac->standable)
        continue;
      for (std::int32_t cy = adjacent.cy; cy <= adjacent.cy + kMaxFallCells; ++cy) {
        nav_cell_coord probe{adjacent.cx, cy};
        const nav_cell* pc = find_cell(probe);
        if (!pc || !pc->walkable)
          break; // fell into a blocked cell / off the grid -- no landing.
        if (pc->standable) {
          float dist = static_cast<float>(cy - from.cy);
          out.push_back({probe, dist * pc->terrain_cost});
          break;
        }
        // Still open air at this depth -- keep falling.
      }
    }

    // Jump edges: any other standable cell within reach and unobstructed.
    std::int32_t dist_cells = static_cast<std::int32_t>(std::ceil(jump_distance / cell_size_));
    std::int32_t height_cells = static_cast<std::int32_t>(std::floor(jump_height / cell_size_));
    constexpr float kJumpCostMultiplier = 1.1f; // slightly prefer walking/falling when both reach the goal.
    for (std::int32_t dcx = -dist_cells; dcx <= dist_cells; ++dcx) {
      for (std::int32_t dcy = -dist_cells; dcy <= dist_cells; ++dcy) {
        if (std::abs(dcx) <= 1 && std::abs(dcy) <= 1)
          continue; // already covered by walk/fall edges above.
        float world_dx = static_cast<float>(dcx) * cell_size_;
        if (std::abs(world_dx) > jump_distance + 1e-4f)
          continue;
        if (dcy < -height_cells)
          continue; // rise exceeds jump_height (dcy negative == candidate is higher).
        nav_cell_coord to{from.cx + dcx, from.cy + dcy};
        const nav_cell* tc = find_cell(to);
        if (!tc || !tc->walkable || !tc->standable)
          continue;
        if (!segment_clear(cell_to_world(from), cell_to_world(to)))
          continue;
        float dist = std::sqrt(static_cast<float>(dcx * dcx + dcy * dcy));
        out.push_back({to, dist * kJumpCostMultiplier * tc->terrain_cost});
      }
    }
  }

  /// @brief True iff the straight segment from @p a to @p b crosses no
  ///        wall (`add_wall()`) and no blocked cell, checked via `rect::intersect_ray()` against every
  ///        blocked cell whose rect falls within the segment's own bounding
  ///        box (never a full-grid scan). Used for Sideview jump-edge
  ///        feasibility and world-space path string-pulling alike.
  ///        A ramp cell obstructs like a blocked one: it is entered only
  ///        along its rise. Only @p level's walls and cells are checked.
  bool segment_clear(vec2 a, vec2 b, std::int32_t level = 0) const {
    for (const wall& w : walls_)
      if (w.level == level && crosses(w, a, b))
        return false;
    nav_cell_coord ca = world_to_cell(a);
    nav_cell_coord cb = world_to_cell(b);
    std::int32_t min_cx = std::min(ca.cx, cb.cx) - 1, max_cx = std::max(ca.cx, cb.cx) + 1;
    std::int32_t min_cy = std::min(ca.cy, cb.cy) - 1, max_cy = std::max(ca.cy, cb.cy) + 1;
    vec2 dir = b - a;
    for (std::int32_t cy = min_cy; cy <= max_cy; ++cy) {
      for (std::int32_t cx = min_cx; cx <= max_cx; ++cx) {
        nav_cell_coord c{cx, cy, level};
        if (plain(find_cell(c)))
          continue; // only blocked (or ramp) cells can obstruct.
        if (cell_rect(c).intersect_ray(a, dir).hit)
          return false;
      }
    }
    return true;
  }

  /// @brief Nearest walkable cell to @p world, searching outward in
  ///        expanding square rings (Chebyshev distance) up to
  ///        @p max_search_cells. Needed since an arbitrary world point
  ///        (e.g. flush against a wall) may itself land in a blocked cell.
  std::optional<nav_cell_coord> nearest_walkable(
      vec2 world, int max_search_cells = 32, std::int32_t level = 0) const {
    nav_cell_coord center = world_to_cell(world, level);
    if (is_walkable(center))
      return center;
    for (int r = 1; r <= max_search_cells; ++r) {
      for (int dx = -r; dx <= r; ++dx) {
        for (int dy = -r; dy <= r; ++dy) {
          if (std::max(std::abs(dx), std::abs(dy)) != r)
            continue; // only this ring's boundary, interior already checked at a smaller r.
          nav_cell_coord c{center.cx + dx, center.cy + dy, level};
          if (is_walkable(c))
            return c;
        }
      }
    }
    return std::nullopt;
  }

  /**
   * @brief Finds a cost-weighted path between two arbitrary world points.
   *
   * Snaps @p start/@p end to their nearest walkable cell (`nearest_walkable()`),
   * runs weighted A* over `topdown_neighbors()` (Topdown mode, or any
   * @p allow_flight query) or `platformer_neighbors()` (Sideview mode,
   * non-flight), then string-pulls the resulting cell-center waypoints into
   * a shorter, natural-looking polyline via `segment_clear()`.
   *
   * @param jump_height           Sideview only -- see `platformer_neighbors()`.
   * @param jump_distance         Sideview only -- see `platformer_neighbors()`.
   * @param allow_flight          Bypasses standable-ness even in Sideview
   *                              mode, using the same omnidirectional
   *                              connectivity Topdown mode always uses.
   * @param max_search_cells_for_snap  Passed through to `nearest_walkable()`
   *                              for both endpoints.
   * @return World-space waypoints from (near) @p start to (near) @p end, or
   *         `std::nullopt` if no walkable cell was found near either
   *         endpoint or no path connects them.
   */
  std::optional<std::vector<vec2>> find_path(vec2 start, vec2 end, float jump_height = 0.0f,
                                              float jump_distance = 0.0f, bool allow_flight = false,
                                              int max_search_cells_for_snap = 32) const {
    auto path = find_path_3d(
        {start, 0}, {end, 0}, jump_height, jump_distance, allow_flight, max_search_cells_for_snap);
    if (!path)
      return std::nullopt;
    std::vector<vec2> out;
    out.reserve(path->size());
    for (const nav_point& p : *path)
      out.push_back(p.point);
    return out;
  }

  /**
   * @brief `find_path()` across levels (spec/54_tilemap_levels DESIGN 3.5):
   *        @p start and @p end each name the level they are on, and the path
   *        climbs and descends ramps between them. Each waypoint carries its
   *        level. String pulling never skips a waypoint on a ramp or one
   *        where the level changes.
   */
  std::optional<std::vector<nav_point>> find_path_3d(nav_point start, nav_point end, float jump_height = 0.0f,
      float jump_distance = 0.0f, bool allow_flight = false, int max_search_cells_for_snap = 32) const {
    auto start_cell = nearest_walkable(start.point, max_search_cells_for_snap, start.level);
    auto end_cell = nearest_walkable(end.point, max_search_cells_for_snap, end.level);
    if (!start_cell || !end_cell)
      return std::nullopt;

    auto cell_path = search_cells(*start_cell, *end_cell, allow_flight, jump_height, jump_distance);
    if (!cell_path)
      return std::nullopt;

    // Parallel world-point / cumulative-A*-cost arrays -- string_pull()
    // needs the cost side too (not just geometry), see its own doc comment
    // on why a purely geometric string-pull would silently undo
    // cost-weighted routing.
    const std::vector<nav_cell_coord>& cells = cell_path->cells;
    std::vector<nav_point> waypoints;
    std::vector<float> cumulative_cost;
    std::vector<bool> on_ramp;
    waypoints.reserve(cells.size() + 1);
    cumulative_cost.reserve(cells.size() + 1);
    auto ramp_cell = [&](nav_cell_coord c) {
      const nav_cell* cell = find_cell(c);
      return cell && cell->is_ramp();
    };
    waypoints.push_back({start.point, cells.front().level});
    cumulative_cost.push_back(0.0f);
    on_ramp.push_back(ramp_cell(cells.front()));
    for (std::size_t i = 1; i + 1 < cells.size(); ++i) {
      waypoints.push_back({cell_to_world(cells[i]), cells[i].level});
      cumulative_cost.push_back(cell_path->cost[i]);
      on_ramp.push_back(ramp_cell(cells[i]));
    }
    waypoints.push_back({end.point, cells.back().level});
    cumulative_cost.push_back(cell_path->cost.back());
    on_ramp.push_back(ramp_cell(cells.back()));

    return string_pull(waypoints, cumulative_cost, on_ramp);
  }

 private:
  struct wall {
    std::vector<vec2> polygon;
    rect bounds;
    std::int32_t level = 0;
  };

  /// @brief A walkable cell that is not a ramp.
  static bool plain(const nav_cell* c) { return c && c->walkable && !c->is_ramp(); }

  /// @brief A walkable cell of the ramp rising @p rx / @p ry.
  static bool ramp_of(const nav_cell* c, int rx, int ry) {
    return c && c->walkable && c->ramp_dx == rx && c->ramp_dy == ry;
  }

  /// @brief Where an orthogonal step @p dx / @p dy from @p from (whose cell is
  ///        @p here) arrives, or nullopt if it is refused: blocked, across a
  ///        wall, or into or out of a ramp other than along its rise
  ///        (spec/54_tilemap_levels DESIGN 3.5). Ramps change the level: the
  ///        step uphill off a ramp's top end climbs to the level above, and
  ///        the step from there back onto it descends.
  std::optional<nav_cell_coord> orthogonal_step(nav_cell_coord from, const nav_cell* here, int dx, int dy) const {
    const nav_cell_coord same{from.cx + dx, from.cy + dy, from.level};
    const nav_cell* there = find_cell(same);
    const nav_cell_coord below{same.cx, same.cy, from.level - 1};
    if (here && here->is_ramp()) {
      const int rx = here->ramp_dx, ry = here->ramp_dy;
      if (dx == rx && dy == ry) {
        // Uphill: on along the ramp, or off its top end onto the level above.
        if (ramp_of(there, rx, ry))
          return step_open(from, same) ? std::optional{same} : std::nullopt;
        const nav_cell_coord up{same.cx, same.cy, from.level + 1};
        const nav_cell* above = find_cell(up);
        if (plain(above) || ramp_of(above, rx, ry))
          return up;
        return std::nullopt;
      }
      if (dx == -rx && dy == -ry) {
        // Downhill: off the low end, or onto the top of the ramp below.
        if (plain(there) || ramp_of(there, rx, ry))
          return step_open(from, same) ? std::optional{same} : std::nullopt;
        if (ramp_of(find_cell(below), rx, ry))
          return below;
        return std::nullopt;
      }
      // Sideways only to the same ramp at the same height.
      if (ramp_of(there, rx, ry) && std::abs(there->ramp_low - here->ramp_low) < 1e-4f && step_open(from, same))
        return same;
      return std::nullopt;
    }
    if (plain(there))
      return step_open(from, same) ? std::optional{same} : std::nullopt;
    // Onto a ramp at its low end, walking uphill.
    if (ramp_of(there, dx, dy))
      return step_open(from, same) ? std::optional{same} : std::nullopt;
    // Down onto the top end of a ramp of the level below, walking downhill.
    if (const nav_cell* down = find_cell(below); ramp_of(down, -dx, -dy) &&
        !ramp_of(find_cell({from.cx, from.cy, from.level - 1}), -dx, -dy))
      return below;
    return std::nullopt;
  }

  /// @brief True iff segment @p a @p b touches the convex polygon of @p w
  ///        (either winding).
  static bool crosses(const wall& w, vec2 a, vec2 b) {
    if (std::max(a.x, b.x) < w.bounds.min.x || std::min(a.x, b.x) > w.bounds.max.x ||
        std::max(a.y, b.y) < w.bounds.min.y || std::min(a.y, b.y) > w.bounds.max.y)
      return false;
    const std::size_t n = w.polygon.size();
    float area = 0.0f;
    for (std::size_t i = 0; i < n; ++i) {
      const vec2 p = w.polygon[i], q = w.polygon[(i + 1) % n];
      area += p.x * q.y - q.x * p.y;
    }
    const float sign = area >= 0.0f ? 1.0f : -1.0f;
    float enter = 0.0f, exit = 1.0f;
    for (std::size_t i = 0; i < n; ++i) {
      const vec2 p = w.polygon[i], q = w.polygon[(i + 1) % n];
      // Signed distance-like value, >= 0 inside this edge.
      auto side = [&](vec2 v) { return sign * ((q.x - p.x) * (v.y - p.y) - (q.y - p.y) * (v.x - p.x)); };
      const float sa = side(a), sb = side(b);
      if (sa < 0.0f && sb < 0.0f)
        return false;
      if (sa < 0.0f)
        enter = std::max(enter, sa / (sa - sb));
      else if (sb < 0.0f)
        exit = std::min(exit, sa / (sa - sb));
    }
    return enter <= exit;
  }

  /// @brief Cell path found by `search_cells()`, paired with each cell's
  ///        cumulative A* cost from the start (`cost[0] == 0`) -- carried
  ///        alongside the coordinates so `string_pull()` can compare a
  ///        candidate shortcut's *actual* terrain cost against what the
  ///        search already knows the real route costs, not just check
  ///        whether the shortcut is geometrically unobstructed.
  struct cell_path_result {
    std::vector<nav_cell_coord> cells;
    std::vector<float> cost;
  };

  /// @brief Weighted A* over cell coordinates. Returns the raw cell path
  ///        (inclusive of @p start/@p goal) or `std::nullopt` if
  ///        unreachable.
  std::optional<cell_path_result> search_cells(nav_cell_coord start, nav_cell_coord goal, bool allow_flight,
                                                float jump_height, float jump_distance) const {
    if (!is_walkable(start) || !is_walkable(goal))
      return std::nullopt;
    if (start == goal)
      return cell_path_result{{start}, {0.0f}};

    bool use_platformer = mode_ == nav_mode::sideview && !allow_flight;

    struct open_entry {
      float f;
      nav_cell_coord coord;
    };
    struct open_cmp {
      bool operator()(const open_entry& a, const open_entry& b) const { return a.f > b.f; }
    };

    auto heuristic = [&](nav_cell_coord c) {
      float dx = std::abs(static_cast<float>(c.cx - goal.cx));
      float dy = std::abs(static_cast<float>(c.cy - goal.cy));
      constexpr float kSqrt2 = 1.41421356f;
      return (dx + dy) + (kSqrt2 - 2.0f) * std::min(dx, dy);
    };

    std::unordered_map<nav_cell_coord, float, nav_cell_coord_hash> g_score;
    std::unordered_map<nav_cell_coord, nav_cell_coord, nav_cell_coord_hash> came_from;
    std::unordered_map<nav_cell_coord, bool, nav_cell_coord_hash> closed;
    std::priority_queue<open_entry, std::vector<open_entry>, open_cmp> open;

    g_score[start] = 0.0f;
    open.push({heuristic(start), start});

    std::vector<nav_edge> neighbors;
    while (!open.empty()) {
      nav_cell_coord current = open.top().coord;
      open.pop();
      if (closed[current])
        continue; // stale entry (a cheaper path to `current` was already found).
      closed[current] = true;

      if (current == goal) {
        std::vector<nav_cell_coord> path{goal};
        nav_cell_coord c = goal;
        while (true) {
          auto it = came_from.find(c);
          if (it == came_from.end())
            break;
          c = it->second;
          path.push_back(c);
        }
        std::reverse(path.begin(), path.end());
        std::vector<float> cost;
        cost.reserve(path.size());
        for (const nav_cell_coord& p : path)
          cost.push_back(g_score.at(p));
        return cell_path_result{std::move(path), std::move(cost)};
      }

      if (use_platformer)
        platformer_neighbors(current, jump_height, jump_distance, neighbors);
      else
        topdown_neighbors(current, neighbors);

      float current_g = g_score[current];
      for (const nav_edge& edge : neighbors) {
        if (closed[edge.to])
          continue;
        float tentative_g = current_g + edge.cost;
        auto it = g_score.find(edge.to);
        if (it == g_score.end() || tentative_g < it->second) {
          g_score[edge.to] = tentative_g;
          came_from[edge.to] = current;
          open.push({tentative_g + heuristic(edge.to), edge.to});
        }
      }
    }
    return std::nullopt;
  }

  /// @brief Estimates the terrain-weighted cost of the straight segment
  ///        from @p a to @p b by sampling it at roughly half-a-cell
  ///        intervals and summing each sample's cell `terrain_cost`,
  ///        weighted by the segment length each sample stands in for. A
  ///        sample landing in a cell with no baked data (should not happen
  ///        for a `segment_clear()`-approved segment, but guarded anyway)
  ///        contributes a large sentinel cost rather than silently treating
  ///        unknown terrain as free.
  ///
  ///        The result is in cell units (lengths divided by `cell_size()`),
  ///        like A*'s step costs (one orthogonal step = `terrain_cost`), so
  ///        `string_pull()` can compare the two at any cell size.
  float estimate_segment_cost(vec2 a, vec2 b, std::int32_t level = 0) const {
    vec2 delta = b - a;
    float length = delta.length();
    if (length <= 1e-6f)
      return 0.0f;
    int samples = std::max(1, static_cast<int>(std::ceil(length / (cell_size_ * 0.5f))));
    float step_length = length / cell_size_ / static_cast<float>(samples); // in cells.
    float total = 0.0f;
    for (int s = 0; s < samples; ++s) {
      float t = (static_cast<float>(s) + 0.5f) / static_cast<float>(samples);
      vec2 sample_point = a + delta * t;
      const nav_cell* cell = find_cell(world_to_cell(sample_point, level));
      constexpr float kUnknownCellCostSentinel = 1000.0f;
      total += (cell && cell->walkable ? cell->terrain_cost : kUnknownCellCostSentinel) * step_length;
    }
    return total;
  }

  /// @brief Cost-aware string-pulling: walk @p points (paired with each
  ///        one's cumulative A* cost from the start in @p cumulative_cost,
  ///        same length), at each step keeping the farthest later point
  ///        that is both in unobstructed line of sight (`segment_clear()`)
  ///        *and* whose direct terrain cost (`estimate_segment_cost()`)
  ///        isn't meaningfully worse than what the search itself found for
  ///        that same span (`cumulative_cost[j] - cumulative_cost[i]`).
  ///
  ///        The cost check is what keeps this from being a purely
  ///        geometric shortcut-finder: on a fully open but unevenly costed
  ///        grid (a "rough terrain" patch with nothing physically blocking
  ///        it), every point is in line of sight of every other one, so a
  ///        geometry-only string-pull would collapse a cost-avoiding detour
  ///        straight back through the expensive patch it was built to
  ///        avoid. Comparing against the search's own cumulative cost
  ///        preserves the routing decision while still collapsing the
  ///        genuinely redundant waypoints a uniform-cost stretch produces.
  ///
  ///        Across levels, a shortcut stays on one level and never skips a
  ///        point on a ramp (@p on_ramp): ramps are climbed cell by cell.
  std::vector<nav_point> string_pull(const std::vector<nav_point>& points, const std::vector<float>& cumulative_cost,
      const std::vector<bool>& on_ramp) const {
    if (points.size() <= 2)
      return points;
    constexpr float kCostTolerance = 1.01f; // 1% slack for sampling/rounding noise.
    std::vector<nav_point> result;
    result.push_back(points.front());
    std::size_t i = 0;
    while (i < points.size() - 1) {
      std::size_t farthest = i + 1;
      for (std::size_t j = i + 2; j < points.size() && !on_ramp[i]; ++j) {
        // Point j - 1 is skipped over: it must be a plain point of i's level.
        if (on_ramp[j - 1] || points[j - 1].level != points[i].level || points[j].level != points[i].level)
          break;
        if (!segment_clear(points[i].point, points[j].point, points[i].level))
          continue;
        float path_cost = cumulative_cost[j] - cumulative_cost[i];
        float direct_cost = estimate_segment_cost(points[i].point, points[j].point, points[i].level);
        if (direct_cost <= path_cost * kCostTolerance + 1e-4f)
          farthest = j;
      }
      result.push_back(points[farthest]);
      i = farthest;
    }
    return result;
  }

  float cell_size_;
  nav_mode mode_;
  std::unordered_map<nav_cell_coord, nav_cell, nav_cell_coord_hash> cells_;
  std::vector<wall> walls_;
  /// Cells whose step to +x / +y crosses a wall.
  std::unordered_set<nav_cell_coord, nav_cell_coord_hash> blocked_x_, blocked_y_;
};

} // namespace bdg::genie
