// MIT License © 2026 Binary Dice Games
/// @file tilemap_draw.cpp
#include "src/scene/tilemap_draw.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/logging/genie_log.hpp"
#include "src/scene/block_order.hpp"
#include "src/scene/building_index.hpp"
#include "src/scene/cull_volumes.hpp"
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
#include <queue>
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

bool sorts_per_tile(object& obj) {
  auto* map = obj.component_as<tilemap_component>();
  return map && map->sort_per_tile();
}

/// @brief What each tile id of a map draws at one time, looked up once per
///        id: many cells of a large map share a few ids.
class tile_images {
 public:
  struct entry {
    const tile_def* tile = nullptr;
    int32_t image = -1; ///< Negative: nothing to draw.
    vec2 size_px{};
  };

  tile_images(const tileset_asset& ts, const atlas_asset& atlas, double time, bool loop)
      : ts_(ts), atlas_(atlas), time_(time), loop_(loop) {}

  const entry& operator()(int32_t id) {
    auto [it, inserted] = by_id_.try_emplace(id);
    if (inserted) {
      entry& e = it->second;
      e.tile = ts_.tile(id);
      if (e.tile) {
        e.image = ts_.image_at(*e.tile, atlas_, time_, loop_);
        if (e.image >= 0)
          // A diamond is fitted to its cell, whatever its size in pixels.
          e.size_px = atlas_.image(e.image).diamond ? ts_.definition().grid.tile_size : atlas_.image(e.image).pixel_size;
      }
    }
    return it->second;
  }

 private:
  const tileset_asset& ts_;
  const atlas_asset& atlas_;
  double time_;
  bool loop_;
  std::unordered_map<int32_t, entry> by_id_;
};

/// @brief @p chunks sorted by (x, y), the order of the chunk index, without
///        repeats.
std::vector<tile_coord> distinct_chunks(const std::vector<tile_coord>& chunks) {
  std::vector<tile_coord> out = chunks;
  std::sort(out.begin(), out.end(), [](tile_coord a, tile_coord b) { return a.x != b.x ? a.x < b.x : a.y < b.y; });
  out.erase(std::unique(out.begin(), out.end(), [](tile_coord a, tile_coord b) { return a.x == b.x && a.y == b.y; }),
      out.end());
  return out;
}

/// @brief Whether the floor above a cell is drawn on the block @p id fills it
///        with (`block_shape::takes_top_tile()`).
bool on_block(int32_t id) {
  const block_ref b = unpack_block(id);
  return !b.thin() && b.shape != ramp_shape_id() && shape_of(b).takes_top_tile();
}

/// @brief Whether every ground point of world rect @p r is in front of
///        @p near_row as seen looking @p heading (`view_2d::near_row`): then
///        none of the cells inside it is drawn.
bool wholly_in_front(const rect& r, view_heading heading, std::optional<float> near_row) {
  if (!near_row)
    return false;
  view_2d turned;
  turned.heading = heading;
  // A turn swaps and negates axes: the corners min and max hold the extremes.
  return std::min(turned.turn_vector(r.min).y, turned.turn_vector(r.max).y) > *near_row + 0.5f;
}

} // namespace

int32_t tilemap_rise_levels(const tilemap_component& map) {
  if (!map.has_structure())
    return 0;
  int32_t levels = 0;
  for (const face_ref& f : map.faces())
    levels = std::max(levels, f.face == tile_face::floor ? std::abs(f.level) : std::abs(f.level) + 1);
  for (const int32_t level : map.block_levels())
    levels = std::max(levels, std::abs(level) + 1);
  return std::max(levels, map.buildings().rise_levels());
}

bool holds_solids(const tilemap_component& map) {
  return !map.block_levels().empty() || !map.buildings().empty();
}

rect tilemap_chunk_world_rect(const tilemap_component& map, tile_coord chunk) {
  return tilemap_chunk_world_rect(map, chunk, tilemap_rise_levels(map));
}

rect tilemap_chunk_world_rect(const tilemap_component& map, tile_coord chunk, int32_t levels) {
  const tile_grid grid = map.grid(map.cached_tileset());
  rect local = grid.chunk_bounds(chunk);
  if (const building_index::chunk_part* part = map.buildings().in_chunk(chunk)) {
    const vec2 end = grid.cell_bounds(part->last).max; // of those that reach past the chunk
    local.max = {std::max(local.max.x, end.x), std::max(local.max.y, end.y)};
  }
  const auto oh = map.overhang();
  local.min.x -= oh[0];
  local.min.y -= oh[1];
  local.max.x += oh[2];
  local.max.y += oh[3];
  if (levels > 0) {
    // Walls rise above their cells, in whichever direction the view calls up.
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
    stamp = mix(stamp, std::hash<std::string>{}(map.active_page()));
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
      if (!map.buildings(ts).empty()) {
        const float margin = ts->building_margin(*atlas) * std::max(cell.x, cell.y);
        for (float& side : oh)
          side = std::max(side, margin);
        stamp = mix(stamp, float_bits(margin));
      }
    }
    if (map.update_geometry(stamp, oh))
      lyr.mark_dirty(obj);
  });
}

namespace {
/// visible_walls(); with @p refs_only a block has no slots and no hidden sides,
/// for callers that only want its cell.
std::vector<wall_draw> find_walls(
    const tilemap_component& map,
    const std::vector<tile_coord>& chunks,
    double time_seconds,
    const face_view& view,
    bool refs_only);
} // namespace

void expand_tilemap_cells(
    layer& lyr, std::vector<mesh_cell_ref>& cells, const rect& visible_world, tilemap_visibility& visibility,
    const face_view& faces, const cull_volume_set* volumes) {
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
      auto* map = obj->component_as<tilemap_component>();
      if (!map || !map->sort_per_tile())
        continue;
      face_view view = faces;
      if (view.screen && view.screen->level_height > 0.0f)
        view.screen->lift += placed_height(*obj);
      std::optional<map_cull> cull;
      if (volumes && !volumes->empty())
        view.cull = &cull.emplace(volumes->for_map(*map));
      for (const tile_draw& t : visible_tiles(*map, chunks, visible_world, 0.0, view))
        out.push_back({obj, kTilemapTileCell, static_cast<int16_t>(t.cell.x), static_cast<int16_t>(t.cell.y)});
      for (const wall_draw& w : find_walls(*map, chunks, 0.0, view, true))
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
  r.min.x = bounds.min.x;
  r.max.x = r.min.x + w;
  return r;
}

std::string tile_frame_image(const tile_def& tile, const atlas_asset& atlas, double time_seconds, bool loop) {
  if (!tile.animation.empty()) {
    const auto& frames = atlas.animation_frames(tile.animation);
    if (!frames.empty())
      return frames[static_cast<size_t>(tile_frame_at(tile, static_cast<int32_t>(frames.size()), time_seconds, loop))];
  }
  return tile.image;
}

std::vector<tile_draw> visible_tiles(const tilemap_component& map, const std::vector<tile_coord>& chunks,
    const rect& visible_world, double time_seconds, view_heading heading, std::optional<float> near_row) {
  face_view view;
  view.heading = heading;
  view.near_row = near_row;
  return visible_tiles(map, chunks, visible_world, time_seconds, view);
}

