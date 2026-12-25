// MIT License © 2026 Binary Dice Games
/// @file tile_autotile.cpp
/// @brief Terrain painting, transition resolution, fill and stamps
///        (spec/30_tilemaps/DESIGN.md section 4.3).
#include "src/scene/tile_autotile.hpp"

#include "src/scene/tilemap_component.hpp"

#include <algorithm>
#include <deque>
#include <map>
#include <set>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace bdg::genie {

namespace {

using cell_key = std::pair<int32_t, int32_t>;

cell_key key_of(tile_coord c) {
  return {c.y, c.x};  // row-major order for deterministic iteration
}

tile_coord coord_of(cell_key k) {
  return {k.second, k.first};
}

uint64_t mix(uint64_t x) {
  // splitmix64 finalizer
  x += 0x9E3779B97F4A7C15ull;
  x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
  x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
  return x ^ (x >> 31);
}

/// @brief The corners of the tile at @p c, or empty for an empty cell, a
///        stamp piece or a loose tile.
const std::vector<int32_t>* tile_corners(const tilemap_component& map, const tileset_asset& ts, tile_coord c) {
  const tile_def* t = ts.tile(map.get_tile(c));
  return t && !t->corners.empty() ? &t->corners : nullptr;
}

/// @brief Weighted random tile with exactly @p corners, else the best match
///        (fewest mismatching corners, then highest weight, then lowest id).
/// @param exact  Set to whether the result matches every corner.
int32_t resolve_tile(const tileset_asset& ts, const std::vector<int32_t>& corners, tile_coord c, int32_t seed,
    bool& exact) {
  exact = true;
  if (int32_t id = pick_weighted(ts.candidates(corners), c, seed))
    return id;
  exact = false;
  int32_t best = 0;
  size_t best_mismatch = SIZE_MAX;
  float best_weight = 0.0f;
  for (int32_t id : ts.corner_tiles()) {
    const tile_def* t = ts.tile(id);
    if (!t || t->weight <= 0.0f || t->corners.size() != corners.size())
      continue;
    size_t mismatch = 0;
    for (size_t i = 0; i < corners.size(); ++i)
      mismatch += t->corners[i] != corners[i];
    if (mismatch < best_mismatch || (mismatch == best_mismatch && t->weight > best_weight)) {
      best = id;
      best_mismatch = mismatch;
      best_weight = t->weight;
    }
  }
  return best;
}

} // namespace

float tile_random(tile_coord c, int32_t seed, uint32_t salt) {
  uint64_t h = mix(static_cast<uint64_t>(static_cast<uint32_t>(c.x)) |
      (static_cast<uint64_t>(static_cast<uint32_t>(c.y)) << 32));
  h = mix(h ^ (static_cast<uint64_t>(static_cast<uint32_t>(seed)) << 16) ^ salt);
  return static_cast<float>(h >> 40) / static_cast<float>(1ull << 24);
}

int32_t pick_weighted(const std::vector<tile_candidate>& candidates, tile_coord c, int32_t seed) {
  float total = 0.0f;
  for (const auto& cand : candidates)
    if (cand.weight > 0.0f)
      total += cand.weight;
  if (total <= 0.0f)
    return 0;
  float r = tile_random(c, seed) * total;
  int32_t last = 0;
  for (const auto& cand : candidates) {
    if (cand.weight <= 0.0f)
      continue;
    last = cand.id;
    if (r < cand.weight)
      return cand.id;
    r -= cand.weight;
  }
  return last;
}

// ── Terrain painting ─────────────────────────────────────────────────────────

