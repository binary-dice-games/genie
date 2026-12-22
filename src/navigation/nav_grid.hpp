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
#include <array>
#include <atomic>
#include <bitset>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <queue>
#include <unordered_map>
#include <unordered_set>
#include <utility>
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
/// @brief Sparse cell storage of `nav_grid`: chunks of 32x32 cells per
///        level, each with a presence bit per cell
///        (spec/59_main_loop_performance/DESIGN.md section 5.1). Behaves as
///        the map of present cells it replaces: `find()` is null for an
///        absent cell, `operator[]` inserts a default one. A lookup hashes
///        the chunk, not the cell, over a map about a thousand times
///        smaller; cells of one chunk are contiguous.
///
///        Copies share chunks (section 5.7): a copy costs one pointer per
///        chunk, and a write clones only the chunk it touches while another
///        copy still holds it. A copy may be read on another thread while
///        the original is written: the original never writes a shared chunk.
class nav_cell_store {
 public:
  nav_cell_store() = default;
  nav_cell_store(const nav_cell_store& other) : chunks_(other.chunks_), size_(other.size_) {}
  nav_cell_store(nav_cell_store&& other) noexcept : chunks_(std::move(other.chunks_)), size_(other.size_) {
    other.chunks_.clear();
    other.size_ = 0;
    other.restamp();
  }
  nav_cell_store& operator=(nav_cell_store other) noexcept {
    chunks_.swap(other.chunks_);
    std::swap(size_, other.size_);
    restamp();
    other.restamp();
    return *this;
  }

  std::size_t size() const { return size_; }

  void clear() {
    chunks_.clear();
    size_ = 0;
    restamp();
  }

  /// The present cell at @p c, or null. Remembers, per thread, the last
  /// chunk found: neighbour lookups of one search step share a chunk, so
  /// most calls skip the hash. The memo is keyed by a stamp that is
  /// unique across stores and renewed whenever this store's chunk set
  /// changes (a chunk added, dropped or cloned), so it never names a chunk
  /// this store does not hold.
  const nav_cell* find(nav_cell_coord c) const {
    struct chunk_memo {
      std::uint64_t stamp = 0;
      nav_cell_coord key{};
      const chunk* ch = nullptr;
    };
    thread_local chunk_memo memo;
    const nav_cell_coord key = key_of(c);
    if (memo.stamp != stamp_ || !(memo.key == key)) {
      auto it = chunks_.find(key);
      memo = {stamp_, key, it == chunks_.end() ? nullptr : it->second.get()};
    }
    if (!memo.ch)
      return nullptr;
    const std::size_t i = index_of(c);
    return memo.ch->present[i] ? &memo.ch->cells[i] : nullptr;
  }

  /// The present cell at @p c for writing (its chunk unshared first), or
  /// null.
  nav_cell* find(nav_cell_coord c) {
    auto it = chunks_.find(key_of(c));
    if (it == chunks_.end() || !it->second->present[index_of(c)])
      return nullptr;
    return &writable(it->second).cells[index_of(c)];
  }

  bool contains(nav_cell_coord c) const { return static_cast<const nav_cell_store&>(*this).find(c) != nullptr; }

  /// The cell at @p c, inserted as a default `nav_cell` if absent.
  nav_cell& operator[](nav_cell_coord c) {
    auto& slot = chunks_[key_of(c)];
    if (!slot) {
      slot = std::make_shared<chunk>();
      restamp();
    }
    chunk& ch = writable(slot);
    const std::size_t i = index_of(c);
    if (!ch.present[i]) {
      ch.present[i] = true;
      ch.cells[i] = nav_cell{};
      ++ch.count;
      ++size_;
    }
    return ch.cells[i];
  }

  void erase(nav_cell_coord c) {
    auto it = chunks_.find(key_of(c));
    if (it == chunks_.end())
      return;
    const std::size_t i = index_of(c);
    if (!it->second->present[i])
      return;
    --size_;
    if (it->second->count == 1) {
      chunks_.erase(it);
      restamp();
      return;
    }
    chunk& ch = writable(it->second);
    ch.present[i] = false;
    --ch.count;
  }

  /// Calls @p fn(coord, cell) for every present cell, in unspecified order.
  template <typename Fn>
  void for_each(Fn&& fn) const {
    for (const auto& [key, ch] : chunks_)
      for (std::size_t i = 0; i < kChunkCells; ++i)
        if (ch->present[i])
          fn(coord_of(key, i), static_cast<const nav_cell&>(ch->cells[i]));
  }

  /// Calls @p fn(key, slot, cell) for every present cell, chunk by chunk:
  /// `key` names the chunk (`chunk_key()`), `slot` the cell in it
  /// (`chunk_slot()`), in [0, `kChunkCells`).
  template <typename Fn>
  void for_each_by_chunk(Fn&& fn) const {
    for (const auto& [key, ch] : chunks_)
      for (std::size_t i = 0; i < kChunkCells; ++i)
        if (ch->present[i])
          fn(key, i, static_cast<const nav_cell&>(ch->cells[i]));
  }

  std::size_t chunk_count() const { return chunks_.size(); }

  /// The revision of chunk @p key (`chunk_key()`): unchanged while its
  /// cells are, in this store and in copies sharing it; 0 when absent.
  std::uint64_t chunk_revision(nav_cell_coord key) const {
    auto it = chunks_.find(key);
    return it == chunks_.end() ? 0 : it->second->revision;
  }

  /// The chunk holding @p c, and @p c's slot in it.
  static nav_cell_coord chunk_key(nav_cell_coord c) { return key_of(c); }
  static std::size_t chunk_slot(nav_cell_coord c) { return index_of(c); }
  static nav_cell_coord cell_at(nav_cell_coord key, std::size_t slot) { return coord_of(key, slot); }

