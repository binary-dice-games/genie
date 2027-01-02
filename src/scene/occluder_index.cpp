// MIT License © 2026 Binary Dice Games
/// @file occluder_index.cpp
#include "src/scene/occluder_index.hpp"
#include "src/core/revision.hpp"
#include "src/math/scene_grid.hpp"
#include "src/scene/floor_agent_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/occluder_component.hpp"
#include "src/scene/tilemap_collision.hpp"
#include "src/scene/tilemap_component.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <memory>
#include <set>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

rect edges_bounds(const std::vector<occlusion::edge>& edges, size_t first) {
  rect r{{1e30f, 1e30f}, {-1e30f, -1e30f}};
  for (size_t i = first; i < edges.size(); ++i) {
    for (const vec2& p : {edges[i].a, edges[i].b}) {
      r.min.x = std::min(r.min.x, p.x);
      r.min.y = std::min(r.min.y, p.y);
      r.max.x = std::max(r.max.x, p.x);
      r.max.y = std::max(r.max.y, p.y);
    }
  }
  return r;
}

/// Keeps the edges appended since @p first only if their bounds meet @p bounds.
bool keep_if_in_reach(std::vector<occlusion::edge>& out, size_t first, const rect& bounds) {
  if (out.size() == first)
    return false;
  if (edges_bounds(out, first).intersects(bounds))
    return true;
  out.resize(first);
  return false;
}

bool same_transform(const transform2d& a, const transform2d& b) {
  return a.m00 == b.m00 && a.m01 == b.m01 && a.m10 == b.m10 && a.m11 == b.m11 && a.tx == b.tx && a.ty == b.ty;
}

/// Appends a kept shape under its own polygon id when it is within @p bounds.
void append_if_in_reach(const std::vector<occlusion::edge>& edges, const rect& shape_bounds, const rect& bounds,
    std::vector<occlusion::edge>& out, int& next) {
  if (edges.empty() || !shape_bounds.intersects(bounds))
    return;
  for (const occlusion::edge& e : edges) {
    out.push_back(e);
    out.back().polygon = next;
  }
  ++next;
}

} // namespace

void occluder_index::sync_map(tilemap_component& map, map_entry& entry) {
  const tileset_asset* ts = map.occludes() ? collision_tileset(map, map.cached_tileset()) : nullptr;
  if (!ts) {
    if (entry.instance)
      revision_ = next_revision();
    entry = {};
    return;
  }
  const transform2d world = map.world_transform(ts);
  const uint32_t mask = map.occluder_light_mask();
  auto& cache = map.occluders();
  const uint64_t stamp = (reinterpret_cast<std::uintptr_t>(ts) * 1099511628211ull) ^ static_cast<uint64_t>(ts->revision());
  if (cache.stamp != stamp) {
    cache.chunks.clear();
    cache.stamp = stamp;
  }
  if (!cache.instance)
    cache.instance = next_revision();
  const int32_t base = map.grid_level(ts);
  std::vector<std::pair<std::array<int32_t, 3>, uint64_t>> chunks;
  std::set<int32_t> levels{0};
  for (const face_ref& at : map.filled())
    levels.insert(at.level);
  for (const int32_t level : levels)
    for (const auto& [chunk, rev] : tilemap_occluder_chunks(map, level))
      chunks.push_back({{level, chunk.x, chunk.y}, rev});
  if (entry.instance == cache.instance && entry.tileset == stamp && entry.mask == mask && entry.base == base &&
      same_transform(entry.world, world) && entry.chunks == chunks)
    return;

  revision_ = next_revision();
  entry.instance = cache.instance;
  entry.tileset = stamp;
  entry.mask = mask;
  entry.world = world;
  entry.base = base;
  entry.chunks = std::move(chunks);
  entry.shapes.clear();
  const auto keep = [&](std::vector<occlusion::edge>&& edges, int32_t level) {
    if (edges.empty())
      return;
    const rect around = edges_bounds(edges, 0);
    entry.shapes.push_back({around, std::move(edges), base + level});
    ++shapes_built_;
  };
  std::set<std::array<int32_t, 3>> present;
  for (const auto& [key, rev] : entry.chunks) {
    present.insert(key);
    const int32_t level = key[0];
    auto it = cache.chunks.find(key);
    if (it == cache.chunks.end() || it->second.first != rev) {
      const tile_coord chunk{key[1], key[2]};
      it = cache.chunks.insert_or_assign(key, std::make_pair(rev, tilemap_chunk_occluders(map, *ts, chunk, level)))
               .first;
    }
    const tile_occluder_outline& outline = it->second.second;

    std::vector<occlusion::edge> loops;
    for (const collision_polygon& loop : outline.loops)
      for (size_t i = 0; i < loop.size(); ++i)
        loops.push_back({world.apply(loop[i]), world.apply(loop[(i + 1) % loop.size()]), 0, true,
            occlusion::cull_mode::disabled, mask});
    keep(std::move(loops), level);
    for (const std::array<vec2, 2>& wall : outline.walls)
      keep({{world.apply(wall[0]), world.apply(wall[1]), 0, false, occlusion::cull_mode::disabled, mask}}, level);
    for (const collision_polygon& shape : outline.shapes) {
      std::vector<vec2> pts;
      pts.reserve(shape.size());
      for (const vec2& p : shape)
        pts.push_back(world.apply(p));
      std::vector<occlusion::edge> closed;
      occlusion::append_closed(closed, std::move(pts), 0, mask);
      keep(std::move(closed), level);
    }
  }
  for (auto it = cache.chunks.begin(); it != cache.chunks.end();)
    it = present.count(it->first) ? std::next(it) : cache.chunks.erase(it);
}