paint_result paint_terrain(const tilemap_component& map, const tileset_asset& ts,
    const std::vector<tile_coord>& cells, int32_t group, int32_t seed) {
  paint_result result;
  const tile_group* g = ts.group(group);
  if (!g || g->kind != tile_group_kind::Terrain || cells.empty())
    return result;
  const tile_grid grid = map.grid(&ts);

  std::set<cell_key> painted;
  for (tile_coord c : cells)
    painted.insert(key_of(c));

  // 1-2. Every vertex of every painted cell takes the group.
  std::unordered_map<int64_t, int32_t> fixed;
  for (const auto& k : painted) {
    auto v = grid.vertex_ids(coord_of(k));
    for (int i = 0; i < kTileVertices; ++i)
      fixed[v[static_cast<size_t>(i)]] = group;
  }

  // 3. Propagate intermediate groups ring by ring.
  std::set<cell_key> processed = painted;
  std::set<cell_key> changed_cells;  // non-painted cells with a changed vertex
  std::set<cell_key> frontier;
  for (const auto& k : painted)
    for (tile_coord n : grid.touching(coord_of(k)))
      if (!processed.count(key_of(n)))
        frontier.insert(key_of(n));
  for (int ring = 0; ring < kMaxTransitionRings && !frontier.empty(); ++ring) {
    std::set<cell_key> ring_changed;
    for (const auto& k : frontier) {
      processed.insert(k);
      tile_coord c = coord_of(k);
      const std::vector<int32_t>* own = tile_corners(map, ts, c);
      if (!own)
        continue;  // empty cell or stamp piece: does not constrain or change
      auto v = grid.vertex_ids(c);
      if (own->size() != v.size())
        continue;
      for (int i = 0; i < kTileVertices; ++i) {
        if (fixed.count(v[static_cast<size_t>(i)]))
          continue;
        const int32_t current = (*own)[static_cast<size_t>(i)];
        for (int j = 0; j < kTileVertices; ++j) {
          auto f = fixed.find(v[static_cast<size_t>(j)]);
          if (f == fixed.end() || ts.has_transition(f->second, current))
            continue;
          auto path = ts.transition_path(f->second, current);
          if (path.size() < 2)
            continue;  // no chain of transitions: leave it (reported unresolved)
          fixed[v[static_cast<size_t>(i)]] = path[1];
          ring_changed.insert(k);
          break;
        }
      }
    }
    changed_cells.insert(ring_changed.begin(), ring_changed.end());
    std::set<cell_key> next;
    for (const auto& k : ring_changed)
      for (tile_coord n : grid.touching(coord_of(k)))
        if (!processed.count(key_of(n)))
          next.insert(key_of(n));
    frontier = std::move(next);
  }

  // 4. Resolve every cell touching a fixed vertex.
  std::set<cell_key> to_resolve = painted;
  for (const auto& k : painted)
    for (tile_coord n : grid.touching(coord_of(k)))
      to_resolve.insert(key_of(n));
  for (const auto& k : changed_cells) {
    to_resolve.insert(k);
    for (tile_coord n : grid.touching(coord_of(k)))
      to_resolve.insert(key_of(n));
  }
  for (const auto& k : to_resolve) {
    tile_coord c = coord_of(k);
    const int32_t current_id = map.get_tile(c);
    auto v = grid.vertex_ids(c);
    std::vector<int32_t> corners(v.size(), 0);
    if (painted.count(k)) {
      for (int i = 0; i < kTileVertices; ++i)
        corners[static_cast<size_t>(i)] = fixed.at(v[static_cast<size_t>(i)]);
    } else {
      const std::vector<int32_t>* own = tile_corners(map, ts, c);
      if (!own || own->size() != corners.size())
        continue;
      bool differs = false;
      for (int i = 0; i < kTileVertices; ++i) {
        auto f = fixed.find(v[static_cast<size_t>(i)]);
        corners[static_cast<size_t>(i)] = f != fixed.end() ? f->second : (*own)[static_cast<size_t>(i)];
        differs = differs || corners[static_cast<size_t>(i)] != (*own)[static_cast<size_t>(i)];
      }
      if (!differs)
        continue;
    }
    bool exact = true;
    int32_t id = resolve_tile(ts, corners, c, seed, exact);
    if (!id)
      continue;
    if (!exact)
      result.unresolved.push_back(c);
    if (id != current_id) {
      result.cells.push_back(c);
      result.ids.push_back(id);
    }
  }
  return result;
}