  /// As above, with writable cells (every chunk unshared first).
  template <typename Fn>
  void for_each(Fn&& fn) {
    for (auto& [key, ptr] : chunks_) {
      chunk& ch = writable(ptr);
      for (std::size_t i = 0; i < kChunkCells; ++i)
        if (ch.present[i])
          fn(coord_of(key, i), ch.cells[i]);
    }
  }

 private:
  static constexpr int kShift = 5;
  static constexpr std::int32_t kMask = (1 << kShift) - 1;

 public:
  /// Cells per chunk (32 x 32 of one level).
  static constexpr std::size_t kChunkCells = std::size_t{1} << (2 * kShift);

 private:
  struct chunk {
    std::array<nav_cell, kChunkCells> cells{};
    std::bitset<kChunkCells> present;
    std::uint32_t count = 0;
    /// Renewed (process-wide unique) on every write access: a chunk that
    /// kept its revision kept its cells (`chunk_revision()`).
    std::uint64_t revision = 0;
  };
  static nav_cell_coord key_of(nav_cell_coord c) { return {c.cx >> kShift, c.cy >> kShift, c.level}; }
  static std::size_t index_of(nav_cell_coord c) {
    return static_cast<std::size_t>(((c.cy & kMask) << kShift) | (c.cx & kMask));
  }
  static nav_cell_coord coord_of(nav_cell_coord key, std::size_t i) {
    return {(key.cx << kShift) | static_cast<std::int32_t>(i & kMask),
        (key.cy << kShift) | static_cast<std::int32_t>(i >> kShift), key.level};
  }
  /// @p ptr's chunk for writing: cloned first while a copy shares it. Only
  /// this store's thread copies it, so a count of 1 cannot grow under us.
  chunk& writable(std::shared_ptr<chunk>& ptr) {
    if (ptr.use_count() > 1) {
      ptr = std::make_shared<chunk>(*ptr);
      restamp();
    }
    ptr->revision = next_stamp();
    return *ptr;
  }
  static std::uint64_t next_stamp() {
    static std::atomic<std::uint64_t> counter{0};
    return counter.fetch_add(1, std::memory_order_relaxed) + 1;
  }
  void restamp() { stamp_ = next_stamp(); }

