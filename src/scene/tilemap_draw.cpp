// MIT License © 2026 Binary Dice Games
/// @file tilemap_draw.cpp
#include "src/scene/tilemap_draw.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/logging/genie_log.hpp"
#include "src/scene/object.hpp"
#include "src/scene/sort_order.hpp"
#include "src/scene/tilemap_component.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <numeric>
#include <optional>
#include <set>
#include <tuple>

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
  if (map.has_structure()) {
    // Walls rise above their cells, in whichever direction the view calls up.
    int32_t levels = 0;
    for (const face_ref& f : map.faces())
      levels = std::max(levels, f.face == tile_face::floor ? std::abs(f.level) : std::abs(f.level) + 1);
    const float rise = static_cast<float>(levels) * grid.cell_size().y;
    local.min = local.min - vec2{rise, rise};
    local.max = local.max + vec2{rise, rise};
  }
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
    layer& lyr, std::vector<mesh_cell_ref>& cells, const rect& visible_world, tilemap_visibility& visibility,
    const face_view& faces) {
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
      for (const tile_draw& t : visible_tiles(*map, chunks, visible_world, 0.0, faces.heading, faces.near_row))
        out.push_back({obj, kTilemapTileCell, static_cast<int16_t>(t.cell.x), static_cast<int16_t>(t.cell.y)});
      for (const wall_draw& w : visible_walls(*map, chunks, 0.0, faces))
        out.push_back({obj, kTilemapWallCell, static_cast<int16_t>(w.cell.x), static_cast<int16_t>(w.cell.y),
            static_cast<uint8_t>(w.at.face), static_cast<int16_t>(w.at.level)});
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
    const rect& visible_world, double time_seconds, view_heading heading, std::optional<float> near_row) {
  std::vector<tile_draw> out;
  const tileset_asset* ts = map.cached_tileset();
  const atlas_asset* atlas = map.cached_atlas();
  if (!loaded(ts) || !loaded(atlas) || (map.has_structure() && !volume_drawable(map)))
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
  if (heading == view_heading::north) {
    std::sort(
        cells.begin(), cells.end(), [&](const auto& a, const auto& b) { return grid.render_before(a.first, b.first); });
  } else {
    // Back to front, then left to right, as the turned view sees the cells.
    view_2d view;
    view.heading = heading;
    auto viewed = [&](tile_coord c) {
      const rect b = grid.cell_bounds(c);
      return view.turn_vector(world.apply((b.min + b.max) * 0.5f));
    };
    std::sort(cells.begin(), cells.end(), [&](const auto& a, const auto& b) {
      const vec2 p = viewed(a.first), q = viewed(b.first);
      return p.y != q.y ? p.y < q.y : p.x < q.x;
    });
  }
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
    if (near_row && !map.tile_sprite()) {
      view_2d turned;
      turned.heading = heading;
      const rect b = grid.cell_bounds(cell);
      const float near_edge = std::max(turned.turn_vector(world.apply(b.min)).y,
          turned.turn_vector(world.apply(b.max)).y);
      if (near_edge > *near_row + 0.5f)
        continue;
    }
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
  // A one-card tile sprite stands on the bottom edge of all its tiles
  // (spec/56_scene_grid/DESIGN.md 3.5).
  if (map.tile_sprite() && !map.sort_per_tile()) {
    if (const auto b = map.bounds()) {
      const rect lower = grid.cell_bounds({(*b)[0], map.flip_y() ? (*b)[1] : (*b)[3]});
      return map.flip_y() ? lower.min.y : lower.max.y;
    }
  }
  const rect bounds = grid.cell_bounds({cell.x, cell.y + tile_stack_rows(map, cell)});
  return map.flip_y() ? bounds.min.y : bounds.max.y;
}

vec2 tile_floor_point(const tilemap_component& map, tile_coord cell, view_heading heading) {
  const tileset_asset* ts = map.cached_tileset();
  const tile_grid grid = map.grid(loaded(ts) ? ts : nullptr);
  const rect bounds = grid.cell_bounds(cell);
  float x = (bounds.min.x + bounds.max.x) * 0.5f;
  // A one-card tile sprite turns as one billboard about the middle of its
  // floor line (spec/56_scene_grid/DESIGN.md 3.5).
  if (map.tile_sprite() && !map.sort_per_tile()) {
    if (const auto b = map.bounds()) {
      x = (grid.cell_bounds({(*b)[0], (*b)[1]}).min.x + grid.cell_bounds({(*b)[2], (*b)[3]}).max.x) * 0.5f;
      return {x, tile_floor_y(map, cell)};
    }
  }
  if (heading != view_heading::north && loaded(ts)) {
    const tile_def* t = ts->tile(map.get_tile(cell));
    const tile_group* g = t ? ts->group(t->group) : nullptr;
    if (g && g->kind == tile_group_kind::Stamp)
      x += (static_cast<float>(g->size[0]) * 0.5f - 0.5f - static_cast<float>(t->stamp_cell[0])) * grid.cell_size().x;
  }
  return {x, tile_floor_y(map, cell)};
}