paint_result paint_plane_terrain(const tilemap_component& map, const tileset_asset& ts,
    const std::vector<tile_coord>& cells, int32_t group, int32_t seed,
    const std::function<std::pair<tile_coord, face_ref>(tile_coord)>& face_of) {
  if (cells.empty())
    return {};
  // The plane as a flat map, rows running down the screen (-level), with
  // room around the painted cells for transitions to spread.
  constexpr int32_t kMargin = kMaxTransitionRings + 2;
  tile_coord lo = cells.front(), hi = cells.front();
  for (tile_coord c : cells) {
    lo = {std::min(lo.x, c.x), std::min(lo.y, c.y)};
    hi = {std::max(hi.x, c.x), std::max(hi.y, c.y)};
  }
  std::shared_ptr<tilemap_component> plane =
      bison::dynamic::instantiate<tilemap_component>(bison::key_t{"genie"}, bison::key_t{"TilemapComponent"});
  plane->set_tileset(map.tileset_path());
  const vec2 size = map.grid(&ts).cell_size();
  (*plane)[bison::key_t{"cell_size"}] = std::vector<float>{size.x, size.y};
  std::vector<tile_coord> known, flipped;
  std::vector<int32_t> ids;
  for (int32_t level = lo.y - kMargin; level <= hi.y + kMargin; ++level)
    for (int32_t column = lo.x - kMargin; column <= hi.x + kMargin; ++column) {
      const auto [c, ref] = face_of({column, level});
      if (const int32_t id = map.get_tile(c, std::nullopt, ref)) {
        known.push_back({column, -level});
        ids.push_back(id);
      }
    }
  plane->set_tiles(known, ids);
  for (tile_coord c : cells)
    flipped.push_back({c.x, -c.y});
  paint_result out = paint_terrain(*plane, ts, flipped, group, seed);
  for (tile_coord& c : out.cells)
    c.y = -c.y;
  for (tile_coord& c : out.unresolved)
    c.y = -c.y;
  return out;
}

// ── Erase and fill ───────────────────────────────────────────────────────────

paint_result erase_cells(const tilemap_component& map, const tileset_asset& ts,
    const std::vector<tile_coord>& cells, bool whole_stamps) {
  std::set<cell_key> targets;
  for (tile_coord c : cells) {
    targets.insert(key_of(c));
    if (!whole_stamps)
      continue;
    if (auto stamp = find_intact_stamp(map, ts, c)) {
      const tile_group* g = ts.group(stamp->group);
      const auto& layout = g->variants[static_cast<size_t>(stamp->variant)];
      for (size_t i = 0; i < layout.size(); ++i)
        if (layout[i])
          targets.insert(key_of({stamp->origin.x + static_cast<int32_t>(i) % g->size[0],
              stamp->origin.y + static_cast<int32_t>(i) / g->size[0]}));
    }
  }
  paint_result result;
  for (const auto& k : targets) {
    tile_coord c = coord_of(k);
    if (map.get_tile(c)) {
      result.cells.push_back(c);
      result.ids.push_back(0);
    }
  }
  return result;
}

std::vector<tile_coord> fill_region(const tilemap_component& map, const tileset_asset& ts, tile_coord start,
    bool exact) {
  const tile_grid grid = map.grid(&ts);
  std::array<int32_t, 4> limit{start.x, start.y, start.x, start.y};
  if (auto b = map.bounds())
    limit = {std::min((*b)[0], start.x), std::min((*b)[1], start.y), std::max((*b)[2], start.x),
        std::max((*b)[3], start.y)};
  limit = {limit[0] - kTileChunkSize, limit[1] - kTileChunkSize, limit[2] + kTileChunkSize,
      limit[3] + kTileChunkSize};

  // Region key: (kind, value). Kinds: 0 empty, 1 group, 2 exact/other id.
  auto region_of = [&](tile_coord c) -> std::pair<int, int32_t> {
    int32_t id = map.get_tile(c);
    if (!id)
      return {0, 0};
    if (exact)
      return {2, id};
    const tile_def* t = ts.tile(id);
    if (t && t->group)
      return {1, t->group};
    return {2, id};
  };
  const auto target = region_of(start);
  std::vector<tile_coord> region;
  std::set<cell_key> seen{key_of(start)};
  std::deque<tile_coord> queue{start};
  while (!queue.empty()) {
    tile_coord c = queue.front();
    queue.pop_front();
    region.push_back(c);
    for (tile_coord n : grid.neighbours(c)) {
      if (n.x < limit[0] || n.y < limit[1] || n.x > limit[2] || n.y > limit[3])
        continue;
      if (seen.count(key_of(n)) || region_of(n) != target)
        continue;
      seen.insert(key_of(n));
      queue.push_back(n);
    }
  }
  std::sort(region.begin(), region.end(), [](tile_coord a, tile_coord b) { return key_of(a) < key_of(b); });
  return region;
}