  std::unordered_map<nav_cell_coord, std::shared_ptr<chunk>, nav_cell_coord_hash> chunks_;
  std::size_t size_ = 0;
  std::uint64_t stamp_ = next_stamp();
};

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

  /// @brief Changes on every call that can change cells, walls or levels
  ///        (each bake-time mutator and `set_cell_state()`), so a memo of a
  ///        query result is valid while it is unchanged
  ///        (spec/59_main_loop_performance/DESIGN.md section 5.1). Drawn
  ///        from one process-wide counter: two grids (or a grid rebuilt in
  ///        place) never share a version unless one is a copy of the other
  ///        in the same state. It may move without an actual change; it
  ///        never stays put across one. A moved-from grid is unspecified.
  std::uint64_t version() const { return version_; }

  /// @brief As `version()`, but moves only when something other than cell
  ///        contents changes: walls, floors, air obstacles or the volume.
  ///        With `chunk_revision()` it tells a cache which parts of a grid
  ///        changed (`nav_hierarchy`).
  std::uint64_t layout_revision() const { return layout_; }

  /// @brief The revision of the 32x32 chunk of one level holding @p c
  ///        (`nav_cell_store::chunk_revision()`); 0 if it holds no cell.
  std::uint64_t chunk_revision_at(nav_cell_coord c) const {
    return cells_.chunk_revision(nav_cell_store::chunk_key(c));
  }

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
    version_ = next_version();
    layout_ = next_version();
    cells_.clear();
    invalidate_regions();
    geo_ = std::make_shared<const wall_geometry>();
  }

  // ── Volume (spec/54_tilemap_levels DESIGN 3.5) ──────────────────────

  /// @brief Makes this grid a navigation volume: levels 0 to @p top_level
  ///        over the cells @p lo to @p hi (inclusive), each level
  ///        @p level_cells cells tall. Level 0 is ground within the bounds
  ///        (`mark_open()` it as before); a higher level is walkable only on
  ///        its floors (`mark_floor()`) and is otherwise air, which a drop
  ///        falls through and a flying query flies in.
  void set_volume(nav_cell_coord lo, nav_cell_coord hi, std::int32_t top_level, float level_cells) {
    version_ = next_version();
    layout_ = next_version();
    invalidate_regions();
    volume_ = true;
    volume_lo_ = lo;
    volume_hi_ = hi;
    top_level_ = top_level;
    level_cells_ = std::max(level_cells, 1e-3f);
  }

  /// @brief Opens @p c as a floor (or ramp) cell of a level above the
  ///        ground: walkable, and a solid plane flying cannot cross.
  void mark_floor(nav_cell_coord c) {
    version_ = next_version();
    geometry().floors.insert(c);
    mark_open(c);
  }

  /// @brief Whether level @p c.level has a floor or ramp at @p c (blocked
  ///        or not). Level 0 is ground: true within the volume.
  bool has_floor(nav_cell_coord c) const {
    if (c.level == 0)
      return !volume_ || in_volume(c);
    return geo_->floors.count(c) != 0;
  }

  /// @brief Whether a flying query may occupy @p c: inside the volume, and an
  ///        open floor or ground cell, or air no obstacle covers. Outside a
  ///        volume, `is_walkable()`.
  bool is_flyable(nav_cell_coord c) const {
    if (!volume_)
      return is_walkable(c);
    if (!in_volume(c))
      return false;
    if (has_floor(c))
      return is_walkable(c);
    return geo_->air_blocked.count(c) == 0;
  }

  /// @brief Marks @p c walkable with a neutral (1.0) terrain cost. Bake
  ///        order: mark every in-bounds cell open first, then
  ///        `mark_blocked()` the ones covered by blocking geometry, then
  ///        `apply_terrain_cost()` the ones covered by a cost zone.
  void mark_open(nav_cell_coord c) {
    version_ = next_version();
    nav_cell& cell = cells_[c];
    if (!cell.walkable)
      invalidate_regions(); // may join regions
    cell.walkable = true;
  }

  /// @brief Marks @p c blocked (removes it from the sparse map). In a
  ///        volume, air above the ground is blocked for flying queries.
  void mark_blocked(nav_cell_coord c) {
    version_ = next_version();
    cells_.erase(c);
    if (volume_ && c.level != 0 && !geo_->floors.count(c) && !geo_->air_blocked.count(c))
      geometry().air_blocked.insert(c);
  }

  /// @brief Multiplies @p c's terrain cost by `max(current, multiplier)`
  ///        (so overlapping cost zones don't stack multiplicatively). No-op
  ///        if @p c isn't currently walkable.
  void apply_terrain_cost(nav_cell_coord c, float multiplier) {
    version_ = next_version();
    auto* it = cells_.find(c);
    if (it && it->walkable)
      it->terrain_cost = std::max(it->terrain_cost, multiplier);
  }

  /// @brief Makes the walkable cell @p c part of a ramp rising one step
  ///        @p rise_dx / @p rise_dy (one of them +-1, the other 0) per cell
  ///        uphill, whose low edge is at height @p low levels
  ///        (spec/54_tilemap_levels DESIGN 3.5). A ramp cell is entered and
  ///        left only along its rise: from below on its own level, from the
  ///        level above at its top end, or sideways from a cell of the same
  ///        ramp at the same height. No-op if @p c is not walkable.
  void set_ramp(nav_cell_coord c, int rise_dx, int rise_dy, float low) {
    version_ = next_version();
    invalidate_regions();
    auto* it = cells_.find(c);
    if (!it || !it->walkable)
      return;
    it->ramp_dx = static_cast<std::int8_t>(rise_dx);
    it->ramp_dy = static_cast<std::int8_t>(rise_dy);
    it->ramp_low = low;
  }

  /// @brief Adds a thin obstacle, a convex polygon in world space (a tile
  ///        wall, spec/53_view_directions/DESIGN.md section 3.7): steps and
  ///        segments crossing it are refused, and cells whose centre it
  ///        covers are blocked. Call after the `mark_open()` pass.
  void add_wall(std::vector<vec2> polygon, std::int32_t level = 0) {
    version_ = next_version();
    if (polygon.size() < 3)
      return;
    invalidate_regions();
    wall w;
    w.level = level;
    w.bounds = {polygon[0], polygon[0]};
    for (vec2 p : polygon) {
      w.bounds.min = {std::min(w.bounds.min.x, p.x), std::min(w.bounds.min.y, p.y)};
      w.bounds.max = {std::max(w.bounds.max.x, p.x), std::max(w.bounds.max.y, p.y)};
    }
    w.polygon = std::move(polygon);
    wall_geometry& geo = geometry(); // stays valid: geo_ is unshared now
    const nav_cell_coord lo = world_to_cell(w.bounds.min);
    const nav_cell_coord hi = world_to_cell(w.bounds.max);
    for (std::int32_t cy = lo.cy - 1; cy <= hi.cy + 1; ++cy)
      for (std::int32_t cx = lo.cx - 1; cx <= hi.cx + 1; ++cx) {
        const vec2 centre = cell_to_world({cx, cy});
        if (crosses(w, centre, cell_to_world({cx + 1, cy})))
          geo.blocked_x.insert({cx, cy, level});
        if (crosses(w, centre, cell_to_world({cx, cy + 1})))
          geo.blocked_y.insert({cx, cy, level});
        if (crosses(w, centre, centre))
          mark_blocked({cx, cy, level});
      }
    // Bucket by the wall's bounds (closed), so segment_clear() tests only
    // the walls of the buckets along a segment.
    const auto index = static_cast<std::uint32_t>(geo.walls.size());
    const float bucket = cell_size_ * static_cast<float>(kWallBucketCells);
    for (std::int32_t by = bucket_index(w.bounds.min.y, bucket); by <= bucket_index(w.bounds.max.y, bucket); ++by)
      for (std::int32_t bx = bucket_index(w.bounds.min.x, bucket); bx <= bucket_index(w.bounds.max.x, bucket); ++bx)
        geo.wall_buckets[{bx, by, level}].push_back(index);
    geo.walls.push_back(std::move(w));
  }

  /// @brief Calls @p fn with each `add_wall()` polygon, for editor overlays.
  void for_each_wall(const std::function<void(const std::vector<vec2>&)>& fn) const {
    for (const wall& w : geo_->walls)
      fn(w.polygon);
  }

  /// @brief False iff a wall lies between the orthogonally adjacent cells
  ///        @p a and @p b of one level.
  bool step_open(nav_cell_coord a, nav_cell_coord b) const {
    if (a.cy == b.cy)
      return geo_->blocked_x.count({std::min(a.cx, b.cx), a.cy, a.level}) == 0;
    return geo_->blocked_y.count({a.cx, std::min(a.cy, b.cy), a.level}) == 0;
  }

  /// @brief Recomputes every walkable cell's `standable` flag (Sideview
  ///        mode only -- see `nav_cell::standable`). Call once after every
  ///        `mark_open()`/`mark_blocked()` bake pass, before pathing.
  void recompute_standable() {
    version_ = next_version();
    cells_.for_each([this](nav_cell_coord coord, nav_cell& cell) {
      if (cell.walkable)
        cell.standable = !is_walkable({coord.cx, coord.cy + 1});
    });
  }

  // ── Queries ───────────────────────────────────────────────────────

  /// @brief Calls @p fn once per baked cell, in unspecified order --
  ///        for editor visualization (e.g. an overlay drawing walkable/
  ///        blocked/cost-tinted cells) or other whole-grid introspection.
  ///        Never called by pathfinding itself.
  void for_each_cell(const std::function<void(nav_cell_coord, const nav_cell&)>& fn) const {
    cells_.for_each([&fn](nav_cell_coord coord, const nav_cell& cell) { fn(coord, cell); });
  }

  const nav_cell* find_cell(nav_cell_coord c) const {
    return cells_.find(c);
  }

  bool is_walkable(nav_cell_coord c) const {
    const nav_cell* cell = cells_.find(c);
    return cell && cell->walkable;
  }

  /// @brief Directly overwrites @p c's full state (including `standable`),
  ///        bypassing the `mark_open()`/`mark_blocked()`/
  ///        `apply_terrain_cost()` bake-time API and without a full
  ///        `recompute_standable()` pass. Used by `nav_manager`'s dynamic-
  ///        obstacle overlay to restore a cell to exactly what `find_cell()`
  ///        previously returned, once every obstacle covering it clears.
  void set_cell_state(nav_cell_coord c, const nav_cell& state) {
    version_ = next_version();
    // Restoring a cell labelled by label_regions() keeps the labels sound;
    // opening any other cell may join regions.
    if (state.walkable && regions_valid_ && !region_of(c))
      invalidate_regions();
    cells_[c] = state;
  }

  // ── Regions (spec/59_main_loop_performance DESIGN 5.3) ──────────────

  /// @brief Labels the connected regions of a top-down grid: two walkable
  ///        cells share a label iff `topdown_neighbors()` (with drops) links
  ///        them, in either direction. Call after baking. Afterwards,
  ///        blocking cells (`mark_blocked()`, a dynamic obstacle) and
  ///        restoring labelled ones (`set_cell_state()`) keep the labels
  ///        sound -- they only remove connectivity -- so a walking query
  ///        between different labels has no path and returns at once.
  ///        Opening a new cell, a wall, a ramp or a volume change discards
  ///        the labels until the next call. No-op on a Sideview grid, whose
  ///        jump edges the labels do not model.
  void label_regions() {
    regions_.reset();
    regions_valid_ = false;
    if (mode_ == nav_mode::sideview)
      return;
    // Union-find over walkable cells, edges taken as undirected. Each chunk
    // owns a block of `kChunkCells` slots of one flat array (no allocation
    // per cell: freeing millions of map nodes stalls the next allocation).
    constexpr std::size_t block = nav_cell_store::kChunkCells;
    auto labels = std::make_shared<region_map>();
    labels->base.reserve(cells_.chunk_count());
    cells_.for_each_by_chunk([&](nav_cell_coord key, std::size_t, const nav_cell&) {
      labels->base.try_emplace(key, static_cast<std::uint32_t>(labels->base.size() * block));
    });
    std::vector<std::uint32_t>& parent = labels->labels;
    parent.assign(labels->base.size() * block, region_map::kNone);
    cells_.for_each_by_chunk([&](nav_cell_coord key, std::size_t slot, const nav_cell& cell) {
      if (cell.walkable) {
        const std::uint32_t i = labels->base.at(key) + static_cast<std::uint32_t>(slot);
        parent[i] = i;
      }
    });
    const auto find = [&parent](std::uint32_t i) {
      while (parent[i] != i) {
        parent[i] = parent[parent[i]];
        i = parent[i];
      }
      return i;
    };
    std::vector<nav_edge> edges;
    for (const auto& [key, base] : labels->base)
      for (std::uint32_t slot = 0; slot < block; ++slot) {
        const std::uint32_t i = base + slot;
        if (parent[i] == region_map::kNone)
          continue;
        topdown_neighbors(nav_cell_store::cell_at(key, slot), edges, /*allow_drops=*/true);
        for (const nav_edge& e : edges) {
          const std::uint32_t j = labels->index_of(e.to);
          if (j == region_map::kNone || parent[j] == region_map::kNone)
            continue;
          const std::uint32_t a = find(i), b = find(j);
          if (a != b)
            parent[std::max(a, b)] = std::min(a, b);
        }
      }
    for (std::uint32_t i = 0; i < parent.size(); ++i)
      if (parent[i] != region_map::kNone)
        parent[i] = find(i);
    regions_ = std::move(labels);
    regions_valid_ = true;
  }

  /// @brief The region label of @p c (`label_regions()`), or nullopt when
  ///        the labels are not valid or @p c was not walkable then.
  std::optional<std::uint32_t> region_of(nav_cell_coord c) const {
    if (!regions_valid_)
      return std::nullopt;
    const std::uint32_t i = regions_->index_of(c);
    if (i == region_map::kNone || regions_->labels[i] == region_map::kNone)
      return std::nullopt;
    return regions_->labels[i];
  }

  /// @brief Cells the last search expanded (test introspection: 0 when a
  ///        query was answered without searching).
  std::size_t last_search_expansions() const { return last_search_expansions_ref(); }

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
  ///
  ///        With @p allow_drops, in a volume (`set_volume()`), an orthogonal
  ///        step from a floor into the air beside it falls to the first
  ///        floor below (`drop_from()`); the fall costs one per level.
  void topdown_neighbors(nav_cell_coord from, std::vector<nav_edge>& out, bool allow_drops = false) const {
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
        else if (allow_drops && plain(here))
          if (const auto landing = drop_from(from, dx, dy))
            out.push_back({*landing,
                find_cell(*landing)->terrain_cost + static_cast<float>(from.level - landing->level)});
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

  /// @brief Where an orthogonal step @p dx / @p dy off the floor at @p from
  ///        into the air lands: the first floor below the cell stepped into,
  ///        if it is walkable and not a ramp. Nullopt outside a volume, on
  ///        the ground, when a wall or an obstacle in the air is in the way,
  ///        or when the cell stepped into has a floor.
  std::optional<nav_cell_coord> drop_from(nav_cell_coord from, int dx, int dy) const {
    if (!volume_ || from.level <= 0)
      return std::nullopt;
    const nav_cell_coord edge{from.cx + dx, from.cy + dy, from.level};
    if (has_floor(edge) || geo_->air_blocked.count(edge) || !step_open(from, edge))
      return std::nullopt;
    for (std::int32_t level = from.level - 1; level >= 0; --level) {
      const nav_cell_coord c{edge.cx, edge.cy, level};
      if (has_floor(c))
        return plain(find_cell(c)) ? std::optional{c} : std::nullopt;
      if (geo_->air_blocked.count(c))
        return std::nullopt;
    }
    return std::nullopt;
  }

  /// @brief Neighbor expansion of a flying query in a volume
  ///        (`set_volume()`): 8-way on its level through flyable cells
  ///        (`is_flyable()`, walls and corners respected as on foot), and up
  ///        or down one level where no floor is in the way: up into a cell
  ///        with no floor, down out of one. A level step costs the level's
  ///        height in cells.
  void flight_neighbors(nav_cell_coord from, std::vector<nav_edge>& out) const {
    out.clear();
    static constexpr int kOffsets[8][2] = {
        {1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}};
    constexpr float kSqrt2 = 1.41421356f;
    const auto cost_of = [&](nav_cell_coord c) {
      const nav_cell* cell = find_cell(c);
      return cell ? cell->terrain_cost : 1.0f;
    };
    for (const auto& off : kOffsets) {
      const int dx = off[0], dy = off[1];
      const nav_cell_coord to{from.cx + dx, from.cy + dy, from.level};
      if (!is_flyable(to))
        continue;
      if (dx == 0 || dy == 0) {
        if (step_open(from, to))
          out.push_back({to, cost_of(to)});
        continue;
      }
      const nav_cell_coord side_x{from.cx + dx, from.cy, from.level}, side_y{from.cx, from.cy + dy, from.level};
      if (!is_flyable(side_x) || !is_flyable(side_y))
        continue;
      if (!step_open(from, side_x) || !step_open(side_x, to) || !step_open(from, side_y) || !step_open(side_y, to))
        continue;
      out.push_back({to, kSqrt2 * cost_of(to)});
    }
    if (!volume_)
      return;
    const nav_cell_coord up{from.cx, from.cy, from.level + 1};
    if (up.level <= top_level_ && !has_floor(up) && is_flyable(up))
      out.push_back({up, level_cells_});
    const nav_cell_coord down{from.cx, from.cy, from.level - 1};
    if (from.level > 0 && !has_floor(from) && is_flyable(down))
      out.push_back({down, level_cells_});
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
  ///        wall (`add_wall()`) and no blocked cell, checked via
  ///        `rect::intersect_ray()` against every blocked cell along the
  ///        segment (the cells it passes through and their neighbours,
  ///        O(length), see `for_each_cell_near_segment()`). Used for Sideview jump-edge
  ///        feasibility and world-space path string-pulling alike.
  ///        A ramp cell obstructs like a blocked one: it is entered only
  ///        along its rise. Only @p level's walls and cells are checked.
  ///        A @p flying segment is blocked only by walls and by cells that
  ///        are not `is_flyable()`.
  bool segment_clear(vec2 a, vec2 b, std::int32_t level = 0, bool flying = false) const {
    // Walls of the buckets along the segment (spec/59_main_loop_performance
    // DESIGN 5.2). A wall may be tested more than once; crosses() is exact.
    if (!geo_->walls.empty()) {
      const float bucket = cell_size_ * static_cast<float>(kWallBucketCells);
      bool crossed = false;
      for_each_cell_near_segment(a / bucket, b / bucket, [&](std::int32_t bx, std::int32_t by) {
        auto it = geo_->wall_buckets.find({bx, by, level});
        if (it == geo_->wall_buckets.end())
          return true;
        for (std::uint32_t index : it->second)
          if (crosses(geo_->walls[index], a, b)) {
            crossed = true;
            return false;
          }
        return true;
      });
      if (crossed)
        return false;
    }
    // Only blocked (or ramp) cells can obstruct. The cells tested are those
    // the segment passes through plus their neighbours -- every cell the
    // segment touches, and only cells inside the segment's bounding box
    // grown by one -- with the same exact ray test as ever.
    const vec2 dir = b - a;
    bool clear = true;
    for_each_cell_near_segment(a / cell_size_, b / cell_size_, [&](std::int32_t cx, std::int32_t cy) {
      const nav_cell_coord c{cx, cy, level};
      if (flying ? is_flyable(c) : plain(find_cell(c)))
        return true;
      if (cell_rect(c).intersect_ray(a, dir).hit) {
        clear = false;
        return false;
      }
      return true;
    });
    return clear;
  }

  /// @brief Nearest walkable cell to @p world, searching outward in
  ///        expanding square rings (Chebyshev distance) up to
  ///        @p max_search_cells. Needed since an arbitrary world point
  ///        (e.g. flush against a wall) may itself land in a blocked cell.
  ///        A @p flying query takes `is_flyable()` cells.
  std::optional<nav_cell_coord> nearest_walkable(
      vec2 world, int max_search_cells = 32, std::int32_t level = 0, bool flying = false) const {
    const auto open = [&](nav_cell_coord c) { return flying ? is_flyable(c) : is_walkable(c); };
    nav_cell_coord center = world_to_cell(world, level);
    if (open(center))
      return center;
    for (int r = 1; r <= max_search_cells; ++r) {
      for (int dx = -r; dx <= r; ++dx) {
        for (int dy = -r; dy <= r; ++dy) {
          if (std::max(std::abs(dx), std::abs(dy)) != r)
            continue; // only this ring's boundary, interior already checked at a smaller r.
          nav_cell_coord c{center.cx + dx, center.cy + dy, level};
          if (open(c))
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
   *
   *        In a volume (`set_volume()`), @p allow_flight flies through the
   *        air between levels (`flight_neighbors()`), and @p allow_drops lets
   *        a walker step off a floor's edge and fall to the floor below
   *        (`drop_from()`).
   */
  std::optional<std::vector<nav_point>> find_path_3d(nav_point start, nav_point end, float jump_height = 0.0f,
      float jump_distance = 0.0f, bool allow_flight = false, int max_search_cells_for_snap = 32,
      bool allow_drops = false) const {
    return find_path_3d(start, end, jump_height, jump_distance, allow_flight, max_search_cells_for_snap, allow_drops,
        cell_search{});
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

  /// @brief A replacement for `search_cells()` between two walkable cells
  ///        (`nav_hierarchy::search()`): same contract, nullopt when
  ///        unreachable.
  using cell_search = std::function<std::optional<cell_path_result>(nav_cell_coord start, nav_cell_coord goal)>;

  /// @brief As above, with @p search (when set) finding the cell path in
  ///        place of the plain A*; snapping, region rejection and string
  ///        pulling are unchanged.
  std::optional<std::vector<nav_point>> find_path_3d(nav_point start, nav_point end, float jump_height,
      float jump_distance, bool allow_flight, int max_search_cells_for_snap, bool allow_drops,
      const cell_search& search) const {
    const bool flying = allow_flight && volume_;
    auto start_cell = nearest_walkable(start.point, max_search_cells_for_snap, start.level, flying);
    auto end_cell = nearest_walkable(end.point, max_search_cells_for_snap, end.level, flying);
    if (!start_cell || !end_cell)
      return std::nullopt;
    last_search_expansions_ref() = 0;
    // Different regions: no path for certain (label_regions()). Not for
    // flight in a volume or Sideview jumps, which the labels do not model.
    if (!flying && !(mode_ == nav_mode::sideview && !allow_flight)) {
      const auto from = region_of(*start_cell), to = region_of(*end_cell);
      if (from && to && *from != *to)
        return std::nullopt;
    }

    auto cell_path = search ? search(*start_cell, *end_cell)
                            : search_cells(*start_cell, *end_cell, allow_flight, jump_height, jump_distance, allow_drops);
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

    return string_pull(waypoints, cumulative_cost, on_ramp, flying);
  }

 private:
  struct wall {
    std::vector<vec2> polygon;
    rect bounds;
    std::int32_t level = 0;
  };

  /// @brief Wall bucket edge, in cells (`wall_geometry::wall_buckets`).
  static constexpr std::int32_t kWallBucketCells = 8;

  static std::int32_t bucket_index(float coord, float bucket) {
    return static_cast<std::int32_t>(std::floor(coord / bucket));
  }

  /**
   * @brief Calls @p fn(cx, cy) once for each unit cell that the segment
   *        @p a - @p b (in cell units) passes through or that neighbours one
   *        it passes through (8-neighbourhood), stopping when @p fn returns
   *        false. O(segment length): walks the segment's major axis one
   *        line of cells at a time, each line covering the minor-axis span
   *        of the segment over that line and its two neighbours, plus one.
   *        Every cell the closed segment touches is visited, so callers can
   *        apply an exact test to exactly the cells that may matter.
   */
  template <typename Fn>
  static void for_each_cell_near_segment(vec2 a, vec2 b, Fn&& fn) {
    const bool x_major = std::abs(b.x - a.x) >= std::abs(b.y - a.y);
    // Work in (major, minor) coordinates.
    const float a0 = x_major ? a.x : a.y, a1 = x_major ? a.y : a.x;
    const float b0 = x_major ? b.x : b.y, b1 = x_major ? b.y : b.x;
    const float lo0 = std::min(a0, b0), hi0 = std::max(a0, b0);
    const float span = b0 - a0;
    const auto minor_at = [&](float major) {
      if (span == 0.0f)
        return a1;
      return a1 + (b1 - a1) * ((major - a0) / span);
    };
    const auto first = static_cast<std::int32_t>(std::floor(lo0)) - 1;
    const auto last = static_cast<std::int32_t>(std::floor(hi0)) + 1;
    for (std::int32_t line = first; line <= last; ++line) {
      // The segment over lines [line - 1, line + 2), clipped to its extent.
      const float from = std::max(lo0, static_cast<float>(line - 1));
      const float to = std::min(hi0, static_cast<float>(line + 2));
      if (from > to)
        continue;
      float m0 = span == 0.0f ? std::min(a1, b1) : minor_at(from);
      float m1 = span == 0.0f ? std::max(a1, b1) : minor_at(to);
      if (m0 > m1)
        std::swap(m0, m1);
      const auto row_first = static_cast<std::int32_t>(std::floor(m0)) - 1;
      const auto row_last = static_cast<std::int32_t>(std::floor(m1)) + 1;
      for (std::int32_t row = row_first; row <= row_last; ++row)
        if (!(x_major ? fn(line, row) : fn(row, line)))
          return;
    }
  }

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

  /// @brief A* bookkeeping reused across searches
  ///        (spec/59_main_loop_performance/DESIGN.md section 5.1): nodes in
  ///        32x32-cell chunks per level, each carrying the stamp of the
  ///        search that last wrote it, so starting a search clears nothing
  ///        and a node lookup is an array index once its chunk is found
  ///        (the last chunk is remembered: neighbours share it).
  class search_state {
   public:
    struct node {
      float g = 0.0f;
      nav_cell_coord parent{};
      std::uint32_t stamp = 0;
      bool has_g = false;
      bool has_parent = false;
      bool closed = false;
    };

    /// Starts a search: every node reads as untouched afterwards.
    void begin() {
      // Bound the memory a thread keeps after a search over a huge area.
      if (chunks_.size() > kMaxKeptChunks || ++stamp_ == 0) {
        chunks_.clear();
        index_.clear();
        stamp_ = 1;
      }
      last_ = nullptr;
    }

    /// The node of @p c, fresh if this search has not touched it.
    node& at(nav_cell_coord c) {
      const nav_cell_coord key{c.cx >> kShift, c.cy >> kShift, c.level};
      if (!last_ || !(last_key_ == key)) {
        auto [it, inserted] = index_.try_emplace(key, static_cast<std::uint32_t>(chunks_.size()));
        if (inserted)
          chunks_.push_back(std::make_unique<chunk>());
        last_ = chunks_[it->second].get();
        last_key_ = key;
      }
      node& n = last_->nodes[static_cast<std::size_t>(((c.cy & kMask) << kShift) | (c.cx & kMask))];
      if (n.stamp != stamp_)
        n = node{0.0f, {}, stamp_, false, false, false};
      return n;
    }

   private:
    static constexpr int kShift = 5;
    static constexpr std::int32_t kMask = (1 << kShift) - 1;
    static constexpr std::size_t kMaxKeptChunks = 4096; // 4096 * 1024 nodes
    struct chunk {
      std::array<node, (1u << kShift) * (1u << kShift)> nodes{};
    };
    std::unordered_map<nav_cell_coord, std::uint32_t, nav_cell_coord_hash> index_;
    std::vector<std::unique_ptr<chunk>> chunks_;
    std::uint32_t stamp_ = 0;
    chunk* last_ = nullptr;
    nav_cell_coord last_key_{};
  };

 public:
  /// @brief Weighted A* over cell coordinates. Returns the raw cell path
  ///        (inclusive of @p start/@p goal) or `std::nullopt` if
  ///        unreachable.
  std::optional<cell_path_result> search_cells(nav_cell_coord start, nav_cell_coord goal, bool allow_flight,
      float jump_height, float jump_distance, bool allow_drops = false) const {
    const bool flying = allow_flight && volume_;
    if (flying ? !is_flyable(start) || !is_flyable(goal) : !is_walkable(start) || !is_walkable(goal))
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

    // One per thread, so concurrent searches (on any grids) never share it.
    thread_local search_state state;
    thread_local std::vector<open_entry> open; // a binary heap, as std::priority_queue keeps it
    state.begin();
    open.clear();
    auto push = [](open_entry e) {
      open.push_back(e);
      std::push_heap(open.begin(), open.end(), open_cmp{});
    };

    {
      search_state::node& s = state.at(start);
      s.g = 0.0f;
      s.has_g = true;
    }
    push({heuristic(start), start});

    std::vector<nav_edge> neighbors;
    while (!open.empty()) {
      std::pop_heap(open.begin(), open.end(), open_cmp{});
      nav_cell_coord current = open.back().coord;
      open.pop_back();
      search_state::node& here = state.at(current);
      if (here.closed)
        continue; // stale entry (a cheaper path to `current` was already found).
      here.closed = true;
      ++last_search_expansions_ref();

      if (current == goal) {
        std::vector<nav_cell_coord> path{goal};
        std::vector<float> cost{here.g};
        for (const search_state::node* n = &here; n->has_parent;) {
          const nav_cell_coord c = n->parent;
          n = &state.at(c);
          path.push_back(c);
          cost.push_back(n->g);
        }
        std::reverse(path.begin(), path.end());
        std::reverse(cost.begin(), cost.end());
        return cell_path_result{std::move(path), std::move(cost)};
      }

      if (use_platformer)
        platformer_neighbors(current, jump_height, jump_distance, neighbors);
      else if (flying)
        flight_neighbors(current, neighbors);
      else
        topdown_neighbors(current, neighbors, allow_drops);

      const float current_g = here.g;
      for (const nav_edge& edge : neighbors) {
        search_state::node& next = state.at(edge.to); // nodes never move
        if (next.closed)
          continue;
        float tentative_g = current_g + edge.cost;
        if (!next.has_g || tentative_g < next.g) {
          next.g = tentative_g;
          next.has_g = true;
          next.parent = current;
          next.has_parent = true;
          push({tentative_g + heuristic(edge.to), edge.to});
        }
      }
    }
    return std::nullopt;
  }


 private:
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
  float estimate_segment_cost(vec2 a, vec2 b, std::int32_t level = 0, bool flying = false) const {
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
      const nav_cell_coord c = world_to_cell(sample_point, level);
      const nav_cell* cell = find_cell(c);
      constexpr float kUnknownCellCostSentinel = 1000.0f;
      const float cost = cell && cell->walkable ? cell->terrain_cost
          : flying && is_flyable(c)            ? 1.0f // open air
                                               : kUnknownCellCostSentinel;
      total += cost * step_length;
    }
    return total;
  }

  /// @brief `string_pull()` stops looking ahead from a point after this
  ///        many consecutive candidates fail (not in sight, or costlier).
  static constexpr std::size_t kMaxLookaheadMisses = 16;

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
  ///        Lookahead from a point stops after `kMaxLookaheadMisses`
  ///        consecutive failed candidates (spec/59_main_loop_performance D2).
  std::vector<nav_point> string_pull(const std::vector<nav_point>& points, const std::vector<float>& cumulative_cost,
      const std::vector<bool>& on_ramp, bool flying = false) const {
    if (points.size() <= 2)
      return points;
    constexpr float kCostTolerance = 1.01f; // 1% slack for sampling/rounding noise.
    std::vector<nav_point> result;
    result.push_back(points.front());
    std::size_t i = 0;
    while (i < points.size() - 1) {
      std::size_t farthest = i + 1;
      std::size_t misses = 0;
      for (std::size_t j = i + 2; j < points.size() && (flying || !on_ramp[i]); ++j) {
        // Point j - 1 is skipped over: it must be a plain point of i's level.
        if ((!flying && on_ramp[j - 1]) || points[j - 1].level != points[i].level ||
            points[j].level != points[i].level)
          break;
        // Bounded lookahead (spec/59_main_loop_performance D2): a long run
        // of failed candidates means the path has turned away for good.
        if (misses >= kMaxLookaheadMisses)
          break;
        if (!segment_clear(points[i].point, points[j].point, points[i].level, flying)) {
          ++misses;
          continue;
        }
        float path_cost = cumulative_cost[j] - cumulative_cost[i];
        float direct_cost = estimate_segment_cost(points[i].point, points[j].point, points[i].level, flying);
        if (direct_cost <= path_cost * kCostTolerance + 1e-4f) {
          farthest = j;
          misses = 0;
        } else {
          ++misses;
        }
      }
      result.push_back(points[farthest]);
      i = farthest;
    }
    return result;
  }

  float cell_size_;
  nav_mode mode_;
  static std::uint64_t next_version() {
    static std::atomic<std::uint64_t> counter{0};
    return counter.fetch_add(1, std::memory_order_relaxed) + 1;
  }
  nav_cell_store cells_;
  std::uint64_t version_ = next_version();
  std::uint64_t layout_ = next_version(); ///< `layout_revision()`
  /// Walls and the volume's floor sets: written only while baking, so grid
  /// copies (a worker's snapshot) share them and a write clones them once
  /// (`geometry()`).
  struct wall_geometry {
    std::vector<wall> walls;
    /// `walls` indices by bucket of `kWallBucketCells` cells (`cx`, `cy`
    /// hold the bucket, `level` the wall's level).
    std::unordered_map<nav_cell_coord, std::vector<std::uint32_t>, nav_cell_coord_hash> wall_buckets;
    /// Cells whose step to +x / +y crosses a wall.
    std::unordered_set<nav_cell_coord, nav_cell_coord_hash> blocked_x, blocked_y;
    /// Cells above the ground with a floor or ramp, blocked or not.
    std::unordered_set<nav_cell_coord, nav_cell_coord_hash> floors;
    /// Air cells above the ground an obstacle covers.
    std::unordered_set<nav_cell_coord, nav_cell_coord_hash> air_blocked;
  };
  std::shared_ptr<const wall_geometry> geo_ = std::make_shared<const wall_geometry>();
  /// `geo_` for writing: cloned first while a copy of this grid shares it.
  wall_geometry& geometry() {
    if (geo_.use_count() > 1)
      geo_ = std::make_shared<const wall_geometry>(*geo_);
    layout_ = next_version();
    return const_cast<wall_geometry&>(*geo_);
  }
  /// Region labels: a block of `nav_cell_store::kChunkCells` slots per
  /// chunk; `kNone` marks a cell that was not walkable.
  struct region_map {
    static constexpr std::uint32_t kNone = 0xffffffffu;
    std::unordered_map<nav_cell_coord, std::uint32_t, nav_cell_coord_hash> base;
    std::vector<std::uint32_t> labels;

    /// @p c's slot in `labels`, or `kNone` outside every labelled chunk.
    std::uint32_t index_of(nav_cell_coord c) const {
      auto it = base.find(nav_cell_store::chunk_key(c));
      return it == base.end() ? kNone : it->second + static_cast<std::uint32_t>(nav_cell_store::chunk_slot(c));
    }
  };
  /// Region labels (`label_regions()`), valid while `regions_valid_`;
  /// shared by copies, replaced whole.
  std::shared_ptr<const region_map> regions_;
  bool regions_valid_ = false;
  void invalidate_regions() {
    if (regions_valid_) {
      regions_valid_ = false;
      regions_.reset();
    }
  }
  /// Cells the last search on the calling thread expanded (test
  /// introspection; per thread so concurrent searches never race on it).
  static std::size_t& last_search_expansions_ref() {
    thread_local std::size_t count = 0;
    return count;
  }
  // ── Volume (`set_volume()`) ──
  bool volume_ = false;
  nav_cell_coord volume_lo_{}, volume_hi_{};
  std::int32_t top_level_ = 0;
  float level_cells_ = 1.0f; ///< A level's height in cells (a level step's cost).

  bool in_volume(nav_cell_coord c) const {
    return c.cx >= volume_lo_.cx && c.cx <= volume_hi_.cx && c.cy >= volume_lo_.cy && c.cy <= volume_hi_.cy &&
        c.level >= 0 && c.level <= top_level_;
  }
};

} // namespace bdg::genie
