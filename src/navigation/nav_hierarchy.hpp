// MIT License © 2026 Binary Dice Games
/**
 * @file nav_hierarchy.hpp
 * @brief genie::nav_hierarchy -- hierarchical path search (HPA*) over a
 *        top-down `nav_grid` (spec/59_main_loop_performance/DESIGN.md
 *        section 5.6).
 */
#pragma once

#include "src/navigation/nav_grid.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <unordered_map>
#include <utility>
#include <vector>

namespace bdg::genie {

/**
 * @brief A cache of the abstract graph HPA* searches, for one grid and the
 * copies of it (snapshots share chunks, so they share most of the cache).
 *
 * **Clusters** are the grid's storage chunks: 32x32 cells of one level.
 * **Nodes** are cells on cluster borders: between two clusters, crossing
 * steps (orthogonal, or a ramp/drop changing level) form runs of adjacent
 * steps connected on both sides; a run gets one node pair at its middle, or
 * two at its ends when longer than 6. **Edges** are those crossing steps,
 * plus, inside a cluster, the cheapest cost between two of its nodes
 * (computed when a search first leaves the node).
 *
 * `search()` links the start and goal to the nodes of their clusters,
 * searches the abstract graph, then refines each abstract edge with a
 * search restricted to its cluster. The result is near-optimal (the path
 * passes through node cells); it exists exactly when the plain search
 * finds one, since a failed abstract search falls back to it. Queries whose
 * clusters are closer than `kMinClusterDistance` run the plain search.
 *
 * **Validity.** A cluster is reused while the revisions of its chunk and
 * of its 26 neighbouring chunks are unchanged (`nav_grid::
 * chunk_revision_at()`), so a dynamic obstacle rebuilds only the clusters
 * around the cells it changed; a change of walls, floors or volume
 * (`nav_grid::layout_revision()`) drops the whole cache.
 *
 * Top-down walking only: flight and Sideview grids use the plain search.
 * Not thread-safe: keep one instance per thread (they may search copies of
 * one grid concurrently, as the grids are never written by a search).
 */
class nav_hierarchy {
 public:
  using cell_path = nav_grid::cell_path_result;

  /// @brief Chunk distance (the larger of the x and y distance between the
  ///        start's and the goal's clusters) from which `search()` goes
  ///        hierarchical.
  static constexpr std::int32_t kMinClusterDistance = 2;

  /// @brief True iff `search()` is valid for a query on @p grid: top-down,
  ///        walking (no flight).
  static bool applies(const nav_grid& grid, bool allow_flight) {
    return grid.mode() == nav_mode::topdown && !allow_flight;
  }

  /**
   * @brief The cell path from @p start to @p goal (walkable cells of
   * @p grid), as `nav_grid::search_cells()` returns it, or nullopt if
   * unreachable.
   */
  std::optional<cell_path> search(const nav_grid& grid, nav_cell_coord start, nav_cell_coord goal, bool allow_drops) {
    graph& gr = graphs_[allow_drops ? 1 : 0];
    if (gr.layout != grid.layout_revision()) {
      gr.clusters.clear();
      gr.chunks.clear();
      gr.layout = grid.layout_revision();
    }
    const nav_cell_coord start_key = nav_cell_store::chunk_key(start);
    const nav_cell_coord goal_key = nav_cell_store::chunk_key(goal);
    if (std::max(std::abs(start_key.cx - goal_key.cx), std::abs(start_key.cy - goal_key.cy)) < kMinClusterDistance)
      return grid.search_cells(start, goal, false, 0.0f, 0.0f, allow_drops);
    ++hierarchical_searches_;
    if (auto path = abstract_search(grid, gr, start, goal, allow_drops))
      return path;
    ++fallbacks_;
    return grid.search_cells(start, goal, false, 0.0f, 0.0f, allow_drops);
  }

  /// @brief Drops every cached cluster.
  void clear() {
    for (graph& gr : graphs_)
      gr = graph{};
  }

  // ── Introspection (tests, profiling) ──

  /// @brief Clusters whose nodes were (re)built.
  std::size_t cluster_builds() const { return cluster_builds_; }
  /// @brief Of those, cached clusters built again after a change near them.
  std::size_t cluster_rebuilds() const { return cluster_rebuilds_; }
  /// @brief Nodes whose intra-cluster edges were computed.
  std::size_t intra_builds() const { return intra_builds_; }
  /// @brief `search()` calls that went hierarchical.
  std::size_t hierarchical_searches() const { return hierarchical_searches_; }
  /// @brief Hierarchical searches that found no abstract path and ran the
  ///        plain search instead.
  std::size_t fallbacks() const { return fallbacks_; }
  /// @brief Clusters cached (both `allow_drops` graphs).
  std::size_t cluster_count() const { return graphs_[0].clusters.size() + graphs_[1].clusters.size(); }