std::vector<tile_draw> visible_tiles(const tilemap_component& map, const std::vector<tile_coord>& chunks,
    const rect& visible_world, double time_seconds, const face_view& view) {
  std::vector<tile_draw> out;
  const tileset_asset* ts = map.cached_tileset();
  const atlas_asset* atlas = map.cached_atlas();
  if (!loaded(ts) || !loaded(atlas) || (map.has_structure() && !volume_drawable(map)))
    return out;
  // A map's cells are the ground: seen edge on (a side view without
  // perspective) they show nothing (spec/55_side_view/DESIGN.md 3.2). A tile
  // sprite's are upright art.
  const bool ground = !map.tile_sprite();
  if (ground && !(view.faces & face_bit(tile_face::floor)))
    return out;
  if (time_seconds > 0.0)
    map.set_drawn_time(time_seconds);
  const double time = map.tile_time(time_seconds);
  const tile_grid grid = map.grid(ts);
  const vec2 tile_size = ts->definition().grid.tile_size;
  const transform2d world = map.draw_transform();
  const std::optional<float> near_row = ground ? view.near_row : std::nullopt;
  const tilemap_component::page_ref page = map.shown_page(view.heading);
  view_2d turned;
  turned.heading = view.heading;
  const auto oh = map.overhang();

  struct cell_entry {
    tile_coord cell;
    int32_t id;
    bool test; ///< Its chunk reaches outside `visible_world`.
    vec2 key;  ///< Turned views: the cell centre as seen.
  };
  std::vector<cell_entry> cells;
  for (tile_coord chunk : distinct_chunks(chunks)) {
    const int32_t* ids = map.chunk_tiles(chunk, {}, page);
    if (!ids)
      continue;
    // The top slot of blocks one level down.
    const int32_t* under = ground ? map.chunk_tiles(chunk, {tile_face::block, -1}, page) : nullptr;
    const rect bounds = grid.chunk_bounds(chunk);
    if (wholly_in_front(world.transform_rect(bounds), view.heading, near_row))
      continue;
    const std::optional<float> chunk_alpha = view.cull ? view.cull->alpha_over(chunk, {}) : 1.0f;
    if (chunk_alpha && *chunk_alpha <= 0.0f)
      continue;
    // A chunk inside the view, images and all, needs no test per tile.
    const rect reach = world.transform_rect(
        rect{{bounds.min.x - oh[0], bounds.min.y - oh[1]}, {bounds.max.x + oh[2], bounds.max.y + oh[3]}});
    const bool test = !(reach.min.x >= visible_world.min.x && reach.min.y >= visible_world.min.y &&
        reach.max.x <= visible_world.max.x && reach.max.y <= visible_world.max.y);
    for (int32_t i = 0; i < kTileChunkCells; ++i) {
      if (!ids[i] || (under && on_block(under[i])))
        continue;
      const tile_coord cell{chunk.x * kTileChunkSize + i % kTileChunkSize, chunk.y * kTileChunkSize + i / kTileChunkSize};
      if (!chunk_alpha && view.cull->alpha(cell, {}) <= 0.0f)
        continue;
      cells.push_back({cell, ids[i], test, {}});
    }
  }
  if (view.heading == view_heading::north) {
    std::sort(cells.begin(), cells.end(), [&](const auto& a, const auto& b) { return grid.render_before(a.cell, b.cell); });
  } else {
    // Back to front, then left to right, as the turned view sees the cells.
    for (cell_entry& c : cells) {
      const rect b = grid.cell_bounds(c.cell);
      c.key = turned.turn_vector(world.apply((b.min + b.max) * 0.5f));
    }
    std::sort(cells.begin(), cells.end(),
        [](const auto& a, const auto& b) { return a.key.y != b.key.y ? a.key.y < b.key.y : a.key.x < b.key.x; });
  }
  // Mirrored upside down, the rows nearer the viewer are the first ones.
  if (map.flip_y())
    std::reverse(cells.begin(), cells.end());
  tile_images images(*ts, *atlas, time, map.loop());
  out.reserve(cells.size());
  for (const cell_entry& c : cells) {
    const tile_images::entry& e = images(c.id);
    if (e.image < 0)
      continue;
    rect local = tile_image_rect(grid, tile_size, c.cell, e.size_px);
    if (c.test && !world.transform_rect(local).intersects(visible_world))
      continue;
    if (near_row) {
      const rect b = grid.cell_bounds(c.cell);
      const float near_edge = std::max(turned.turn_vector(world.apply(b.min)).y, turned.turn_vector(world.apply(b.max)).y);
      if (near_edge > *near_row + 0.5f)
        continue;
    }
    out.push_back({c.cell, c.id, e.image, local});
  }
  return out;
}

std::vector<tile_draw> tile_at(
    const tilemap_component& map, tile_coord cell, double time_seconds, view_heading heading) {
  return tiles_at(map, {cell}, time_seconds, heading);
}

std::vector<tile_draw> tiles_at(const tilemap_component& map, const std::vector<tile_coord>& cells,
    double time_seconds, view_heading heading) {
  std::vector<tile_draw> out;
  const tileset_asset* ts = map.cached_tileset();
  const atlas_asset* atlas = map.cached_atlas();
  if (!loaded(ts) || !loaded(atlas))
    return out;
  if (time_seconds > 0.0)
    map.set_drawn_time(time_seconds);
  tile_images images(*ts, *atlas, map.tile_time(time_seconds), map.loop());
  const tile_grid grid = map.grid(ts);
  const vec2 tile_size = ts->definition().grid.tile_size;
  const tilemap_component::page_ref page = map.shown_page(heading);
  out.reserve(cells.size());
  for (tile_coord cell : cells) {
    const tile_images::entry& e = images(map.get_tile(cell, page));
    if (e.image >= 0)
      out.push_back({cell, e.tile->id, e.image, tile_image_rect(grid, tile_size, cell, e.size_px)});
  }
  return out;
}

int tile_stack_rows(const tilemap_component& map, tile_coord cell, const tilemap_component::page_ref& page) {
  const tileset_asset* ts = map.cached_tileset();
  return loaded(ts) ? tile_stack_rows(map, ts, cell, page) : 0;
}

int tile_stack_rows(const tilemap_component& map, const tileset_asset* ts, tile_coord cell,
    const tilemap_component::page_ref& page) {
  if (!ts || map.flip_y())
    return 0;
  const tile_def* t = ts->tile(map.get_tile(cell, page));
  const tile_group* g = t ? ts->group(t->group) : nullptr;
  if (!g || g->kind != tile_group_kind::Stamp)
    return 0;
  int rows = 0;
  for (;;) {
    const tile_def* below = ts->tile(map.get_tile({cell.x, cell.y + rows + 1}, page));
    if (!below || below->group != t->group || below->stamp_cell[0] != t->stamp_cell[0] ||
        below->stamp_cell[1] != t->stamp_cell[1] + rows + 1)
      return rows;
    ++rows;
  }
}

float tile_floor_y(const tilemap_component& map, tile_coord cell, const tilemap_component::page_ref& page) {
  const tileset_asset* ts = map.cached_tileset();
  const tile_grid grid = map.grid(loaded(ts) ? ts : nullptr);
  // A one-card tile sprite stands on the bottom edge of all its tiles
  // (spec/56_scene_grid/DESIGN.md 3.5).
  if (map.tile_sprite() && !map.sort_per_tile()) {
    if (const auto b = map.bounds(page)) {
      const rect lower = grid.cell_bounds({(*b)[0], map.flip_y() ? (*b)[1] : (*b)[3]});
      return map.flip_y() ? lower.min.y : lower.max.y;
    }
  }
  const rect bounds = grid.cell_bounds({cell.x, cell.y + tile_stack_rows(map, cell, page)});
  return map.flip_y() ? bounds.min.y : bounds.max.y;
}

vec2 tile_floor_point(const tilemap_component& map, tile_coord cell, view_heading heading) {
  const tileset_asset* ts = map.cached_tileset();
  const tile_grid grid = map.grid(loaded(ts) ? ts : nullptr);
  const rect bounds = grid.cell_bounds(cell);
  const tilemap_component::page_ref page = map.shown_page(heading);
  float x = (bounds.min.x + bounds.max.x) * 0.5f;
  // A one-card tile sprite turns as one billboard about the middle of its
  // floor line (spec/56_scene_grid/DESIGN.md 3.5).
  if (map.tile_sprite() && !map.sort_per_tile()) {
    if (const auto b = map.bounds(page)) {
      x = (grid.cell_bounds({(*b)[0], (*b)[1]}).min.x + grid.cell_bounds({(*b)[2], (*b)[3]}).max.x) * 0.5f;
      return {x, tile_floor_y(map, cell, page)};
    }
  }
  if (heading != view_heading::north && loaded(ts)) {
    const tile_def* t = ts->tile(map.get_tile(cell, page));
    const tile_group* g = t ? ts->group(t->group) : nullptr;
    if (g && g->kind == tile_group_kind::Stamp)
      x += (static_cast<float>(g->size[0]) * 0.5f - 0.5f - static_cast<float>(t->stamp_cell[0])) * grid.cell_size().x;
  }
  return {x, tile_floor_y(map, cell, page)};
}