// ── Stamps ───────────────────────────────────────────────────────────────────

tile_coord stamp_origin(const tile_group& group, tile_coord cell) {
  return {cell.x - group.anchor[0], cell.y - group.anchor[1]};
}

tile_group crop_stamp(const tile_group& group, const stamp_region& region) {
  const int32_t x0 = std::max(region[0], 0), y0 = std::max(region[1], 0);
  const int32_t x1 = std::min(region[0] + region[2], group.size[0]);
  const int32_t y1 = std::min(region[1] + region[3], group.size[1]);
  if (region[2] <= 0 || region[3] <= 0 || x1 <= x0 || y1 <= y0)
    return group;
  tile_group out = group;
  out.size = {x1 - x0, y1 - y0};
  out.anchor = {0, y1 - y0 - 1};
  for (auto& layout : out.variants) {
    std::vector<int32_t> part;
    for (int32_t y = y0; y < y1; ++y)
      for (int32_t x = x0; x < x1; ++x) {
        const size_t i = static_cast<size_t>(y * group.size[0] + x);
        part.push_back(i < layout.size() ? layout[i] : 0);
      }
    layout = std::move(part);
  }
  return out;
}

namespace {

/// @brief @p variant of stamp @p g if it has it, else a random one by weight.
int32_t pick_variant(const tile_group& g, int32_t variant, tile_coord cell, int32_t seed) {
  if (variant >= 0 && variant < static_cast<int32_t>(g.variants.size()))
    return variant;
  std::vector<tile_candidate> choices;
  for (size_t i = 0; i < g.variants.size(); ++i)
    choices.push_back({static_cast<int32_t>(i) + 1, g.variant_weights.empty() ? 1.0f : g.variant_weights[i]});
  const int32_t picked = pick_weighted(choices, cell, seed ^ 0x5A17);
  return picked ? picked - 1 : 0;
}

} // namespace

paint_result place_stamp(const tilemap_component& map, const tileset_asset& ts, tile_coord cell, int32_t group,
    int32_t variant, int32_t seed, const stamp_region& region) {
  paint_result result;
  const tile_group* whole = ts.group(group);
  // A block stands on several faces: place_wall_stamp().
  if (!whole || whole->kind != tile_group_kind::Stamp || whole->variants.empty() || whole->block_depth)
    return result;
  const tile_group cropped = crop_stamp(*whole, region);
  const tile_group* g = &cropped;
  variant = pick_variant(*g, variant, cell, seed);
  const tile_coord origin = stamp_origin(*g, cell);
  const auto& layout = g->variants[static_cast<size_t>(variant)];
  for (size_t i = 0; i < layout.size(); ++i) {
    if (!layout[i])
      continue;
    tile_coord c{origin.x + static_cast<int32_t>(i) % g->size[0], origin.y + static_cast<int32_t>(i) / g->size[0]};
    if (map.get_tile(c) != layout[i]) {
      result.cells.push_back(c);
      result.ids.push_back(layout[i]);
    }
  }
  return result;
}