storey storey_under(layer& lyr, vec2 at, float z) {
  storey out;
  if (z <= 0.0f)
    return out;
  lyr.for_each_component<tilemap_component>("TilemapComponent"_key, [&](object&, tilemap_component& map) {
    if (map.tile_sprite())
      return;
    const float unit = map.level_unit();
    const tileset_asset* ts = map.cached_tileset();
    const vec2 cell = map.grid(ts).cell_size();
    const int32_t base = map.grid_level(ts);
    if (unit <= 0.0f || cell.x <= 0.0f || cell.y <= 0.0f || (base <= 0 && !map.has_structure()))
      return;
    const vec2 local = map.world_transform(ts).inverse().apply(at);
    const vec2 cell_point{local.x / cell.x, local.y / cell.y};
    const float over = z / unit - static_cast<float>(base);
    if (over < -1e-4f)
      return;
    const float surface = surface_below(map, cell_point, over);
    // Under it all is ground, which a raised map has only where it has tiles.
    if (surface <= 0.0f &&
        (base <= 0 || !(map.get_tile({static_cast<int32_t>(std::floor(cell_point.x)),
                           static_cast<int32_t>(std::floor(cell_point.y))}) & kTileIdMask)))
      return;
    const float height = (surface + static_cast<float>(base)) * unit;
    if (height > out.height)
      out = {grid_index(height + 1e-3f * unit, unit), height};
  });
  return out;
}

void occluder_index::sync_components(layer& lyr) {
  size_t count = 0;
  lyr.for_each_component<occluder_component>("OccluderComponent"_key, [&](object& obj, occluder_component& comp) {
    if (count == components_.size())
      components_.emplace_back();
    component_entry& entry = components_[count++];
    const occluder_outline_inputs outline = comp.enabled() ? comp.outline_inputs(obj) : occluder_outline_inputs{};
    const transform2d world = obj.world_transform();
    const uint32_t mask = comp.light_mask();
    entry.height = height_of(obj);
    const int32_t level = storey_under(lyr, {world.tx, world.ty}, entry.height).level;
    if (entry.edges.level != level) {
      entry.edges.level = level;
      revision_ = next_revision();
    }
    if (entry.component == &comp && entry.outline == outline && entry.mask == mask && same_transform(entry.world, world))
      return;
    revision_ = next_revision();
    entry.component = &comp;
    entry.outline = outline;
    entry.world = world;
    entry.mask = mask;
    entry.edges.edges.clear();
    std::vector<vec2> pts = occluder_outline(outline);
    if (pts.size() < 3)
      return;
    for (vec2& p : pts)
      p = world.apply(p);
    occlusion::append_closed(entry.edges.edges, std::move(pts), 0, mask);
    if (entry.edges.edges.empty())
      return;
    entry.edges.bounds = edges_bounds(entry.edges.edges, 0);
    ++shapes_built_;
  });
  if (components_.size() != count)
    revision_ = next_revision();
  components_.resize(count);
}

void occluder_index::sync_maps(layer& lyr) {
  size_t maps = 0;
  lyr.for_each_component<tilemap_component>("TilemapComponent"_key, [&](object&, tilemap_component& map) {
    if (maps == maps_.size())
      maps_.emplace_back();
    sync_map(map, maps_[maps++]);
  });
  if (maps_.size() != maps)
    revision_ = next_revision();
  maps_.resize(maps);
}

int occluder_index::gather(
    const rect& bounds, std::vector<occlusion::edge>& out, int first_polygon_id, int32_t level) const {
  int next = first_polygon_id;
  for (const component_entry& entry : components_)
    if (entry.edges.level == level)
      append_if_in_reach(entry.edges.edges, entry.edges.bounds, bounds, out, next);
  for (const map_entry& entry : maps_)
    for (const shape& s : entry.shapes)
      if (s.level == level)
        append_if_in_reach(s.edges, s.bounds, bounds, out, next);
  return next;
}

int occluder_index::gather_slice_shapes(int32_t row, float level_height, vec2 offset, const rect& bounds,
    std::vector<occlusion::edge>& out, int first_polygon_id) const {
  int next = first_polygon_id;
  for (const component_entry& entry : components_) {
    if (entry.edges.edges.empty() || grid_index(entry.world.ty, level_height) != row)
      continue;
    const float rise = offset.y - entry.height - entry.world.ty;
    const size_t first = out.size();
    for (const occlusion::edge& e : entry.edges.edges) {
      out.push_back(e);
      out.back().a = {e.a.x + offset.x, e.a.y + rise};
      out.back().b = {e.b.x + offset.x, e.b.y + rise};
      out.back().polygon = next;
    }
    if (keep_if_in_reach(out, first, bounds))
      ++next;
  }
  return next;
}