tilemap_places::tilemap_places(const tilemap_component& map, view_heading heading, const tilemap_component* frame)
    : map_(map),
      heading_(heading),
      tileset_(loaded(map.cached_tileset()) ? map.cached_tileset() : nullptr),
      grid_(map.grid(tileset_)),
      world_(map.world_transform()),
      offsets_(tileset_ && tileset_->property_def("sort_offset")),
      page_(map.shown_page(heading)),
      blocks_(holds_solids(map)),
      base_(map.owner() ? placed_height(*map.owner()) : 0.0f),
      tiles_(map) {
  if (!frame || frame == &map)
    return;
  frame_ = other_frame{inverse_transform(frame->world_transform()), frame->grid(frame->cached_tileset()),
      frame->owner() ? placed_height(*frame->owner()) : 0.0f};
  blocks_ = blocks_ || holds_solids(*frame);
}

vec2 tilemap_places::sort_point(tile_coord cell) const {
  if (heading_ != view_heading::north && !map_.flat_on_ground())
    return world_.apply(tile_floor_point(map_, cell, heading_));
  const rect bounds = grid_.cell_bounds(cell);
  // The visual bottom edge: the local top one when mirrored upside down.
  vec2 local{(bounds.min.x + bounds.max.x) * 0.5f, map_.flip_y() ? bounds.min.y : bounds.max.y};
  if (offsets_) {
    const int32_t id = map_.get_tile(cell, page_);
    auto [it, inserted] = offset_by_id_.try_emplace(id, vec2{0.0f, 0.0f});
    if (inserted) {
      auto v = tileset_->property(id, "sort_offset");
      if (v && std::holds_alternative<std::vector<float>>(*v)) {
        const auto& o = std::get<std::vector<float>>(*v);
        if (o.size() == 2)
          it->second = {o[0], (map_.flip_y() ? -1.0f : 1.0f) * o[1]};
      }
    }
    local = local + it->second;
  }
  return world_.apply(local);
}

volume_item tilemap_places::wall_item(tile_coord cell, face_ref at) const {
  volume_item item = own_wall_item(cell, at);
  if (frame_) {
    const rect bounds = grid_.cell_bounds(cell);
    item.cell = frame_->grid.local_to_cell(frame_->to_local.apply(world_.apply((bounds.min + bounds.max) * 0.5f)));
    const float unit = grid_.cell_size().y * std::abs(world_.m11);
    if (unit > 0.0f)
      item.level += static_cast<int32_t>(std::lround((base_ - frame_->base) / unit));
  }
  return item;
}

volume_item tilemap_places::own_wall_item(tile_coord cell, face_ref at) const {
  const rect bounds = grid_.cell_bounds(cell);
  const auto [from, to] = tile_face_segment(bounds, at.face);
  view_2d view;
  view.heading = heading_;
  const float z = base_ + static_cast<float>(at.level) * grid_.cell_size().y * world_.m11;
  if (is_building(at.face)) {
    volume_item item{true, false, {}, at.level, false, z};
    item.cell = cell;
    const placed_building* b = map_.buildings().at(cell, at.level);
    item.shape = b ? &building_shape(b->size[0], b->size[1], b->size[2]) : &building_shape(1, 1, 1);
    const vec2 end = grid_.cell_bounds({cell.x + item.shape->cells[0] - 1, cell.y + item.shape->cells[1] - 1}).max;
    item.point = view.turn_vector(world_.apply((bounds.min + end) * 0.5f));
    return item;
  }
  if (at.face == tile_face::block) {
    const block_ref b = tiles_.block(cell, at.level);
    volume_item item{true, false, view.turn_vector(world_.apply((bounds.min + bounds.max) * 0.5f)), at.level, false, z};
    item.cell = cell;
    item.shape = &shape_seen(shape_of(b), heading_);
    if (b.shape == ramp_shape_id())
      if (const auto run = map_.ramp_run_at(cell, at.level)) {
        item.low = run->low() - static_cast<float>(at.level);
        item.high = run->high() - static_cast<float>(at.level);
      }
    return item;
  }
  if (is_floor_like(at.face)) {
    volume_item item{true, false, view.turn_vector(world_.apply((bounds.min + bounds.max) * 0.5f)), at.level, true, z};
    if (is_ramp(at.face)) {
      const ramp_run run = map_.ramp_run_at(cell, at.level).value_or(ramp_run{at.face, at.level});
      const float high = run.high();
      item.rise = (high - static_cast<float>(at.level)) * grid_.cell_size().y * world_.m11;
      if (blocks_) { // what the cell is filled with only matters among blocks
        item.shape = &shape_of({ramp_shape_id(), ramp_turns_of(at.face)});
        item.high = high - static_cast<float>(at.level);
        item.low = run.low() - static_cast<float>(at.level);
      }
    }
    item.cell = cell;
    return item;
  }
  const vec2 a = world_.apply(from), b = world_.apply(to);
  // Which way it runs along the grid, seen from the quarter view.
  const vec2 run = view.quarter_turn(b - a);
  volume_item item{true, std::abs(run.y) > std::abs(run.x), view.turn_vector((a + b) * 0.5f), at.level, false, z};
  item.cell = cell;
  if (blocks_)
    item.shape = &thin_wall_panel(
        static_cast<uint8_t>(tiles_.thin_wall_sides(cell, at.level) | block_side_bit(at.face)), at.face);
  return item;
}

// ── Wall faces ───────────────────────────────────────────────────────────────

bool volume_drawable(const tilemap_component& map) {
  const transform2d w = map.draw_transform();
  const bool ok = std::abs(w.m01) < 1e-5f && std::abs(w.m10) < 1e-5f && w.m00 > 0.0f && w.m11 > 0.0f;
  if (!ok && map.warn_walls_once())
    log_warning(kLogScene, "tilemap: a map with walls needs an unrotated, unmirrored object");
  return ok;
}