 private:
  static constexpr std::size_t kCells = nav_cell_store::kChunkCells;
  static constexpr std::int32_t kChunk = 32;

  struct edge {
    nav_cell_coord to;
    float cost;
  };
  struct node {
    nav_cell_coord cell;
    std::vector<edge> inter;                ///< crossing steps out of the cluster
    std::optional<std::vector<edge>> intra; ///< to the cluster's other nodes
  };
  struct cluster {
    std::uint64_t signature = 0;
    std::vector<node> nodes;
    node* find(nav_cell_coord c) {
      for (node& n : nodes)
        if (n.cell == c)
          return &n;
      return nullptr;
    }
  };
  /// One chunk's steps that stay inside it, by slot: bit d of `steps` set
  /// when the step `kSteps[d]` is open (its cost: the step's length times
  /// `enter` of the cell reached, as `nav_grid::topdown_neighbors()` has
  /// it), and the connected parts those steps form (either direction;
  /// kNoPart where not walkable). 6 KiB a chunk.
  struct chunk_info {
    std::uint64_t revision = 0;
    std::vector<std::uint8_t> steps;
    std::vector<float> enter;
    std::vector<std::uint16_t> parts;
  };
  struct graph {
    std::uint64_t layout = 0;
    std::unordered_map<nav_cell_coord, cluster, nav_cell_coord_hash> clusters;
    std::unordered_map<nav_cell_coord, chunk_info, nav_cell_coord_hash> chunks;
  };
  struct crossing {
    nav_cell_coord from, to;
    float cost;
  };

  static std::uint64_t mix(std::uint64_t h, std::uint64_t v) {
    return (h ^ (v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2))) * 1099511628211ull;
  }

  static nav_cell_coord offset(nav_cell_coord key, std::int32_t dx, std::int32_t dy, std::int32_t dl) {
    return {key.cx + dx, key.cy + dy, key.level + dl};
  }

  static std::uint64_t chunk_rev(const nav_grid& grid, nav_cell_coord key) {
    return grid.chunk_revision_at(nav_cell_store::cell_at(key, 0));
  }

  /// What a cluster's nodes and edges depend on: its chunk and the 26 around.
  static std::uint64_t signature_of(const nav_grid& grid, nav_cell_coord key) {
    std::uint64_t h = 1469598103934665603ull;
    for (std::int32_t dl = -1; dl <= 1; ++dl)
      for (std::int32_t dy = -1; dy <= 1; ++dy)
        for (std::int32_t dx = -1; dx <= 1; ++dx)
          h = mix(h, chunk_rev(grid, offset(key, dx, dy, dl)));
    return h;
  }

  cluster& get(const nav_grid& grid, graph& gr, nav_cell_coord key, bool drops) {
    cluster& c = gr.clusters[key];
    const std::uint64_t sig = signature_of(grid, key);
    if (c.signature != sig) {
      if (c.signature != 0)
        ++cluster_rebuilds_;
      build(grid, gr, c, key, drops);
      c.signature = sig;
    }
    return c;
  }

  // ── Entrances ──