std::optional<stamp_instance> find_intact_stamp(
    const tilemap_component& map, const tileset_asset& ts, tile_coord cell) {
  const tile_def* t = ts.tile(map.get_tile(cell));
  const tile_group* g = t ? ts.group(t->group) : nullptr;
  if (!g || g->kind != tile_group_kind::Stamp || g->block_depth)
    return std::nullopt;
  tile_coord origin{cell.x - t->stamp_cell[0], cell.y - t->stamp_cell[1]};
  for (size_t v = 0; v < g->variants.size(); ++v) {
    const auto& layout = g->variants[v];
    const size_t own = static_cast<size_t>(t->stamp_cell[1] * g->size[0] + t->stamp_cell[0]);
    if (own >= layout.size() || layout[own] != t->id)
      continue;
    bool intact = true;
    for (size_t i = 0; i < layout.size() && intact; ++i) {
      if (!layout[i])
        continue;
      tile_coord c{origin.x + static_cast<int32_t>(i) % g->size[0], origin.y + static_cast<int32_t>(i) / g->size[0]};
      intact = map.get_tile(c) == layout[i];
    }
    if (intact)
      return stamp_instance{g->id, static_cast<int32_t>(v), origin};
  }
  return std::nullopt;
}

std::vector<int32_t> apply_paint(tilemap_component& map, const paint_result& result) {
  return map.set_tiles(result.cells, result.ids);
}

// ── Painting walls ───────────────────────────────────────────────────────────

tile_edge wall_slot(tile_coord hovered, view_heading heading) {
  // Looking north one sees south faces, looking east west faces, and so on.
  switch (heading) {
  case view_heading::east:
    return {hovered, tile_face::west};
  case view_heading::south:
    return {hovered, tile_face::north};
  case view_heading::west:
    return {hovered, tile_face::east};
  default:
    return {hovered, tile_face::south};
  }
}

tile_coord wall_run_step(view_heading heading) {
  switch (heading) {
  case view_heading::east:
    return {0, 1};
  case view_heading::south:
    return {-1, 0};
  case view_heading::west:
    return {0, -1};
  default:
    return {1, 0};
  }
}

std::optional<wall_write> block_placement(
    const tile_group& block, int32_t col, int32_t row, tile_coord origin, int32_t level) {
  const int32_t depth = block.block_depth;
  const int32_t width = block.size[0] - depth;
  const int32_t height = block.size[1] - depth;
  if (!depth || col < 0 || row < 0 || col >= block.size[0] || row >= block.size[1])
    return std::nullopt;
  if (row < depth) {
    if (col >= width)
      return std::nullopt;
    return wall_write{{origin.x + col, origin.y + row}, {tile_face::floor, level + height}};
  }
  const int32_t at = level + height - 1 - (row - depth);
  if (col < width)
    return wall_write{{origin.x + col, origin.y + depth - 1}, {tile_face::south, at}};
  return wall_write{{origin.x + width - 1, origin.y + depth - 1 - (col - width)}, {tile_face::east, at}};
}

namespace {

/// @brief The pieces of block @p g whose north-west cell is @p origin and
///        bottom level @p level, if a variant of it is there whole.
std::vector<wall_write> intact_block(
    const tilemap_component& map, const tile_group& g, tile_coord origin, int32_t level) {
  for (const auto& layout : g.variants) {
    std::vector<wall_write> out;
    bool intact = true;
    for (size_t i = 0; i < layout.size() && intact; ++i) {
      if (!layout[i])
        continue;
      auto write = block_placement(
          g, static_cast<int32_t>(i) % g.size[0], static_cast<int32_t>(i) / g.size[0], origin, level);
      intact = write && map.get_tile(write->cell, std::nullopt, write->at) == layout[i];
      if (intact) {
        write->value = layout[i];
        out.push_back(*write);
      }
    }
    if (intact && !out.empty())
      return out;
  }
  return {};
}

} // namespace

std::vector<wall_write> find_block(
    const tilemap_component& map, const tileset_asset& ts, tile_coord cell, face_ref at) {
  const tile_def* t = ts.tile(map.get_tile(cell, std::nullopt, at) & kTileIdMask);
  const tile_group* g = t ? ts.group(t->group) : nullptr;
  if (!g || g->kind != tile_group_kind::Stamp || !g->block_depth)
    return {};
  // Where the piece lies in a block at the origin tells where this one is.
  const auto placed = block_placement(*g, t->stamp_cell[0], t->stamp_cell[1], {}, 0);
  if (!placed || placed->at.face != at.face)
    return {};
  return intact_block(map, *g, {cell.x - placed->cell.x, cell.y - placed->cell.y}, at.level - placed->at.level);
}