namespace {

/// @brief A map's geometry, resolved once for all the faces of one call.
struct wall_frame {
  tile_grid grid;
  transform2d world; ///< `draw_transform()`.
  vec2 tile_size;
};

wall_frame wall_frame_of(const tilemap_component& map, const tileset_asset& ts) {
  return {map.grid(&ts), map.draw_transform(), ts.definition().grid.tile_size};
}

std::optional<wall_draw> make_wall(
    const tilemap_component& map, const wall_frame& frame, const tile_images::entry& image, tile_coord cell, face_ref at) {
  if (image.image < 0)
    return std::nullopt;
  const tile_grid& grid = frame.grid;
  const rect box = tile_image_rect(grid, frame.tile_size, cell, image.size_px);
  const rect bounds = grid.cell_bounds(cell);
  const transform2d& world = frame.world;
  const float width = box.max.x - box.min.x;
  wall_draw w;
  w.cell = cell;
  w.at = at;
  w.tile_id = image.tile->id;
  w.image = image.image;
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

std::optional<wall_draw> make_wall(const tilemap_component& map, const tileset_asset& ts, const atlas_asset& atlas,
    tile_coord cell, face_ref at, int32_t value, double time) {
  tile_images images(ts, atlas, time, map.loop());
  return make_wall(map, wall_frame_of(map, ts), images(value & kTileIdMask), cell, at);
}

/// @brief What the blocks of one call are built from: `images` is null for a
///        map with no tileset, whose blocks only have colors.
struct block_frame {
  const tilemap_component& map;
  const wall_frame& frame;
  tile_images* images;
  double time = 0.0; ///< Of the map.
  tile_reader tiles{map};

  int32_t image(tile_coord cell, face_ref at) const {
    const int32_t id = images ? tiles(cell, at) & kTileIdMask : 0;
    return id ? (*images)(id).image : -1;
  }

  wall_draw place(tile_coord cell, face_ref at, const block_shape& shape, uint8_t color) const {
    wall_draw w;
    w.cell = cell;
    w.at = at;
    w.shape = &shape;
    w.color = color;
    const rect bounds = frame.grid.cell_bounds(cell);
    w.origin = frame.world.apply(bounds.min);
    w.size = frame.world.apply(bounds.max) - w.origin;
    w.unit = frame.grid.cell_size().y * frame.world.m11;
    w.bottom = (static_cast<float>(at.level) + shape.bottom) * w.unit;
    w.top = (static_cast<float>(at.level) + shape.top) * w.unit;
    w.left = w.origin + vec2{0.0f, w.size.y};
    w.right = w.origin + w.size;
    return w;
  }

  wall_draw building(const placed_building& b) const {
    wall_draw w = place(b.at, b.face(), building_shape(b.size[0], b.size[1], b.size[2]), 1);
    w.building = &b;
    w.time = time;
    return w;
  }

  /// Whether a colored block fills side @p side (`covers` bits) of its cell.
  bool covers(tile_coord cell, int32_t level, uint8_t side) const {
    const block_ref b = tiles.block(cell, level);
    return b.color && !b.thin() && b.shape != ramp_shape_id() && (shape_of(b).covers & side);
  }

  wall_draw block(tile_coord cell, int32_t level, const block_ref& b) const {
    wall_draw w = place(cell, {tile_face::block, level}, shape_of(b), b.color);
    for (tile_face side : {tile_face::south, tile_face::west, tile_face::north, tile_face::east}) {
      w.slots[static_cast<size_t>(side)] = image(cell, {side, level});
      const tile_coord step = ramp_rise_step(ramp_toward(side));
      if (covers({cell.x + step.x, cell.y + step.y}, level, block_side_bit(opposite_side(side))))
        w.hidden |= block_side_bit(side);
    }
    if (covers({cell.x, cell.y}, level + 1, kCoversBottom))
      w.hidden |= kCoversTop;
    if (covers({cell.x, cell.y}, level - 1, kCoversTop))
      w.hidden |= kCoversBottom;
    if (b.shape == ramp_shape_id()) {
      const ramp_run run = map.ramp_run_at(cell, level).value_or(ramp_run{ramp_face_of(b.turns), level});
      w.low = run.low() - static_cast<float>(level);
      w.high = run.high() - static_cast<float>(level);
      w.top = w.bottom + w.high * w.unit;
      w.slots[0] = image(cell, {ramp_face_of(b.turns), level});
      return w;
    }
    if (w.shape->takes_top_tile())
      w.slots[0] = image(cell, {tile_face::floor, level + 1});
    else if ((w.shape->covers & kCoversTop) && image(cell, {tile_face::floor, level + 1}) >= 0)
      w.hidden |= kCoversTop; // that floor is drawn there, as over any cell
    return w;
  }

  /// The thin wall on @p side of a cell with walls on @p sides.
  wall_draw panel(tile_coord cell, face_ref at, uint8_t sides, uint8_t color) const {
    wall_draw w = place(cell, at, thin_wall_panel(sides, at.face), color);
    w.slots[static_cast<size_t>(at.face)] = image(cell, at);
    if (!color)
      return w;
    // Ends against a wall in line with it do not show.
    for (tile_face end : {tile_face::south, tile_face::west, tile_face::north, tile_face::east}) {
      const tile_coord step = ramp_rise_step(ramp_toward(end));
      const tile_coord next{cell.x + step.x, cell.y + step.y};
      if (end != at.face && end != opposite_side(at.face) && tiles.block(next, at.level).color &&
          (tiles.thin_wall_sides(next, at.level) & block_side_bit(at.face)))
        w.hidden |= block_side_bit(end);
    }
    return w;
  }
};

/// @brief The view's side faces: on the eye's left, then its right.
std::pair<tile_face, tile_face> side_faces(view_heading heading) {
  constexpr tile_face kLeft[] = {tile_face::west, tile_face::north, tile_face::east, tile_face::south};
  const size_t h = static_cast<size_t>(quarter_heading(heading));
  return {kLeft[h], kLeft[(h + 2) % 4]};
}

/// @brief Whether @p w is drawn wholly outside `face_view::screen`. Never for a
///        building, whose picture may reach past its box.
bool off_screen(const wall_draw& w, const face_view& view) {
  if (!view.screen || w.building)
    return false;
  const view_2d draw = view.screen->facing_north();
  std::array<vec2, 4> ground{w.left, w.right, w.left, w.right};
  if (w.shape)
    ground = {w.origin, w.origin + vec2{w.size.x, 0.0f}, w.origin + w.size, w.origin + vec2{0.0f, w.size.y}};
  else if (w.flat())
    ground = w.ground;
  bool left = true, right = true, above = true, below = true;
  for (const vec2 p : ground) {
    const vec2 at = view.screen->turn(p);
    for (const float height : {w.bottom, w.top}) {
      const vec2 clip = draw.to_clip_raised(at, {at.x, at.y - height});
      left = left && clip.x < -1.0f;
      right = right && clip.x > 1.0f;
      above = above && clip.y < -1.0f;
      below = below && clip.y > 1.0f;
    }
  }
  return left || right || above || below;
}

/// @brief Whether built face @p w is turned away from the eye (a side face
///        under perspective) or reaches in front of `near_row`.
bool face_hidden(const wall_draw& w, const face_view& view, const view_2d& turned, float eye_x) {
  if (w.shape) {
    if (!view.near_row)
      return false;
    float near_edge = -std::numeric_limits<float>::max();
    for (const vec2 p : w.shape->foot)
      near_edge = std::max(near_edge, turned.turn_vector(w.origin + vec2{p.x * w.size.x, p.y * w.size.y}).y);
    return near_edge > *view.near_row + 0.5f;
  }
  if (view.cull_sides) {
    const auto [left, right] = side_faces(view.heading);
    if (w.at.face == left || w.at.face == right) {
      const float x = turned.turn_vector(w.left).x;
      if (w.at.face == left ? x <= eye_x : x >= eye_x)
        return true;
    }
  }
  if (view.near_row) {
    const float near_edge = w.flat()
        ? std::max({turned.turn_vector(w.ground[0]).y, turned.turn_vector(w.ground[1]).y,
              turned.turn_vector(w.ground[2]).y, turned.turn_vector(w.ground[3]).y})
        : std::max(turned.turn_vector(w.left).y, turned.turn_vector(w.right).y);
    if (near_edge > *view.near_row + 0.5f)
      return true;
  }
  return false;
}

} // namespace

face_view face_view_of(const view_2d& view) {
  // Faces turned to a viewer looking north, east, south and west, and the
  // side face on the viewer's left and right.
  constexpr tile_face kFront[] = {tile_face::south, tile_face::west, tile_face::north, tile_face::east};
  constexpr tile_face kLeft[] = {tile_face::west, tile_face::north, tile_face::east, tile_face::south};
  const size_t h = static_cast<size_t>(quarter_heading(view.heading));
  face_view out;
  out.heading = view.heading;
  out.eye = view.camera;
  out.near_row = view.near_row;
  out.undersides = view.pitch == view_pitch::side && view.perspective != 0.0f;
  out.faces = static_cast<face_set>(face_bit(kFront[h]) | face_bit(tile_face::block));
  if (view.pitch != view_pitch::side || view.perspective != 0.0f)
    out.faces |= face_bit(tile_face::floor) | kRampFaces;
  if (is_diagonal(view.heading)) {
    // Looking along the diagonal the viewer's right front face shows too.
    // Perspective can show the others near the screen's edges; the drawn
    // quad's winding tells (`cull_sides` judges by columns of a quarter view).
    out.faces |= face_bit(kFront[(h + 3) % 4]);
    if (view.perspective != 0.0f)
      out.faces = kAllFaces;
  } else if (view.perspective != 0.0f) {
    out.faces |= face_bit(kLeft[h]) | face_bit(kLeft[(h + 2) % 4]);
    out.cull_sides = true;
  }
  return out;
}

uint8_t cell_sides_seen(const face_view& view, const wall_draw& w) {
  uint8_t seen = 0;
  for (tile_face side : {tile_face::south, tile_face::west, tile_face::north, tile_face::east})
    if (view.faces & face_bit(side))
      seen |= block_side_bit(side);
  // Perspective from the side also looks up at what is above the eye.
  if (view.faces & face_bit(tile_face::floor))
    seen |= view.undersides ? kCoversTop | kCoversBottom : kCoversTop;
  if (view.cull_sides) {
    view_2d turned;
    turned.heading = view.heading;
    const float eye = turned.turn_vector(view.eye).x;
    const vec2 size{w.size.x * static_cast<float>(w.shape ? w.shape->cells[0] : 1),
        w.size.y * static_cast<float>(w.shape ? w.shape->cells[1] : 1)};
    const float a = turned.turn_vector(w.origin).x, b = turned.turn_vector(w.origin + size).x;
    const auto [left, right] = side_faces(view.heading);
    if (std::max(a, b) <= eye)
      seen = static_cast<uint8_t>(seen & ~block_side_bit(left));
    if (std::min(a, b) >= eye)
      seen = static_cast<uint8_t>(seen & ~block_side_bit(right));
  }
  return seen;
}

namespace {

/// @brief Whether a tile on @p face is drawn by block @p id: that of its own
///        level, or for a floor that of the level below.
bool slot_of_block(tile_face face, int32_t id) {
  const block_ref b = unpack_block(id);
  if (face == tile_face::floor)
    return on_block(id);
  if (is_ramp(face))
    return b.shape == ramp_shape_id() && ramp_face_of(b.turns) == face;
  return !b.thin() || b.color != 0;
}

} // namespace

namespace {
std::vector<wall_draw> find_walls(
    const tilemap_component& map,
    const std::vector<tile_coord>& chunks,
    double time_seconds,
    const face_view& view,
    bool refs_only) {
  std::vector<wall_draw> out;
  const tileset_asset* ts = map.cached_tileset();
  const atlas_asset* atlas = map.cached_atlas();
  const std::vector<int32_t> block_levels = map.block_levels();
  const bool tiles = loaded(ts) && loaded(atlas);
  const building_index& buildings = map.buildings();
  if (!map.has_structure() || !(tiles || !block_levels.empty() || !buildings.empty() || view.solid) ||
      !volume_drawable(map))
    return out;
  const bool solids = !block_levels.empty() || view.solid;
  // Only the surfaces the view can show are visited: the others' chunk keys
  // are never looked up (spec/55_side_view/DESIGN.md 3.2). The ground floor
  // is drawn with the tiles (`visible_tiles()`).
  std::vector<face_ref> shown;
  for (const face_ref& at : map.faces())
    if (tiles && (view.faces & face_bit(at.face)) && !(at.face == tile_face::floor && at.level == 0))
      shown.push_back(at);
  if (shown.empty() && !solids && buildings.empty())
    return out;
  const double time = map.tile_time(time_seconds);
  const wall_frame frame = tiles ? wall_frame_of(map, *ts) : wall_frame{map.grid(nullptr), map.draw_transform(), {}};
  std::optional<tile_images> images;
  if (tiles)
    images.emplace(*ts, *atlas, time, map.loop());
  const block_frame blocks{map, frame, images ? &*images : nullptr, time};
  const auto [left, right] = side_faces(view.heading);
  view_2d turned;
  turned.heading = view.heading;
  const float eye_x = turned.turn_vector(view.eye).x;

  struct chunk_entry {
    tile_coord chunk;
    float min_x, max_x; ///< Turned x extent of its cells.
  };
  std::vector<chunk_entry> visit;
  for (tile_coord chunk : distinct_chunks(chunks)) {
    const rect r = frame.world.transform_rect(frame.grid.chunk_bounds(chunk));
    // Faces are judged by their ground points, which lie in their cells.
    if (wholly_in_front(r, view.heading, view.near_row))
      continue;
    const vec2 a = turned.turn_vector(r.min), b = turned.turn_vector(r.max);
    visit.push_back({chunk, std::min(a.x, b.x), std::max(a.x, b.x)});
  }
  for (const face_ref& at : shown) {
    const bool side = view.cull_sides && (at.face == left || at.face == right);
    for (const chunk_entry& c : visit) {
      // The left faces of blocks left of the eye point away from it, as do
      // the right faces of blocks right of it.
      if (side && (at.face == left ? c.max_x <= eye_x : c.min_x >= eye_x))
        continue;
      const int32_t* ids = map.chunk_tiles(c.chunk, at);
      if (!ids)
        continue;
      const std::optional<float> chunk_alpha = view.cull ? view.cull->alpha_over(c.chunk, at) : 1.0f;
      if (chunk_alpha && *chunk_alpha <= 0.0f)
        continue;
      // Tiles on the slots of blocks are drawn with them.
      const int32_t* filled = !solids ? nullptr
          : map.chunk_tiles(c.chunk, {tile_face::block, at.face == tile_face::floor ? at.level - 1 : at.level});
      if (view.solid && !is_floor_like(at.face))
        continue;
      for (int32_t i = 0; i < kTileChunkCells; ++i) {
        if (!ids[i] || (filled && filled[i] && slot_of_block(at.face, filled[i])))
          continue;
        const tile_coord cell{
            c.chunk.x * kTileChunkSize + i % kTileChunkSize, c.chunk.y * kTileChunkSize + i / kTileChunkSize};
        if (!chunk_alpha && view.cull->alpha(cell, at) <= 0.0f)
          continue;
        if (side) {
          // The same test face by face, before the face is built.
          const auto ends = tile_face_segment(frame.grid.cell_bounds(cell), at.face);
          const float x = turned.turn_vector(frame.world.apply(ends[0])).x;
          if (at.face == left ? x <= eye_x : x >= eye_x)
            continue;
        }
        auto w = make_wall(map, frame, (*images)(ids[i] & kTileIdMask), cell, at);
        if (w && !face_hidden(*w, view, turned, eye_x) && !off_screen(*w, view))
          out.push_back(*w);
      }
    }
  }
  const auto add = [&](const wall_draw& w) {
    if (!(view.cull && view.cull->alpha(w.judged(), w.at) <= 0.0f) && !face_hidden(w, view, turned, eye_x) &&
        !off_screen(w, view))
      out.push_back(w);
  };
  if (!buildings.empty())
    for (const chunk_entry& c : visit)
      if (const building_index::chunk_part* part = buildings.in_chunk(c.chunk))
        for (const uint32_t i : part->buildings)
          add(blocks.building(buildings.all()[i]));
  if (!solids)
    return out;

  // Blocks and thin walls with a thickness, whichever way they face: a block
  // is one item.
  std::set<int32_t> levels(block_levels.begin(), block_levels.end());
  if (view.solid)
    for (const face_ref& at : map.faces())
      if (!is_floor_like(at.face))
        levels.insert(at.level);
  for (const int32_t level : levels)
    for (const chunk_entry& c : visit) {
      const int32_t* ids = map.chunk_tiles(c.chunk, {tile_face::block, level});
      if (!ids && !view.solid)
        continue;
      for (int32_t i = 0; i < kTileChunkCells; ++i) {
        if (!(ids && ids[i]) && !view.solid)
          continue;
        const tile_coord cell{
            c.chunk.x * kTileChunkSize + i % kTileChunkSize, c.chunk.y * kTileChunkSize + i / kTileChunkSize};
        const block_ref b = ids && ids[i] ? blocks.tiles.block(cell, level) : block_ref{};
        if (!b.thin()) {
          // A cell reference needs no slots: walls_at() finds them.
          add(refs_only ? blocks.place(cell, {tile_face::block, level}, shape_of(b), b.color)
                        : blocks.block(cell, level, b));
          continue;
        }
        if (!b.color && !view.solid)
          continue; // its tiles are drawn as walls
        if (const uint8_t sides = blocks.tiles.thin_wall_sides(cell, level))
          for (tile_face side : {tile_face::south, tile_face::west, tile_face::north, tile_face::east})
            if (sides & block_side_bit(side))
              add(refs_only ? blocks.place(cell, {side, level}, thin_wall_panel(sides, side), b.color)
                            : blocks.panel(cell, {side, level}, sides, b.color));
      }
    }
  return out;
}
} // namespace

std::vector<wall_draw> visible_walls(
    const tilemap_component& map,
    const std::vector<tile_coord>& chunks,
    double time_seconds,
    const face_view& view) {
  return find_walls(map, chunks, time_seconds, view, false);
}

std::vector<block_quad> block_quads(const wall_draw& w, view_heading heading, bool all, uint8_t seen) {
  std::vector<block_quad> out;
  block_quads(out, w, heading, all, seen);
  return out;
}

void block_quads(std::vector<block_quad>& out, const wall_draw& w, view_heading heading, bool all, uint8_t seen) {
  out.clear();
  if (!w.shape)
    return;
  const block_shape& shape = shape_seen(*w.shape, heading);
  const float base = static_cast<float>(w.at.level) * w.unit;
  const auto add = [&](const std::vector<block_face>& faces) {
    for (const block_face& f : faces) {
      if (!(f.toward & seen) || (!all && (f.on & w.hidden)))
        continue;
      block_quad q;
      q.side = f.side;
      q.image = f.side ? w.slots[static_cast<size_t>(*f.side)] : -1;
      q.uv = f.uv;
      if (q.image < 0 && shape.flat) {
        // Painted once, a Card shows it from everywhere, and a Sheet through
        // to its back.
        for (const tile_face side : {tile_face::south, tile_face::west, tile_face::north, tile_face::east})
          if (q.image < 0 && w.slots[static_cast<size_t>(side)] >= 0 &&
              (shape.faces_view || side == opposite_side(*f.side))) {
            q.image = w.slots[static_cast<size_t>(side)];
            q.side = side;
            if (!shape.faces_view)
              for (vec2& uv : q.uv)
                uv.x = 1.0f - uv.x;
          }
      }
      if (q.image < 0 && !w.color)
        continue;
      for (size_t i = 0; i < 4; ++i) {
        q.ground[i] = w.origin + vec2{f.p[i].x * w.size.x, f.p[i].y * w.size.y};
        q.heights[i] = base + f.p[i].z * w.unit;
      }
      q.normal = f.normal;
      out.push_back(q);
    }
  };
  if (w.shape->id == ramp_shape_id()) {
    // Its turn: the way its faces rise.
    const auto& faces = w.shape->parts[0];
    const auto slope = std::find_if(faces.begin(), faces.end(), [](const block_face& f) { return f.normal.z > 0.1f; });
    const vec3 n = slope->normal; // leans away from the rise
    const uint8_t turns = n.y > 0.1f ? 0 : n.x < -0.1f ? 1 : n.y < -0.1f ? 2 : 3;
    add(ramp_faces(turns, w.low, w.high));
    return;
  }
  if (shape.parts.size() == 1) {
    add(shape.parts[0]);
    return;
  }
  // The pieces of a concave shape, far to near.
  for (const uint8_t i : shape.parts_order(heading, w.size))
    add(shape.parts[i]);
}

std::vector<wall_draw> block_preview(
    const tilemap_component& map, tile_coord cell, int32_t level, const block_ref& block) {
  const tileset_asset* ts = map.cached_tileset();
  const atlas_asset* atlas = map.cached_atlas();
  const bool tiles = loaded(ts) && loaded(atlas);
  const wall_frame frame = tiles ? wall_frame_of(map, *ts) : wall_frame{map.grid(nullptr), map.draw_transform(), {}};
  const block_frame blocks{map, frame, nullptr};
  std::vector<wall_draw> out;
  if (!block.thin()) {
    out.push_back(blocks.place(cell, {tile_face::block, level}, shape_of(block), block.color));
    return out;
  }
  for (tile_face side : {tile_face::south, tile_face::west, tile_face::north, tile_face::east})
    if (block.shape & block_side_bit(side))
      out.push_back(blocks.place(
          cell, {side, level}, thin_wall_panel(static_cast<uint8_t>(block.shape), side), block.color));
  return out;
}

std::vector<wall_draw> filter_walls(const std::vector<wall_draw>& all, const std::vector<tile_coord>& chunks,
    const face_view& view) {
  const std::vector<tile_coord> wanted = distinct_chunks(chunks);
  auto in_chunks = [&](tile_coord cell) {
    const tile_coord c = tile_grid::chunk_of(cell);
    return std::binary_search(wanted.begin(), wanted.end(), c,
        [](tile_coord a, tile_coord b) { return a.x != b.x ? a.x < b.x : a.y < b.y; });
  };
  view_2d turned;
  turned.heading = view.heading;
  const float eye_x = turned.turn_vector(view.eye).x;
  std::vector<wall_draw> out;
  for (const wall_draw& w : all)
    if ((w.shape || (view.faces & face_bit(w.at.face))) && in_chunks(w.cell) && !face_hidden(w, view, turned, eye_x) &&
        !(view.cull && view.cull->alpha(w.judged(), w.at) <= 0.0f) && !off_screen(w, view))
      out.push_back(w);
  return out;
}

std::vector<wall_draw> wall_at(const tilemap_component& map, tile_coord cell, face_ref at, double time_seconds) {
  return walls_at(map, {{cell, at}}, time_seconds);
}

std::vector<wall_draw> walls_at(
    const tilemap_component& map, const std::vector<wall_ref>& faces, double time_seconds, bool solid) {
  std::vector<wall_draw> out;
  const tileset_asset* ts = map.cached_tileset();
  const atlas_asset* atlas = map.cached_atlas();
  const bool tiles = loaded(ts) && loaded(atlas);
  const bool solids = solid || !map.block_levels().empty();
  const building_index& buildings = map.buildings();
  if (!map.has_structure() || !(tiles || solids || !buildings.empty()))
    return out;
  std::optional<tile_images> images;
  if (tiles)
    images.emplace(*ts, *atlas, map.tile_time(time_seconds), map.loop());
  const wall_frame frame = tiles ? wall_frame_of(map, *ts) : wall_frame{map.grid(nullptr), map.draw_transform(), {}};
  const block_frame blocks{map, frame, images ? &*images : nullptr, map.tile_time(time_seconds)};
  out.reserve(faces.size());
  for (const wall_ref& f : faces) {
    if (is_building(f.at.face)) {
      if (const placed_building* b = buildings.at(f.cell, f.at.level); b && b->at == f.cell && b->face() == f.at)
        out.push_back(blocks.building(*b));
      continue;
    }
    if (solids && !is_floor_like(f.at.face)) {
      const block_ref b = blocks.tiles.block(f.cell, f.at.level);
      if (f.at.face == tile_face::block) {
        if (!b.thin())
          out.push_back(blocks.block(f.cell, f.at.level, b));
        continue;
      }
      if (b.thin() && (b.color || solid)) {
        if (const uint8_t sides = blocks.tiles.thin_wall_sides(f.cell, f.at.level); sides & block_side_bit(f.at.face))
          out.push_back(blocks.panel(f.cell, f.at, sides, b.color));
        continue;
      }
    }
    if (tiles)
      if (auto w = make_wall(
              map, frame, (*images)(map.get_tile(f.cell, std::nullopt, f.at) & kTileIdMask), f.cell, f.at))
        out.push_back(*w);
  }
  return out;
}

std::optional<wall_draw> building_preview(
    const tilemap_component& map, const placed_building& building, double time_seconds) {
  const tileset_asset* ts = map.cached_tileset();
  if (!loaded(ts))
    return std::nullopt;
  const wall_frame frame = wall_frame_of(map, *ts);
  return block_frame{map, frame, nullptr, map.tile_time(time_seconds)}.building(building);
}

std::vector<wall_draw> wall_preview(const tilemap_component& map, tile_coord cell, face_ref at, int32_t value) {
  const tileset_asset* ts = map.cached_tileset();
  const atlas_asset* atlas = map.cached_atlas();
  if (!loaded(ts) || !loaded(atlas))
    return {};
  auto w = make_wall(map, *ts, *atlas, cell, at, value, 0.0);
  return w ? std::vector<wall_draw>{*w} : std::vector<wall_draw>{};
}

volume_rows volume_rows_of(const tilemap_component& map, view_heading heading, vec2 camera,
    std::optional<float> side_eye, block_sight sight) {
  view_2d view;
  view.heading = heading;
  const transform2d world = map.world_transform();
  const vec2 size = map.grid(map.cached_tileset()).cell_size();
  std::optional<block_grid> blocks;
  if (holds_solids(map))
    blocks = block_grid{world.apply({0.0f, 0.0f}), world.apply_vector(size), size.y * std::abs(world.m11), heading,
        camera, side_eye, sight};
  if (is_diagonal(heading)) {
    const vec2 cell = view.quarter_turn(world.apply_vector(size));
    volume_rows rows;
    rows.lattice = volume_lattice{view.turn_vector(world.apply({0.0f, 0.0f})), {std::abs(cell.x), std::abs(cell.y)},
        size.y * std::abs(world.m11)};
    rows.side_eye = side_eye;
    rows.blocks = blocks;
    return rows;
  }
  volume_rows rows{view.turn_vector(world.apply({0.0f, 0.0f})).y,
      std::abs(view.turn_vector(world.apply_vector(size)).y), view.turn_vector(camera).x};
  rows.level_height = size.y * std::abs(world.m11);
  rows.side_eye = side_eye;
  rows.blocks = blocks;
  return rows;
}

size_t order_walls(const tilemap_component& map, std::vector<wall_draw>& walls, view_heading heading, vec2 camera,
    std::optional<float> side_eye, block_sight sight) {
  const tilemap_places places(map, heading);
  std::vector<volume_item> items;
  items.reserve(walls.size());
  for (const wall_draw& w : walls)
    items.push_back(places.wall_item(w.cell, w.at));
  std::vector<size_t> order = volume_draw_order(items, volume_rows_of(map, heading, camera, side_eye, sight));
  size_t ground = 0;
  if (ground_hides_below(side_eye))
    ground = static_cast<size_t>(
        std::stable_partition(order.begin(), order.end(), [&](size_t i) { return items[i].below_ground(); }) -
        order.begin());
  std::vector<wall_draw> ordered;
  ordered.reserve(walls.size());
  for (size_t i : order)
    ordered.push_back(walls[i]);
  walls = std::move(ordered);
  return ground;
}

volume_item wall_volume_item(const tilemap_component& map, tile_coord cell, face_ref at, view_heading heading) {
  return tilemap_places(map, heading).wall_item(cell, at);
}

namespace {

/// @brief `volume_draw_order()` seen along the cells' diagonals. The faces
///        shown are the near sides of cells, so on every screen column of the
///        lattice they have one order: far cells first, then bottom up. An
///        object is tied to the faces of the columns its card covers, and the
///        ties are resolved by a topological sort that otherwise goes by
///        depth.
std::vector<size_t> lattice_draw_order(const std::vector<volume_item>& items, const volume_lattice& lattice) {
  constexpr float kEps = 1e-3f;
  const vec2 cell{lattice.cell.x > 0.0f ? lattice.cell.x : 1.0f, lattice.cell.y > 0.0f ? lattice.cell.y : 1.0f};
  const float unit = lattice.level_height > 0.0f ? lattice.level_height : 1.0f;
  // Lattice coordinates grow toward the viewer: u down-right, v down-left.
  auto to_lattice = [&](vec2 p) {
    const vec2 d = p - lattice.origin;
    return vec2{(d.x + d.y) * view_2d::kDiagonal / cell.x, (d.y - d.x) * view_2d::kDiagonal / cell.y};
  };
  struct node {
    std::vector<size_t> items; ///< Objects of one group stay together.
    vec2 at;                   ///< Lattice coordinates.
    int32_t u = 0, v = 0;      ///< A face: the cell whose near side or floor it is.
    float depth = 0.0f;
    float z = 0.0f;            ///< In levels.
    float rise = 0.0f;         ///< A ramp's, in levels.
    std::vector<size_t> after; ///< Nodes drawn after this one.
    size_t waits = 0;          ///< Undrawn nodes drawn before this one.
  };
  std::vector<size_t> order;
  order.reserve(items.size());
  std::vector<node> nodes;
  std::map<int32_t, std::vector<size_t>> columns;
  for (size_t i = 0; i < items.size(); ++i) {
    const volume_item& item = items[i];
    node n;
    n.items = {i};
    n.at = to_lattice(item.point);
    n.depth = n.at.x + n.at.y;
    n.z = item.z / unit;
    n.rise = item.rise / unit;
    if (!item.wall) {
      const volume_item* last = i > 0 ? &items[i - 1] : nullptr;
      if (last && !last->wall && !nodes.empty() && last->point.x == item.point.x && last->point.y == item.point.y &&
          last->z == item.z)
        nodes.back().items.push_back(i);
      else
        nodes.push_back(std::move(n));
      continue;
    }
    n.u = static_cast<int32_t>(item.side ? std::lround(n.at.x) - 1 : std::floor(n.at.x));
    n.v = static_cast<int32_t>(item.side || item.top ? std::floor(n.at.y) : std::lround(n.at.y) - 1);
    // The cell's diamond spans two columns, each near side one of them.
    if (item.top || item.side)
      columns[n.u - n.v].push_back(nodes.size());
    if (item.top || !item.side)
      columns[n.u - n.v - 1].push_back(nodes.size());
    nodes.push_back(std::move(n));
  }

  auto tie_nodes = [&](size_t first, size_t second) {
    nodes[first].after.push_back(second);
    ++nodes[second].waits;
  };
  for (auto& [column, faces] : columns) {
    std::stable_sort(faces.begin(), faces.end(), [&](size_t a, size_t b) {
      const node &p = nodes[a], &q = nodes[b];
      const bool pt = items[p.items[0]].top, qt = items[q.items[0]].top;
      return std::make_tuple(p.u + p.v, p.z, !pt) < std::make_tuple(q.u + q.v, q.z, !qt);
    });
    for (size_t i = 1; i < faces.size(); ++i)
      tie_nodes(faces[i - 1], faces[i]);
  }
  for (size_t i = 0; i < nodes.size(); ++i) {
    const volume_item& object = items[nodes[i].items[0]];
    if (object.wall)
      continue;
    const vec2 at = nodes[i].at;
    const float z = nodes[i].z;
    // Screen x in columns: one is half a cell's diamond wide.
    const float reach = std::max(object.half_width / (std::min(cell.x, cell.y) * view_2d::kDiagonal), 0.5f);
    const auto lo = static_cast<int32_t>(std::floor(at.x - at.y - reach));
    const auto hi = static_cast<int32_t>(std::floor(at.x - at.y + reach));
    for (auto it = columns.lower_bound(lo); it != columns.end() && it->first <= hi; ++it) {
      const std::vector<size_t>& faces = it->second;
      std::optional<size_t> behind, front;
      for (size_t f = 0; f < faces.size(); ++f) {
        const node& face = nodes[faces[f]];
        const volume_item& item = items[face.items[0]];
        const bool past_u = at.x > static_cast<float>(face.u + 1) + kEps;
        const bool past_v = at.y > static_cast<float>(face.v + 1) + kEps;
        const bool past = item.top ? past_u || past_v : item.side ? past_u : past_v;
        const bool over = at.x >= static_cast<float>(face.u) - kEps && at.y >= static_cast<float>(face.v) - kEps;
        // What stands in a ramp's cell stands on its slope; behind it, the
        // ramp hides whatever is lower than its high edge.
        const float height = !item.top ? 1.0f : over ? 0.0f : face.rise;
        const bool above = z >= face.z + height - 0.01f;
        if (past || (above && over)) {
          behind = f;
          front.reset();
        } else if (!above && !front) {
          front = f;
        }
      }
      if (behind)
        tie_nodes(faces[*behind], i);
      if (front)
        tie_nodes(i, faces[*front]);
    }
  }

  using entry = std::pair<float, size_t>;
  // Faces go before objects: the ties hold back every face that hides an
  // object, so the floor in front of an object does not cut its feet.
  using ready_entry = std::tuple<bool, float, size_t>;
  auto ready_node = [&](size_t i) { return ready_entry{!items[nodes[i].items[0]].wall, nodes[i].depth, i}; };
  std::priority_queue<ready_entry, std::vector<ready_entry>, std::greater<>> ready;
  std::set<entry> waiting;
  for (size_t i = 0; i < nodes.size(); ++i) {
    if (nodes[i].waits == 0)
      ready.push(ready_node(i));
    else
      waiting.emplace(nodes[i].depth, i);
  }
  while (!ready.empty() || !waiting.empty()) {
    size_t i;
    if (!ready.empty()) {
      i = std::get<2>(ready.top());
      ready.pop();
    } else {
      // A wide card crossing a corner has no right order: the farthest goes.
      i = waiting.begin()->second;
      waiting.erase(waiting.begin());
      nodes[i].waits = 0;
    }
    order.insert(order.end(), nodes[i].items.begin(), nodes[i].items.end());
    for (const size_t next : nodes[i].after) {
      node& n = nodes[next];
      if (n.waits > 0 && --n.waits == 0) {
        waiting.erase({n.depth, next});
        ready.push(ready_node(next));
      }
    }
  }
  return order;
}

} // namespace

std::vector<size_t> volume_draw_order(const std::vector<volume_item>& items, const volume_rows& rows) {
  if (rows.blocks)
    return block_draw_order(items, *rows.blocks);
  if (rows.lattice)
    return lattice_draw_order(items, *rows.lattice);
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

  // Interval 0 is the camera's; the wall of rank n stands between the
  // intervals n + 1 and n.
  auto interval_of = [&](const volume_item& v) {
    int64_t rank = 0;
    if (const auto it = sides.find(side_key(v)); it != sides.end())
      rank = std::distance(it->second.begin(), it->second.lower_bound(distance(v)));
    return v.wall && v.side ? -(2 * rank + 1) : -2 * rank;
  };
  // Floors and ramps lie among the objects of their interval. From the side
  // floors are drawn before the row's objects instead, ramps are not.
  auto among_objects = [&](const volume_item& v) { return v.top && (!rows.side_eye || v.rise > 0.0f); };
  const float unit = rows.level_height > 0.0f ? rows.level_height : 1.0f;
  auto level_of = [&](const volume_item& v) { return static_cast<int32_t>(std::floor(v.z / unit + 0.01f)); };
  // The levels of those floors and ramps in each interval of each row.
  auto interval_key = [&](const volume_item& v) {
    return std::tuple{row_of(v), v.point.x < rows.camera_x, interval_of(v)};
  };
  std::map<std::tuple<int64_t, bool, int64_t>, std::set<int32_t>> floors;
  for (const volume_item& v : items)
    if (among_objects(v))
      floors[interval_key(v)].insert(level_of(v));

  struct key {
    int64_t row;
    int phase;
    int64_t interval;
    int32_t floor; ///< Level of the floor or ramp it is or stands on.
    bool object;   ///< Not a floor or ramp.
    float near, x;
  };
  std::vector<key> keys;
  keys.reserve(items.size());
  for (const volume_item& v : items) {
    key k{row_of(v), v.wall && !v.side ? 1 : 0, 0, std::numeric_limits<int32_t>::min(), true, 0.0f, 0.0f};
    if (among_objects(v)) {
      k.phase = 0;
      k.interval = interval_of(v);
      k.floor = level_of(v);
      k.object = false;
      k.near = -distance(v);
    } else if (v.top) {
      k.phase = -1;
      k.near = -std::abs(static_cast<float>(v.level) - *rows.side_eye);
      k.x = -distance(v);
    } else if (k.phase == 1) {
      k.near = static_cast<float>(v.level);
      k.x = -distance(v);
    } else {
      k.interval = interval_of(v);
      if (!v.wall) {
        // Objects standing on no floor here, or on the same one, go by depth.
        if (const auto it = floors.find(interval_key(v)); it != floors.end())
          if (const auto over = it->second.upper_bound(level_of(v)); over != it->second.begin())
            k.floor = *std::prev(over);
      }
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
    return std::tie(p.row, p.phase, p.interval, p.floor, p.object, p.near, p.x) <
        std::tie(q.row, q.phase, q.interval, q.floor, q.object, q.near, q.x);
  });
  if (floors.empty() || rows.side_eye)
    return order;

  // The feet of an object near its row's near line reach over the next row's
  // floor, which would cut them. Hold objects back, in their order, until a
  // face that can hide one comes, at most to the end of the next row.
  std::map<int64_t, std::vector<size_t>> ramps;
  for (size_t i = 0; i < items.size(); ++i)
    if (items[i].top && items[i].rise > 0.0f)
      ramps[keys[i].row].push_back(i);
  const float eps = 0.01f * unit;
  // Whether object @p o stands on a ramp of level @p z: the ramp cells of that
  // level in front of it continue the slope.
  auto on_ramp = [&](size_t o, float z) {
    const auto it = ramps.find(keys[o].row);
    return it != ramps.end() && std::any_of(it->second.begin(), it->second.end(), [&](size_t i) {
      return std::abs(items[i].point.x - items[o].point.x) <= 0.5f * h && std::abs(items[i].z - z) < eps;
    });
  };
  auto can_hide = [&](size_t face, size_t o) {
    const volume_item &f = items[face], &v = items[o];
    // Lines of sight lean toward the camera's column, so what is on that side
    // of the object hides it from farther away. Shares of a (square) cell; the
    // margins of a card up to two cells wide are taken to be empty.
    constexpr float kInner = 0.75f, kOuter = 0.35f;
    const bool inner = (f.point.x < v.point.x) == (rows.camera_x < v.point.x);
    const float gap = std::abs(f.point.x - v.point.x) - (f.side ? 0.0f : 0.5f * h);
    if (gap >= std::max((inner ? kInner : kOuter) * h, v.half_width > h ? v.half_width : 0.0f))
      return false;
    if (!f.top)
      return f.z + unit > v.z + eps && !(f.side && !inner);
    return f.z + f.rise > v.z + eps && !(f.rise > 0.0f && on_ramp(o, f.z));
  };
  std::vector<size_t> out;
  out.reserve(order.size());
  std::vector<size_t> held;
  for (const size_t i : order) {
    if (!items[i].wall) {
      held.push_back(i);
      continue;
    }
    size_t release = held.size();
    while (release > 0 && keys[held[release - 1]].row + 1 >= keys[i].row && !can_hide(i, held[release - 1]))
      --release;
    out.insert(out.end(), held.begin(), held.begin() + static_cast<std::ptrdiff_t>(release));
    held.erase(held.begin(), held.begin() + static_cast<std::ptrdiff_t>(release));
    out.push_back(i);
  }
  out.insert(out.end(), held.begin(), held.end());
  return out;
}

} // namespace bdg::genie
