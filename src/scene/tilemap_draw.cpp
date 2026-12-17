// MIT License © 2026 Binary Dice Games
/// @file tilemap_draw.cpp
#include "src/scene/tilemap_draw.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/scene/object.hpp"
#include "src/scene/sort_order.hpp"
#include "src/scene/tilemap_component.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

bool loaded(const asset* a) {
  return a && a->state() == "loaded"_key;
}

uint64_t mix(uint64_t h, uint64_t v) {
  h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
  return h;
}

uint64_t float_bits(float f) {
  uint32_t u = 0;
  std::memcpy(&u, &f, sizeof(u));
  return u;
}

vec2 image_size_px(const atlas_asset& atlas, const atlas_image_entry& entry) {
  const vec2 page = atlas.page_size();
  return {(entry.uv.max.x - entry.uv.min.x) * page.x, (entry.uv.max.y - entry.uv.min.y) * page.y};
}

bool sorts_per_tile(object& obj) {
  auto* map = dynamic_cast<tilemap_component*>(obj.find_component("TilemapComponent"_key));
  return map && map->sort_per_tile();
}

} // namespace

rect tilemap_chunk_world_rect(const tilemap_component& map, tile_coord chunk) {
  const tile_grid grid = map.grid(map.cached_tileset());
  rect local = grid.chunk_bounds(chunk);
  const auto oh = map.overhang();
  local.min.x -= oh[0];
  local.min.y -= oh[1];
  local.max.x += oh[2];
  local.max.y += oh[3];
  return map.draw_transform().transform_rect(local);
}

void sync_tilemap_geometry(layer& lyr, asset_manager& manager) {
  lyr.for_each_component<tilemap_component>("TilemapComponent"_key, [&](object& obj, tilemap_component& map) {
    tileset_asset* ts = map.resolved_tileset(manager);
    atlas_asset* atlas = map.resolved_atlas(manager);
    const bool ts_ok = loaded(ts);
    const bool atlas_ok = loaded(atlas);
    uint64_t stamp = 1;
    stamp = mix(stamp, reinterpret_cast<uintptr_t>(ts));
    stamp = mix(stamp, ts_ok ? static_cast<uint64_t>(ts->revision()) : 0);
    stamp = mix(stamp, ts_ok);
    stamp = mix(stamp, reinterpret_cast<uintptr_t>(atlas));
    stamp = mix(stamp, atlas_ok);
    const vec2 cell = map.cell_size(ts_ok ? ts : nullptr);
    stamp = mix(stamp, float_bits(cell.x));
    stamp = mix(stamp, float_bits(cell.y));
    // Page and mirror: a replicated write to them bypasses set_page().
    stamp = mix(stamp, std::hash<std::string>{}(map.page()));
    const vec2 pivot = map.flip_pivot();
    stamp = mix(stamp, (map.flip_x() ? 1u : 0u) | (map.flip_y() ? 2u : 0u));
    stamp = mix(stamp, float_bits(pivot.x));
    stamp = mix(stamp, float_bits(pivot.y));
    std::array<float, 4> oh{0, 0, 0, 0};
    if (ts_ok && atlas_ok) {
      const vec2 tile = ts->definition().grid.tile_size;
      const auto px = ts->overhang(atlas);
      const float sx = tile.x > 0 ? cell.x / tile.x : 1.0f;
      const float sy = tile.y > 0 ? cell.y / tile.y : 1.0f;
      oh = {px[0] * sx, px[1] * sy, px[2] * sx, px[3] * sy};
    }
    if (map.update_geometry(stamp, oh))
      lyr.mark_dirty(obj);
  });
}