vec2 tile_sort_point(const tilemap_component& map, tile_coord cell, view_heading heading) {
  if (heading != view_heading::north && !map.flat_on_ground())
    return map.world_transform().apply(tile_floor_point(map, cell, heading));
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

// ── Wall faces ───────────────────────────────────────────────────────────────

bool volume_drawable(const tilemap_component& map) {
  const tileset_asset* ts = map.cached_tileset();
  const transform2d w = map.draw_transform();
  const bool ok = (!loaded(ts) || ts->definition().grid.orientation == tile_orientation::Orthogonal) &&
      std::abs(w.m01) < 1e-5f && std::abs(w.m10) < 1e-5f && w.m00 > 0.0f && w.m11 > 0.0f;
  if (!ok && map.warn_walls_once())
    log_warning(kLogScene, "tilemap: a map with walls needs an orthogonal grid and an unrotated, unmirrored object");
  return ok;
}

namespace {

std::optional<wall_draw> make_wall(const tilemap_component& map, const tileset_asset& ts, const atlas_asset& atlas,
    tile_coord cell, face_ref at, int32_t value, double time) {
  const tile_def* t = ts.tile(value & kTileIdMask);
  if (!t)
    return std::nullopt;
  const std::string& image = tile_frame_image(*t, atlas, time, map.loop());
  auto entry = atlas.find_image(image);
  if (!entry)
    return std::nullopt;
  const tile_grid grid = map.grid(&ts);
  const rect box = tile_image_rect(grid, ts.definition().grid.tile_size, cell, image_size_px(atlas, *entry));
  const rect bounds = grid.cell_bounds(cell);
  const transform2d world = map.draw_transform();
  const float width = box.max.x - box.min.x;
  wall_draw w;
  w.cell = cell;
  w.at = at;
  w.tile_id = t->id;
  w.image = &image;
  if (w.flat()) {
    const std::array<vec2, 4> corners{world.apply(bounds.min), world.apply({bounds.max.x, bounds.min.y}),
        world.apply(bounds.max), world.apply({bounds.min.x, bounds.max.y})};
    const float level_h = grid.cell_size().y * world.m11;
    w.bottom = w.top = static_cast<float>(at.level) * level_h;
    // A ramp turns its image so the top points uphill (north: unturned).
    int turn = 0;
    if (w.ramp()) {
      const ramp_run run = map.ramp_run_at(cell, at.level).value_or(ramp_run{at.face, at.level});
      turn = at.face == tile_face::ramp_east ? 1 : at.face == tile_face::ramp_south ? 2
          : at.face == tile_face::ramp_west                                         ? 3
                                                                                    : 0;
      w.bottom = run.low() * level_h;
      w.top = run.high() * level_h;
    }
    for (int i = 0; i < 4; ++i) {
      w.ground[static_cast<size_t>(i)] = corners[static_cast<size_t>((i + turn) % 4)];
      w.heights[static_cast<size_t>(i)] = i < 2 ? w.top : w.bottom;
    }
    w.left = w.ground[3];
    w.right = w.ground[2];
    return w;
  }
  const auto [from, to] = tile_face_segment(bounds, at.face);
  const vec2 span = to - from;
  const float length = std::abs(span.x) + std::abs(span.y); // axis aligned
  w.left = world.apply(from);
  w.right = world.apply(from + span * (length > 0.0f ? width / length : 0.0f));
  w.bottom = static_cast<float>(at.level) * grid.cell_size().y * world.m11;
  w.top = w.bottom + (box.max.y - box.min.y) * world.m11;
  return w;
}

} // namespace

face_view face_view_of(const view_2d& view) {
  // Faces turned to a viewer looking north, east, south and west, and the
  // side face on the viewer's left and right.
  constexpr tile_face kFront[] = {tile_face::south, tile_face::west, tile_face::north, tile_face::east};
  constexpr tile_face kLeft[] = {tile_face::west, tile_face::north, tile_face::east, tile_face::south};
  const size_t h = static_cast<size_t>(view.heading);
  face_view out;
  out.heading = view.heading;
  out.eye = view.camera;
  out.near_row = view.near_row;
  out.faces = face_bit(kFront[h]);
  if (view.pitch == view_pitch::top || view.perspective != 0.0f)
    out.faces |= face_bit(tile_face::floor) | kRampFaces;
  if (view.perspective != 0.0f) {
    out.faces |= face_bit(kLeft[h]) | face_bit(kLeft[(h + 2) % 4]);
    out.cull_sides = true;
  }
  return out;
}

std::vector<wall_draw> visible_walls(const tilemap_component& map, const std::vector<tile_coord>& chunks,
    double time_seconds, const face_view& view) {
  std::vector<wall_draw> out;
  const tileset_asset* ts = map.cached_tileset();
  const atlas_asset* atlas = map.cached_atlas();
  if (!map.has_structure() || !loaded(ts) || !loaded(atlas) || !volume_drawable(map))
    return out;
  const double time = map.playback_time().value_or(time_seconds);
  constexpr tile_face kLeft[] = {tile_face::west, tile_face::north, tile_face::east, tile_face::south};
  const tile_face left = kLeft[static_cast<size_t>(view.heading)];
  const tile_face right = kLeft[(static_cast<size_t>(view.heading) + 2) % 4];
  view_2d turned;
  turned.heading = view.heading;
  const float eye_x = turned.turn_vector(view.eye).x;
  for (const face_ref& at : map.faces()) {
    if (!(view.faces & face_bit(at.face)))
      continue;
    // The ground floor is drawn with the tiles (`visible_tiles()`).
    if (at.face == tile_face::floor && at.level == 0)
      continue;
    map.for_each_chunk(
        [&](tile_coord chunk, const int32_t* ids) {
          if (std::find(chunks.begin(), chunks.end(), chunk) == chunks.end())
            return;
          // The left faces of blocks left of the eye point away from it, as
          // do the right faces of blocks right of it.
          if (view.cull_sides && (at.face == left || at.face == right)) {
            const rect r = map.draw_transform().transform_rect(map.grid(ts).chunk_bounds(chunk));
            const vec2 a = turned.turn_vector(r.min), b = turned.turn_vector(r.max);
            if (at.face == left ? std::max(a.x, b.x) <= eye_x : std::min(a.x, b.x) >= eye_x)
              return;
          }
          for (int32_t i = 0; i < kTileChunkCells; ++i) {
            if (!ids[i])
              continue;
            const tile_coord cell{
                chunk.x * kTileChunkSize + i % kTileChunkSize, chunk.y * kTileChunkSize + i / kTileChunkSize};
            auto w = make_wall(map, *ts, *atlas, cell, at, ids[i], time);
            if (!w)
              continue;
            if (view.near_row) {
              const float near_edge = w->flat()
                  ? std::max({turned.turn_vector(w->ground[0]).y, turned.turn_vector(w->ground[1]).y,
                        turned.turn_vector(w->ground[2]).y, turned.turn_vector(w->ground[3]).y})
                  : std::max(turned.turn_vector(w->left).y, turned.turn_vector(w->right).y);
              if (near_edge > *view.near_row + 0.5f)
                continue;
            }
            out.push_back(*w);
          }
        },
        std::nullopt, at);
  }
  return out;
}

std::vector<wall_draw> wall_at(const tilemap_component& map, tile_coord cell, face_ref at, double time_seconds) {
  const tileset_asset* ts = map.cached_tileset();
  const atlas_asset* atlas = map.cached_atlas();
  if (!map.has_structure() || !loaded(ts) || !loaded(atlas))
    return {};
  const int32_t value = map.get_tile(cell, std::nullopt, at);
  auto w = make_wall(map, *ts, *atlas, cell, at, value, map.playback_time().value_or(time_seconds));
  return w ? std::vector<wall_draw>{*w} : std::vector<wall_draw>{};
}

std::vector<wall_draw> wall_preview(const tilemap_component& map, tile_coord cell, face_ref at, int32_t value) {
  const tileset_asset* ts = map.cached_tileset();
  const atlas_asset* atlas = map.cached_atlas();
  if (!loaded(ts) || !loaded(atlas))
    return {};
  auto w = make_wall(map, *ts, *atlas, cell, at, value, 0.0);
  return w ? std::vector<wall_draw>{*w} : std::vector<wall_draw>{};
}

volume_rows volume_rows_of(const tilemap_component& map, view_heading heading, vec2 camera) {
  view_2d view;
  view.heading = heading;
  const transform2d world = map.world_transform();
  const vec2 size = map.grid(map.cached_tileset()).cell_size();
  return {view.turn_vector(world.apply({0.0f, 0.0f})).y, std::abs(view.turn_vector(world.apply_vector(size)).y),
      view.turn_vector(camera).x};
}

void order_walls(const tilemap_component& map, std::vector<wall_draw>& walls, view_heading heading, vec2 camera,
    std::optional<float> side_eye) {
  std::vector<volume_item> items;
  items.reserve(walls.size());
  for (const wall_draw& w : walls)
    items.push_back(wall_volume_item(map, w.cell, w.at, heading));
  std::vector<wall_draw> ordered;
  ordered.reserve(walls.size());
  volume_rows rows = volume_rows_of(map, heading, camera);
  rows.side_eye = side_eye;
  for (size_t i : volume_draw_order(items, rows))
    ordered.push_back(walls[i]);
  walls = std::move(ordered);
}

volume_item wall_volume_item(const tilemap_component& map, tile_coord cell, face_ref at, view_heading heading) {
  const rect bounds = map.grid(map.cached_tileset()).cell_bounds(cell);
  const auto [from, to] = tile_face_segment(bounds, at.face);
  view_2d view;
  view.heading = heading;
  const transform2d world = map.world_transform();
  if (is_floor_like(at.face))
    return {true, false, view.turn_vector(world.apply((bounds.min + bounds.max) * 0.5f)), at.level, true};
  const vec2 a = view.turn_vector(world.apply(from)), b = view.turn_vector(world.apply(to));
  return {true, std::abs(a.y - b.y) > std::abs(a.x - b.x), (a + b) * 0.5f, at.level};
}

std::vector<size_t> volume_draw_order(const std::vector<volume_item>& items, const volume_rows& rows) {
  const float h = rows.height > 0.0f ? rows.height : 1.0f;
  // Row of a side wall: the one it spans. Of anything else: the row it
  // stands in, a point on a line belonging to the farther row.
  auto row_of = [&](const volume_item& v) {
    const float r = (v.point.y - rows.origin) / h;
    return static_cast<int64_t>(v.wall && v.side ? std::floor(r) : std::ceil(r - 1e-3f) - 1.0f);
  };
  // The distinct side walls of each row and side of the camera column.
  std::map<std::pair<int64_t, bool>, std::set<float>> sides;
  auto side_key = [&](const volume_item& v) { return std::pair{row_of(v), v.point.x < rows.camera_x}; };
  auto distance = [&](const volume_item& v) { return std::abs(v.point.x - rows.camera_x); };
  for (const volume_item& v : items)
    if (v.wall && v.side)
      sides[side_key(v)].insert(distance(v));

  struct key {
    int64_t row;
    int phase;
    int64_t interval;
    float near, x;
  };
  std::vector<key> keys;
  keys.reserve(items.size());
  for (const volume_item& v : items) {
    key k{row_of(v), v.wall && !v.side ? 1 : 0, 0, 0.0f, 0.0f};
    if (v.top && v.level == 0 && !rows.side_eye) {
      // A ramp on the ground (the only top face of level 0) is ground too:
      // before everything standing on it.
      k.row = std::numeric_limits<int64_t>::min();
    } else if (v.top && rows.side_eye) {
      k.phase = -1;
      k.near = -std::abs(static_cast<float>(v.level) - *rows.side_eye);
      k.x = -distance(v);
    } else if (k.phase == 1) {
      // A top face covers the walls under it, not those standing on it.
      k.near = static_cast<float>(v.level) - (v.top ? 0.5f : 0.0f);
      k.x = -distance(v);
    } else {
      // Interval 0 is the camera's; the wall of rank n stands between the
      // intervals n + 1 and n.
      int64_t rank = 0;
      if (const auto it = sides.find(side_key(v)); it != sides.end())
        rank = std::distance(it->second.begin(), it->second.lower_bound(distance(v)));
      k.interval = v.wall ? -(2 * rank + 1) : -2 * rank;
      k.near = v.wall ? static_cast<float>(v.level) : v.point.y;
      k.x = v.point.x;
    }
    keys.push_back(k);
  }
  std::vector<size_t> order(items.size());
  std::iota(order.begin(), order.end(), size_t{0});
  std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
    const key& p = keys[a];
    const key& q = keys[b];
    return std::tie(p.row, p.phase, p.interval, p.near, p.x) < std::tie(q.row, q.phase, q.interval, q.near, q.x);
  });
  return order;
}

} // namespace bdg::genie