std::vector<wall_write> find_block_over(
    const tilemap_component& map, const tileset_asset& ts, tile_coord cell, int32_t group, int32_t level) {
  const tile_group* g = ts.group(group);
  if (!g || g->kind != tile_group_kind::Stamp || !g->block_depth)
    return {};
  for (int32_t y = 0; y < g->block_depth; ++y)
    for (int32_t x = 0; x < g->size[0] - g->block_depth; ++x)
      if (auto found = intact_block(map, *g, {cell.x - x, cell.y - y}, level); !found.empty())
        return found;
  return {};
}

std::vector<wall_write> with_whole_blocks(
    const tilemap_component& map, const tileset_asset& ts, std::vector<wall_write> erased) {
  const size_t count = erased.size();
  std::set<std::tuple<int32_t, int32_t, int32_t, int32_t>> taken; // cell, face, level
  auto key = [](const wall_write& w) {
    return std::tuple{w.cell.x, w.cell.y, static_cast<int32_t>(w.at.face), w.at.level};
  };
  for (const wall_write& w : erased)
    taken.insert(key(w));
  for (size_t i = 0; i < count; ++i)
    for (wall_write w : find_block(map, ts, erased[i].cell, erased[i].at))
      if (taken.insert(key(w)).second) {
        w.value = 0;
        erased.push_back(w);
      }
  return erased;
}

std::vector<wall_write> place_wall_stamp(const tileset_asset& ts, tile_coord hovered, view_heading heading,
    int32_t group, int32_t variant, int32_t seed, const stamp_region& region, int32_t level) {
  std::vector<wall_write> out;
  const tile_group* whole = ts.group(group);
  if (!whole || whole->kind != tile_group_kind::Stamp || whole->variants.empty())
    return out;
  if (whole->block_depth) {
    const auto& pieces = whole->variants[static_cast<size_t>(pick_variant(*whole, variant, hovered, seed))];
    const bool all = region[2] <= 0 || region[3] <= 0;
    for (size_t i = 0; i < pieces.size(); ++i) {
      const int32_t col = static_cast<int32_t>(i) % whole->size[0];
      const int32_t row = static_cast<int32_t>(i) / whole->size[0];
      if (!pieces[i] || !(all || (col >= region[0] && col < region[0] + region[2] && row >= region[1] &&
                               row < region[1] + region[3])))
        continue;
      if (auto write = block_placement(*whole, col, row, stamp_origin(*whole, hovered), level)) {
        write->value = pieces[i];
        out.push_back(*write);
      }
    }
    return out;
  }
  const tile_group g = crop_stamp(*whole, region);
  variant = pick_variant(g, variant, hovered, seed);
  const tile_edge slot = wall_slot(hovered, heading);
  const tile_coord step = wall_run_step(heading);
  const auto& layout = g.variants[static_cast<size_t>(variant)];
  for (size_t i = 0; i < layout.size(); ++i) {
    if (!layout[i])
      continue;
    const int32_t col = static_cast<int32_t>(i) % g.size[0];
    const int32_t row = static_cast<int32_t>(i) / g.size[0];
    const int32_t along = col - g.anchor[0];
    out.push_back({{slot.cell.x + along * step.x, slot.cell.y + along * step.y},
        {slot.face, level + g.size[1] - 1 - row}, layout[i]});
  }
  return out;
}

std::vector<wall_write> erase_wall(
    const tilemap_component& map, tile_coord hovered, view_heading heading, bool bottom_only, int32_t level) {
  const tile_edge slot = wall_slot(hovered, heading);
  std::vector<wall_write> out;
  for (const face_ref& at : map.faces())
    if (at.face == slot.face && (bottom_only ? at.level == level : at.level >= level) && map.get_tile(slot.cell, std::nullopt, at))
      out.push_back({slot.cell, at, 0});
  return out;
}

} // namespace bdg::genie