void expand_tilemap_cells(
    layer& lyr, std::vector<mesh_cell_ref>& cells, const rect& visible_world, tilemap_visibility& visibility) {
  bool any = false;
  for (const auto& c : cells)
    any = any || c.cell_index == kTilemapChunkCell;
  if (!any)
    return;
  const sort_mode mode = layer_sort_mode(lyr);
  const bool per_tile = mode == sort_mode::YSort || mode == sort_mode::Axis;
  std::vector<mesh_cell_ref> out;
  out.reserve(cells.size());
  for (const auto& c : cells) {
    if (c.cell_index != kTilemapChunkCell) {
      out.push_back(c);
      continue;
    }
    auto& chunks = visibility[c.obj];
    if (chunks.empty() && !(per_tile && sorts_per_tile(*c.obj)))
      out.push_back({c.obj, kTilemapCell});
    chunks.push_back({c.tile_x, c.tile_y});
  }
  if (per_tile) {
    for (auto& [obj, chunks] : visibility) {
      auto* map = dynamic_cast<tilemap_component*>(obj->find_component("TilemapComponent"_key));
      if (!map || !map->sort_per_tile())
        continue;
      for (const tile_draw& t : visible_tiles(*map, chunks, visible_world, 0.0))
        out.push_back({obj, kTilemapTileCell, static_cast<int16_t>(t.cell.x), static_cast<int16_t>(t.cell.y)});
    }
  }
  cells = std::move(out);
}

rect tile_image_rect(const tile_grid& grid, vec2 tile_size, tile_coord c, vec2 image_px) {
  const rect bounds = grid.cell_bounds(c);
  const vec2 cell = grid.cell_size();
  const float sx = tile_size.x > 0 ? cell.x / tile_size.x : 1.0f;
  const float sy = tile_size.y > 0 ? cell.y / tile_size.y : 1.0f;
  const float w = image_px.x * sx;
  const float h = image_px.y * sy;
  rect r;
  r.max.y = bounds.max.y;
  r.min.y = bounds.max.y - h;
  if (grid.orientation() == tile_orientation::Orthogonal) {
    r.min.x = bounds.min.x;
  } else {
    r.min.x = (bounds.min.x + bounds.max.x) * 0.5f - w * 0.5f;
  }
  r.max.x = r.min.x + w;
  return r;
}

const std::string& tile_frame_image(const tile_def& tile, const atlas_asset& atlas, double time_seconds, bool loop) {
  if (!tile.animation.empty()) {
    const auto& frames = atlas.animation_frames(tile.animation);
    if (!frames.empty()) {
      const double rate = tile.frame_rate > 0 ? tile.frame_rate : 8.0;
      auto index = static_cast<int64_t>(std::floor(std::max(0.0, time_seconds) * rate));
      const auto count = static_cast<int64_t>(frames.size());
      return frames[static_cast<size_t>(loop ? index % count : std::min(index, count - 1))];
    }
  }
  return tile.image;
}

std::vector<tile_draw> visible_tiles(const tilemap_component& map, const std::vector<tile_coord>& chunks,
    const rect& visible_world, double time_seconds) {
  std::vector<tile_draw> out;
  const tileset_asset* ts = map.cached_tileset();
  const atlas_asset* atlas = map.cached_atlas();
  if (!loaded(ts) || !loaded(atlas))
    return out;
  if (time_seconds > 0.0)
    map.set_drawn_time(time_seconds);
  const double time = map.playback_time().value_or(time_seconds);
  const tile_grid grid = map.grid(ts);
  const vec2 tile_size = ts->definition().grid.tile_size;
  const transform2d world = map.draw_transform();
  std::vector<std::pair<tile_coord, int32_t>> cells;
  map.for_each_chunk([&](tile_coord chunk, const int32_t* ids) {
    if (std::find(chunks.begin(), chunks.end(), chunk) == chunks.end())
      return;
    for (int32_t i = 0; i < kTileChunkCells; ++i)
      if (ids[i])
        cells.push_back({{chunk.x * kTileChunkSize + i % kTileChunkSize, chunk.y * kTileChunkSize + i / kTileChunkSize},
            ids[i]});
  });
  std::sort(cells.begin(), cells.end(), [&](const auto& a, const auto& b) { return grid.render_before(a.first, b.first); });
  // Mirrored upside down, the rows nearer the viewer are the first ones.
  if (map.flip_y())
    std::reverse(cells.begin(), cells.end());
  for (const auto& [cell, id] : cells) {
    const tile_def* t = ts->tile(id);
    if (!t)
      continue;
    const std::string& image = tile_frame_image(*t, *atlas, time, map.loop());
    auto entry = atlas->find_image(image);
    if (!entry)
      continue;
    rect local = tile_image_rect(grid, tile_size, cell, image_size_px(*atlas, *entry));
    if (!world.transform_rect(local).intersects(visible_world))
      continue;
    out.push_back({cell, id, &image, local});
  }
  return out;
}