occluder_index& occluders_of_layer(layer& lyr) {
  std::shared_ptr<occluder_index>& index = lyr.occluder_cache();
  if (!index)
    index = std::make_shared<occluder_index>();
  return *index;
}

occluder_index& frame_occluders::synced(layer& lyr) {
  occluder_index& index = occluders_of_layer(lyr);
  if (synced_.insert(&lyr).second)
    index.sync_components(lyr);
  return index;
}

uint64_t frame_occluders::revision(layer& lyr) {
  occluder_index& index = synced(lyr);
  index.sync_maps(lyr);
  return index.revision();
}

int frame_occluders::gather(
    layer& lyr, const rect& bounds, std::vector<occlusion::edge>& out, int first_polygon_id, int32_t level) {
  occluder_index& index = synced(lyr);
  index.sync_maps(lyr);
  return index.gather(bounds, out, first_polygon_id, level);
}

int gather_occluder_edges(
    layer& lyr, const rect& bounds, std::vector<occlusion::edge>& out, int first_polygon_id, int32_t level) {
  return frame_occluders{}.gather(lyr, bounds, out, first_polygon_id, level);
}

int gather_slice_occluder_edges(layer& lyr, int32_t row, float level_height, vec2 offset, const rect& bounds,
    std::vector<occlusion::edge>& out, int first_polygon_id) {
  return frame_occluders{}.gather_slice(lyr, row, level_height, offset, bounds, out, first_polygon_id);
}

int frame_occluders::gather_slice(layer& lyr, int32_t row, float level_height, vec2 offset, const rect& bounds,
    std::vector<occlusion::edge>& out, int first_polygon_id) {
  // Occluder shapes stand on their object's floor point, drawn upward.
  int next = synced(lyr).gather_slice_shapes(row, level_height, offset, bounds, out, first_polygon_id);
  lyr.for_each_component<tilemap_component>("TilemapComponent"_key, [&](object& obj, tilemap_component& map) {
    const tileset_asset* ts = collision_tileset(map, map.cached_tileset());
    if (!map.occludes() || !ts || (!ts->has_occluders() && map.block_levels().empty()))
      return;
    const transform2d world = map.world_transform(ts);
    const transform2d plane{
        world.m00, 0.0f, 0.0f, world.m11, world.tx + offset.x, offset.y - map.grid_elevation(ts) * level_height};
    const uint32_t mask = map.occluder_light_mask();
    const auto close = [&](size_t first) {
      if (keep_if_in_reach(out, first, bounds))
        ++next;
    };
    for (const slice_occluders& slice : tilemap_slice_occluders(map, *ts)) {
      if (map.row_slice(ts, slice.row) != row)
        continue;
      for (const tile_occluder_outline& outline : slice.outlines) {
        const size_t loops = out.size();
        for (const collision_polygon& loop : outline.loops)
          for (size_t i = 0; i < loop.size(); ++i)
            out.push_back({plane.apply(loop[i]), plane.apply(loop[(i + 1) % loop.size()]), next, true,
                occlusion::cull_mode::disabled, mask});
        close(loops);
        for (const collision_polygon& shape : outline.shapes) {
          std::vector<vec2> pts;
          for (const vec2& p : shape)
            pts.push_back(plane.apply(p));
          const size_t first = out.size();
          occlusion::append_closed(out, std::move(pts), next, mask);
          close(first);
        }
      }
    }
  });
  return next;
}

bool layer_has_occluders(layer& lyr) {
  bool found = false;
  lyr.for_each_component<occluder_component>("OccluderComponent"_key, [&](object&, occluder_component& comp) {
    found = found || comp.enabled();
  });
  if (!found) {
    lyr.for_each_component<tilemap_component>("TilemapComponent"_key, [&](object&, tilemap_component& map) {
      const tileset_asset* ts = collision_tileset(map, map.cached_tileset());
      found = found || (map.occludes() && ts && (ts->has_occluders() || !map.block_levels().empty()));
    });
  }
  return found;
}

uint64_t hash_edges(const std::vector<occlusion::edge>& edges) {
  uint64_t h = 1469598103934665603ull;
  auto mix = [&h](const void* data, size_t n) {
    const auto* p = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < n; ++i) {
      h ^= p[i];
      h *= 1099511628211ull;
    }
  };
  for (const occlusion::edge& e : edges) {
    const float v[4] = {e.a.x, e.a.y, e.b.x, e.b.y};
    mix(v, sizeof v);
    const int32_t meta[4] = {e.polygon, e.closed ? 1 : 0, static_cast<int32_t>(e.cull), static_cast<int32_t>(e.mask)};
    mix(meta, sizeof meta);
  }
  return h;
}

} // namespace bdg::genie