  static constexpr std::uint16_t kNoPart = 0xFFFF;
  static constexpr std::int32_t kSteps[8][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}, {1, 1}, {1, -1}, {-1, 1}, {-1, -1}};

  static std::uint16_t slot_after(std::uint16_t slot, int d) {
    const std::int32_t x = static_cast<std::int32_t>(slot & 31u) + kSteps[d][0];
    const std::int32_t y = static_cast<std::int32_t>(slot >> 5u) + kSteps[d][1];
    return static_cast<std::uint16_t>((y << 5) | x);
  }

  const chunk_info& info_of(const nav_grid& grid, graph& gr, nav_cell_coord key, bool drops) {
    chunk_info& info = gr.chunks[key];
    const std::uint64_t rev = chunk_rev(grid, key);
    if (info.revision == rev && !info.steps.empty())
      return info;
    info.revision = rev;
    info.steps.assign(kCells, 0);
    info.enter.assign(kCells, 0.0f);
    std::vector<std::uint16_t> root(kCells);
    for (std::size_t i = 0; i < kCells; ++i)
      root[i] = static_cast<std::uint16_t>(i);
    const auto find = [&](std::uint16_t i) {
      while (root[i] != i)
        i = root[i] = root[root[i]];
      return i;
    };
    std::vector<nav_grid::nav_edge> edges;
    std::vector<bool> walkable(kCells, false);
    for (std::size_t slot = 0; slot < kCells; ++slot) {
      const nav_cell_coord c = nav_cell_store::cell_at(key, slot);
      if (!grid.is_walkable(c))
        continue;
      walkable[slot] = true;
      info.enter[slot] = grid.find_cell(c)->terrain_cost;
      grid.topdown_neighbors(c, edges, drops);
      for (const auto& e : edges) {
        if (!(nav_cell_store::chunk_key(e.to) == key))
          continue;
        for (int d = 0; d < 8; ++d)
          if (e.to.cx - c.cx == kSteps[d][0] && e.to.cy - c.cy == kSteps[d][1])
            info.steps[slot] |= static_cast<std::uint8_t>(1u << d);
        const auto a = find(static_cast<std::uint16_t>(slot));
        const auto b = find(static_cast<std::uint16_t>(nav_cell_store::chunk_slot(e.to)));
        root[std::max(a, b)] = std::min(a, b);
      }
    }
    info.parts.assign(kCells, kNoPart);
    for (std::size_t slot = 0; slot < kCells; ++slot)
      if (walkable[slot])
        info.parts[slot] = find(static_cast<std::uint16_t>(slot));
    return info;
  }

  /// Crossing steps from @p src's cells into chunk @p dst that change one
  /// axis by one or the level (a diagonal crossing has an orthogonal
  /// detour). Only cells that can reach @p dst are scanned: a border line,
  /// or the whole chunk when @p dst is the same column of another level.
  static std::vector<crossing> crossings(const nav_grid& grid, nav_cell_coord src, nav_cell_coord dst, bool drops) {
    std::vector<crossing> out;
    const std::int32_t dx = dst.cx - src.cx, dy = dst.cy - src.cy;
    if ((dx != 0 && dy != 0) || chunk_rev(grid, src) == 0 || chunk_rev(grid, dst) == 0)
      return out;
    std::vector<nav_grid::nav_edge> edges;
    const auto scan = [&](nav_cell_coord c) {
      if (!grid.is_walkable(c))
        return;
      grid.topdown_neighbors(c, edges, drops);
      for (const auto& e : edges)
        if (nav_cell_store::chunk_key(e.to) == dst && std::abs(e.to.cx - c.cx) + std::abs(e.to.cy - c.cy) <= 1)
          out.push_back({c, e.to, e.cost});
    };
    const std::int32_t x0 = src.cx * kChunk, y0 = src.cy * kChunk;
    if (dx == 0 && dy == 0) {
      for (std::size_t slot = 0; slot < kCells; ++slot)
        scan(nav_cell_store::cell_at(src, slot));
    } else {
      for (std::int32_t i = 0; i < kChunk; ++i) {
        if (dx != 0)
          scan({dx > 0 ? x0 + kChunk - 1 : x0, y0 + i, src.level});
        else
          scan({x0 + i, dy > 0 ? y0 + kChunk - 1 : y0, src.level});
      }
    }
    return out;
  }

  /// The representatives of @p steps (one direction of one cluster pair):
  /// steps with the same offset joining the same two parts form a group;
  /// a group spanning up to 8 cells gets its middle step, a longer one its
  /// two ends, and its middle too past 16.
  static void choose(std::vector<crossing> steps, const std::vector<std::uint16_t>& from_parts,
      const std::vector<std::uint16_t>& to_parts, std::vector<crossing>& out) {
    const auto group_of = [&](const crossing& c) {
      return std::array<std::int32_t, 5>{c.to.cx - c.from.cx, c.to.cy - c.from.cy, c.to.level - c.from.level,
          from_parts[nav_cell_store::chunk_slot(c.from)], to_parts[nav_cell_store::chunk_slot(c.to)]};
    };
    const auto along = [](const crossing& c) { return std::array<std::int32_t, 2>{c.from.cy, c.from.cx}; };
    std::sort(steps.begin(), steps.end(), [&](const crossing& a, const crossing& b) {
      const auto ga = group_of(a), gb = group_of(b);
      return ga != gb ? ga < gb : along(a) < along(b);
    });
    for (std::size_t i = 0; i < steps.size();) {
      std::size_t j = i + 1;
      while (j < steps.size() && group_of(steps[j]) == group_of(steps[i]))
        ++j;
      const crossing& first = steps[i];
      const crossing& last = steps[j - 1];
      const std::int32_t span = std::abs(last.from.cx - first.from.cx) + std::abs(last.from.cy - first.from.cy);
      if (span <= 8) {
        out.push_back(steps[i + (j - i) / 2]);
      } else {
        out.push_back(first);
        out.push_back(last);
        if (span > 16)
          out.push_back(steps[i + (j - i) / 2]);
      }
      i = j;
    }
  }

  /// The chosen steps between chunks @p a and @p b, both ways; the same
  /// whichever of the two asks.
  std::vector<crossing> entrances(const nav_grid& grid, graph& gr, nav_cell_coord a, nav_cell_coord b, bool drops) {
    const auto less = [](nav_cell_coord x, nav_cell_coord y) {
      return std::array<std::int32_t, 3>{x.level, x.cy, x.cx} < std::array<std::int32_t, 3>{y.level, y.cy, y.cx};
    };
    if (less(b, a))
      std::swap(a, b);
    std::vector<crossing> out;
    auto ab = crossings(grid, a, b, drops);
    auto ba = crossings(grid, b, a, drops);
    if (ab.empty() && ba.empty())
      return out;
    const std::vector<std::uint16_t>& pa = info_of(grid, gr, a, drops).parts;
    const std::vector<std::uint16_t>& pb = info_of(grid, gr, b, drops).parts;
    choose(std::move(ab), pa, pb, out);
    choose(std::move(ba), pb, pa, out);
    return out;
  }

  void build(const nav_grid& grid, graph& gr, cluster& c, nav_cell_coord key, bool drops) {
    ++cluster_builds_;
    c.nodes.clear();
    const auto node_of = [&](nav_cell_coord cell) -> node& {
      if (node* n = c.find(cell))
        return *n;
      c.nodes.push_back(node{cell, {}, std::nullopt});
      return c.nodes.back();
    };
    for (std::int32_t dl = -1; dl <= 1; ++dl)
      for (std::int32_t dy = -1; dy <= 1; ++dy)
        for (std::int32_t dx = -1; dx <= 1; ++dx) {
          if ((dx == 0 && dy == 0 && dl == 0) || (dx != 0 && dy != 0))
            continue;
          for (const crossing& step : entrances(grid, gr, key, offset(key, dx, dy, dl), drops)) {
            if (nav_cell_store::chunk_key(step.from) == key)
              node_of(step.from).inter.push_back({step.to, step.cost});
            else
              node_of(step.to);
          }
        }
  }

  // ── Searches restricted to one cluster ──

  /// Dijkstra/A* scratch over one chunk's 1024 slots, reused per thread.
  struct local_search {
    struct slot_state {
      float g = 0.0f;
      std::uint32_t stamp = 0;
      std::uint16_t parent = 0;
      bool closed = false;
      bool has_parent = false;
    };
    std::array<slot_state, kCells> slots{};
    std::uint32_t stamp = 0;
    std::vector<std::pair<float, std::uint16_t>> open;

    slot_state& at(std::size_t i) {
      slot_state& s = slots[i];
      if (s.stamp != stamp)
        s = slot_state{0.0f, stamp, 0, false, false};
      return s;
    }
    bool reached(std::size_t i) const { return slots[i].stamp == stamp && slots[i].closed; }

    /// Searches @p key's cells from @p from; stops at @p target when set
    /// (with the octile heuristic), else settles the whole cluster.
    void run(const nav_grid& grid, nav_cell_coord key, nav_cell_coord from, std::optional<nav_cell_coord> target,
        bool drops) {
      std::vector<nav_grid::nav_edge> edges;
      run_with(key, from, target, [&](std::uint16_t i, auto&& relax) {
        grid.topdown_neighbors(nav_cell_store::cell_at(key, i), edges, drops);
        for (const auto& e : edges)
          if (nav_cell_store::chunk_key(e.to) == key)
            relax(static_cast<std::uint16_t>(nav_cell_store::chunk_slot(e.to)), e.cost);
      });
    }

    /// As `run()` without a target, over @p info's steps.
    void run(const chunk_info& info, nav_cell_coord key, nav_cell_coord from) {
      run_with(key, from, std::nullopt, [&](std::uint16_t i, auto&& relax) {
        for (int d = 0; d < 8; ++d)
          if (info.steps[i] & (1u << d)) {
            const std::uint16_t j = slot_after(i, d);
            relax(j, (d < 4 ? 1.0f : 1.41421356f) * info.enter[j]);
          }
      });
    }

    /// The search; @p expand(slot, relax) calls relax(next slot, step cost)
    /// for each step out of slot that stays in the cluster.
    template <typename Expand>
    void run_with(nav_cell_coord key, nav_cell_coord from, std::optional<nav_cell_coord> target, Expand&& expand) {
      if (++stamp == 0) {
        slots.fill(slot_state{});
        stamp = 1;
      }
      open.clear();
      const auto h = [&](std::uint16_t i) {
        if (!target)
          return 0.0f;
        const nav_cell_coord c = nav_cell_store::cell_at(key, i);
        const float dx = std::abs(static_cast<float>(c.cx - target->cx));
        const float dy = std::abs(static_cast<float>(c.cy - target->cy));
        return (dx + dy) + (1.41421356f - 2.0f) * std::min(dx, dy);
      };
      const auto cmp = [](const auto& a, const auto& b) { return a.first > b.first; };
      const auto s0 = static_cast<std::uint16_t>(nav_cell_store::chunk_slot(from));
      const std::optional<std::uint16_t> goal =
          target ? std::optional<std::uint16_t>(static_cast<std::uint16_t>(nav_cell_store::chunk_slot(*target)))
                 : std::nullopt;
      at(s0).g = 0.0f;
      open.push_back({h(s0), s0});
      while (!open.empty()) {
        std::pop_heap(open.begin(), open.end(), cmp);
        const std::uint16_t i = open.back().second;
        open.pop_back();
        slot_state& here = at(i);
        if (here.closed)
          continue;
        here.closed = true;
        if (goal && i == *goal)
          return;
        const float g = here.g;
        expand(i, [&](std::uint16_t j, float cost) {
          slot_state& next = at(j);
          if (next.closed)
            return;
          const float tentative = g + cost;
          if (!next.has_parent || tentative < next.g) {
            next.g = tentative;
            next.parent = i;
            next.has_parent = true;
            open.push_back({tentative + h(j), j});
            std::push_heap(open.begin(), open.end(), cmp);
          }
        });
      }
    }
  };

  static local_search& scratch() {
    thread_local local_search s;
    return s;
  }

  /// The intra-cluster edges of @p n; computed for all of @p c's nodes at
  /// once, over the chunk's step table.
  std::vector<edge>& intra_of(const nav_grid& grid, graph& gr, cluster& c, node& n, nav_cell_coord key, bool drops) {
    if (!n.intra) {
      const chunk_info& info = info_of(grid, gr, key, drops);
      local_search& ls = scratch();
      for (node& from : c.nodes) {
        if (from.intra)
          continue;
        ++intra_builds_;
        ls.run(info, key, from.cell);
        std::vector<edge> out;
        for (const node& other : c.nodes) {
          if (other.cell == from.cell)
            continue;
          const std::size_t slot = nav_cell_store::chunk_slot(other.cell);
          if (ls.reached(slot))
            out.push_back({other.cell, ls.slots[slot].g});
        }
        from.intra = std::move(out);
      }
    }
    return *n.intra;
  }

  /// Appends the cells after @p from up to @p to (one cluster) to @p path.
  static bool refine(const nav_grid& grid, nav_cell_coord from, nav_cell_coord to, bool drops, cell_path& path) {
    const nav_cell_coord key = nav_cell_store::chunk_key(from);
    local_search& ls = scratch();
    ls.run(grid, key, from, to, drops);
    const std::size_t goal_slot = nav_cell_store::chunk_slot(to);
    if (!ls.reached(goal_slot))
      return false;
    std::vector<std::size_t> slots;
    for (std::size_t i = goal_slot; ls.slots[i].has_parent; i = ls.slots[i].parent)
      slots.push_back(i);
    const float base = path.cost.back();
    for (auto it = slots.rbegin(); it != slots.rend(); ++it) {
      path.cells.push_back(nav_cell_store::cell_at(key, *it));
      path.cost.push_back(base + ls.slots[*it].g);
    }
    return true;
  }

  // ── The abstract search ──

  std::optional<cell_path> abstract_search(
      const nav_grid& grid, graph& gr, nav_cell_coord start, nav_cell_coord goal, bool drops) {
    const nav_cell_coord start_key = nav_cell_store::chunk_key(start);
    const nav_cell_coord goal_key = nav_cell_store::chunk_key(goal);
    cluster& start_cluster = get(grid, gr, start_key, drops);
    cluster& goal_cluster = get(grid, gr, goal_key, drops);

    // Start -> its cluster's nodes; its cluster's nodes -> goal.
    std::vector<edge> from_start;
    {
      local_search& ls = scratch();
      ls.run(grid, start_key, start, std::nullopt, drops);
      for (const node& n : start_cluster.nodes) {
        const std::size_t slot = nav_cell_store::chunk_slot(n.cell);
        if (ls.reached(slot))
          from_start.push_back({n.cell, ls.slots[slot].g});
      }
    }
    std::unordered_map<nav_cell_coord, float, nav_cell_coord_hash> to_goal;
    for (const node& n : goal_cluster.nodes) {
      local_search& ls = scratch();
      ls.run(grid, goal_key, n.cell, goal, drops);
      const std::size_t slot = nav_cell_store::chunk_slot(goal);
      if (ls.reached(slot))
        to_goal[n.cell] = ls.slots[slot].g;
    }
    if (from_start.empty() || to_goal.empty())
      return std::nullopt;

    struct record {
      float g = 0.0f;
      nav_cell_coord parent{};
      bool has_parent = false;
      bool closed = false;
    };
    std::unordered_map<nav_cell_coord, record, nav_cell_coord_hash> records;
    std::vector<std::pair<float, nav_cell_coord>> open;
    const auto cmp = [](const auto& a, const auto& b) { return a.first > b.first; };
    const auto h = [&](nav_cell_coord c) {
      const float dx = std::abs(static_cast<float>(c.cx - goal.cx));
      const float dy = std::abs(static_cast<float>(c.cy - goal.cy));
      return (dx + dy) + (1.41421356f - 2.0f) * std::min(dx, dy);
    };
    const auto relax = [&](nav_cell_coord from, nav_cell_coord to, float g) {
      auto [it, inserted] = records.try_emplace(to);
      record& r = it->second;
      if (r.closed || (!inserted && r.has_parent && g >= r.g))
        return;
      r.g = g;
      r.parent = from;
      r.has_parent = true;
      open.push_back({g + h(to), to});
      std::push_heap(open.begin(), open.end(), cmp);
    };
    records[start] = record{};
    open.push_back({h(start), start});
    bool found = false;
    while (!open.empty()) {
      std::pop_heap(open.begin(), open.end(), cmp);
      const nav_cell_coord u = open.back().second;
      open.pop_back();
      record& ru = records[u];
      if (ru.closed)
        continue;
      ru.closed = true;
      if (u == goal) {
        found = true;
        break;
      }
      const float g = ru.g;
      if (u == start)
        for (const edge& e : from_start)
          if (!(e.to == start))
            relax(u, e.to, g + e.cost);
      const nav_cell_coord key = nav_cell_store::chunk_key(u);
      cluster& c = get(grid, gr, key, drops);
      if (node* n = c.find(u)) {
        for (const edge& e : n->inter)
          relax(u, e.to, g + e.cost);
        for (const edge& e : intra_of(grid, gr, c, *n, key, drops))
          relax(u, e.to, g + e.cost);
      }
      if (auto it = to_goal.find(u); it != to_goal.end())
        relax(u, goal, g + it->second);
    }
    if (!found)
      return std::nullopt;

    // The abstract route, then each leg refined inside its cluster.
    std::vector<nav_cell_coord> route{goal};
    for (nav_cell_coord c = goal; records[c].has_parent;) {
      c = records[c].parent;
      route.push_back(c);
    }
    std::reverse(route.begin(), route.end());
    cell_path path{{route.front()}, {0.0f}};
    for (std::size_t i = 1; i < route.size(); ++i) {
      const nav_cell_coord a = route[i - 1], b = route[i];
      if (nav_cell_store::chunk_key(a) == nav_cell_store::chunk_key(b)) {
        if (!refine(grid, a, b, drops, path))
          return std::nullopt;
      } else {
        path.cells.push_back(b);
        path.cost.push_back(records[b].g - records[a].g + path.cost.back());
      }
    }
    return path;
  }

  graph graphs_[2]; ///< by `allow_drops`
  std::size_t cluster_builds_ = 0;
  std::size_t cluster_rebuilds_ = 0;
  std::size_t intra_builds_ = 0;
  std::size_t hierarchical_searches_ = 0;
  std::size_t fallbacks_ = 0;
};

} // namespace bdg::genie