std::vector<tile_draw> tile_at(const tilemap_component& map, tile_coord cell, double time_seconds) {
  const tileset_asset* ts = map.cached_tileset();
  const atlas_asset* atlas = map.cached_atlas();
  if (!loaded(ts) || !loaded(atlas))
    return {};
  const tile_def* t = ts->tile(map.get_tile(cell));
  if (!t)
    return {};
  if (time_seconds > 0.0)
    map.set_drawn_time(time_seconds);
  const std::string& image = tile_frame_image(*t, *atlas, map.playback_time().value_or(time_seconds), map.loop());
  auto entry = atlas->find_image(image);
  if (!entry)
    return {};
  const tile_grid grid = map.grid(ts);
  return {{cell, t->id, &image, tile_image_rect(grid, ts->definition().grid.tile_size, cell,
                                    image_size_px(*atlas, *entry))}};
}

int tile_stack_rows(const tilemap_component& map, tile_coord cell) {
  const tileset_asset* ts = map.cached_tileset();
  return loaded(ts) ? tile_stack_rows(map, ts, cell) : 0;
}

int tile_stack_rows(const tilemap_component& map, const tileset_asset* ts, tile_coord cell) {
  if (!ts || map.flip_y() || ts->definition().grid.orientation != tile_orientation::Orthogonal)
    return 0;
  const tile_def* t = ts->tile(map.get_tile(cell));
  const tile_group* g = t ? ts->group(t->group) : nullptr;
  if (!g || g->kind != tile_group_kind::Stamp)
    return 0;
  int rows = 0;
  for (;;) {
    const tile_def* below = ts->tile(map.get_tile({cell.x, cell.y + rows + 1}));
    if (!below || below->group != t->group || below->stamp_cell[0] != t->stamp_cell[0] ||
        below->stamp_cell[1] != t->stamp_cell[1] + rows + 1)
      return rows;
    ++rows;
  }
}

float tile_floor_y(const tilemap_component& map, tile_coord cell) {
  const tileset_asset* ts = map.cached_tileset();
  const tile_grid grid = map.grid(loaded(ts) ? ts : nullptr);
  const rect bounds = grid.cell_bounds({cell.x, cell.y + tile_stack_rows(map, cell)});
  return map.flip_y() ? bounds.min.y : bounds.max.y;
}

vec2 tile_sort_point(const tilemap_component& map, tile_coord cell) {
  const tileset_asset* ts = map.cached_tileset();
  const tile_grid grid = map.grid(loaded(ts) ? ts : nullptr);
  const rect bounds = grid.cell_bounds(cell);
  // The visual bottom edge: the local top one when mirrored upside down.
  const float up = map.flip_y() ? -1.0f : 1.0f;
  vec2 local{(bounds.min.x + bounds.max.x) * 0.5f, map.flip_y() ? bounds.min.y : bounds.max.y};
  if (loaded(ts)) {
    auto v = ts->property(map.get_tile(cell), "sort_offset");
    if (v && std::holds_alternative<std::vector<float>>(*v)) {
      const auto& o = std::get<std::vector<float>>(*v);
      if (o.size() == 2) {
        local.x += o[0];
        local.y += up * o[1];
      }
    }
  }
  return map.world_transform().apply(local);
}

} // namespace bdg::genie
