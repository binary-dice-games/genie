// MIT License © 2026 Binary Dice Games
/// @file occluder_index.cpp
#include "src/scene/occluder_index.hpp"
#include "src/math/scene_grid.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/occluder_component.hpp"
#include "src/scene/tilemap_collision.hpp"
#include "src/scene/tilemap_component.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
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

/// Appends a tilemap's chunk outlines (cached per chunk revision). Loops of
/// one chunk share an id and keep their winding so holes stay holes.
int gather_tilemap_edges(
    tilemap_component& map, const rect& bounds, std::vector<occlusion::edge>& out, int next) {
  if (!map.occludes())
    return next;
  tileset_asset* ts = map.cached_tileset();
  if (!ts || ts->state() != "loaded"_key)
    return next;
  const transform2d world = map.world_transform(ts);
  const uint32_t mask = map.occluder_light_mask();
  auto& cache = map.occluders();
  const uint64_t stamp = (reinterpret_cast<std::uintptr_t>(ts) * 1099511628211ull) ^ static_cast<uint64_t>(ts->revision());
  if (cache.stamp != stamp) {
    cache.chunks.clear();
    cache.stamp = stamp;
  }
  std::set<std::pair<int32_t, int32_t>> present;
  for (tile_coord chunk : tilemap_collision_chunks(map)) {
    const std::pair<int32_t, int32_t> key{chunk.x, chunk.y};
    present.insert(key);
    const uint64_t rev = tilemap_collision_revision(map, chunk);
    auto it = cache.chunks.find(key);
    if (it == cache.chunks.end() || it->second.first != rev)
      it = cache.chunks.insert_or_assign(key, std::make_pair(rev, tilemap_chunk_occluders(map, *ts, chunk))).first;
    const tile_occluder_outline& outline = it->second.second;

    if (!outline.loops.empty()) {
      const size_t first = out.size();
      for (const collision_polygon& loop : outline.loops)
        for (size_t i = 0; i < loop.size(); ++i)
          out.push_back({world.apply(loop[i]), world.apply(loop[(i + 1) % loop.size()]), next, true,
              occlusion::cull_mode::disabled, mask});
      if (keep_if_in_reach(out, first, bounds))
        ++next;
    }
    for (const std::array<vec2, 2>& wall : outline.walls) {
      const size_t first = out.size();
      out.push_back({world.apply(wall[0]), world.apply(wall[1]), next, false, occlusion::cull_mode::disabled, mask});
      if (keep_if_in_reach(out, first, bounds))
        ++next;
    }
    for (const collision_polygon& shape : outline.shapes) {
      std::vector<vec2> pts;
      pts.reserve(shape.size());
      for (const vec2& p : shape)
        pts.push_back(world.apply(p));
      const size_t first = out.size();
      occlusion::append_closed(out, std::move(pts), next, mask);
      if (keep_if_in_reach(out, first, bounds))
        ++next;
    }
  }
  for (auto it = cache.chunks.begin(); it != cache.chunks.end();)
    it = present.count(it->first) ? std::next(it) : cache.chunks.erase(it);
  return next;
}

} // namespace

int gather_occluder_edges(layer& lyr, const rect& bounds, std::vector<occlusion::edge>& out, int first_polygon_id) {
  int next = first_polygon_id;
  lyr.for_each_component<occluder_component>("OccluderComponent"_key, [&](object& obj, occluder_component& comp) {
    const size_t first = out.size();
    if (comp.append_edges(obj, next, out) && keep_if_in_reach(out, first, bounds))
      ++next;
  });
  lyr.for_each_component<tilemap_component>("TilemapComponent"_key, [&](object&, tilemap_component& map) {
    next = gather_tilemap_edges(map, bounds, out, next);
  });
  return next;
}

int frame_occluders::gather(layer& lyr, const rect& bounds, std::vector<occlusion::edge>& out, int first_polygon_id) {
  auto [it, added] = layers_.try_emplace(&lyr);
  per_layer& made = it->second;
  if (added) {
    lyr.for_each_component<occluder_component>("OccluderComponent"_key, [&](object& obj, occluder_component& comp) {
      const size_t first = made.edges.size();
      if (comp.append_edges(obj, 0, made.edges) && made.edges.size() > first)
        made.shapes.push_back({edges_bounds(made.edges, first), first, made.edges.size() - first});
    });
  }
  int next = first_polygon_id;
  for (const shape& s : made.shapes) {
    if (!s.bounds.intersects(bounds))
      continue;
    for (size_t i = s.first; i < s.first + s.count; ++i) {
      out.push_back(made.edges[i]);
      out.back().polygon = next;
    }
    ++next;
  }
  lyr.for_each_component<tilemap_component>("TilemapComponent"_key, [&](object&, tilemap_component& map) {
    next = gather_tilemap_edges(map, bounds, out, next);
  });
  return next;
}

int gather_slice_occluder_edges(layer& lyr, int32_t row, float level_height, vec2 offset, const rect& bounds,
    std::vector<occlusion::edge>& out, int first_polygon_id) {
  int next = first_polygon_id;
  // Occluder shapes stand on their object's floor point, drawn upward.
  lyr.for_each_component<occluder_component>("OccluderComponent"_key, [&](object& obj, occluder_component& comp) {
    const transform2d world = obj.world_transform();
    if (grid_index(world.ty, level_height) != row)
      return;
    const size_t first = out.size();
    if (!comp.append_edges(obj, next, out))
      return;
    const float rise = offset.y - height_of(obj) - world.ty;
    for (size_t i = first; i < out.size(); ++i) {
      out[i].a = {out[i].a.x + offset.x, out[i].a.y + rise};
      out[i].b = {out[i].b.x + offset.x, out[i].b.y + rise};
    }
    if (keep_if_in_reach(out, first, bounds))
      ++next;
  });
  lyr.for_each_component<tilemap_component>("TilemapComponent"_key, [&](object& obj, tilemap_component& map) {
    const tileset_asset* ts = map.cached_tileset();
    if (!map.occludes() || !ts || ts->state() != "loaded"_key || !ts->has_occluders())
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
      const tileset_asset* ts = map.cached_tileset();
      found = found || (map.occludes() && ts && ts->state() == "loaded"_key && ts->has_occluders());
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
