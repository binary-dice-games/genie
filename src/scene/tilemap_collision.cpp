// MIT License © 2026 Binary Dice Games
/// @file tilemap_collision.cpp
#include "src/scene/tilemap_collision.hpp"
#include "src/scene/building_index.hpp"

#include "src/assets/atlas_asset.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/scene/block_shape.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/tilemap_draw.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <unordered_set>

namespace bdg::genie {

namespace {

struct cell_info {
  tile_collision kind = tile_collision::None;
  float left = 0.0f;   ///< Ramp height at the cell's left edge (0..1).
  float right = 0.0f;  ///< Ramp height at the cell's right edge (0..1).
};

bool nearly(float a, float b) {
  return std::abs(a - b) < 1e-4f;
}

/// @brief The cells of a chunk that satisfy @p full as rectangles: row runs,
///        merged downward while the span repeats. @p emit takes the first
///        column and row, then the last ones.
template <typename Full, typename Emit>
void for_each_merged(const Full& full, const Emit& emit) {
  std::array<bool, static_cast<size_t>(kTileChunkCells)> used{};
  auto is_full = [&](int32_t lx, int32_t ly) {
    return !used[static_cast<size_t>(ly * kTileChunkSize + lx)] && full(lx, ly);
  };
  for (int32_t ly = 0; ly < kTileChunkSize; ++ly)
    for (int32_t lx = 0; lx < kTileChunkSize; ++lx) {
      if (!is_full(lx, ly))
        continue;
      int32_t end = lx;
      while (end + 1 < kTileChunkSize && is_full(end + 1, ly))
        ++end;
      int32_t bottom = ly;
      for (;;) {
        const int32_t next = bottom + 1;
        if (next >= kTileChunkSize)
          break;
        bool span = true;
        for (int32_t x = lx; x <= end && span; ++x)
          span = is_full(x, next);
        if (!span)
          break;
        bottom = next;
      }
      for (int32_t y = ly; y <= bottom; ++y)
        for (int32_t x = lx; x <= end; ++x)
          used[static_cast<size_t>(y * kTileChunkSize + x)] = true;
      emit(lx, ly, end, bottom);
      lx = end;
    }
}

/// @brief Whether the tiles on the slots of the block in @p cell have one that
///        satisfies @p test.
template <typename Test>
bool any_slot(const tilemap_component& map, tile_coord cell, int32_t level, const Test& test) {
  for (const face_ref at : {face_ref{tile_face::south, level}, face_ref{tile_face::west, level},
           face_ref{tile_face::north, level}, face_ref{tile_face::east, level}, face_ref{tile_face::floor, level + 1}})
    if (const int32_t id = map.get_tile(cell, std::nullopt, at) & kTileIdMask; id && test(id))
      return true;
  return false;
}

bool solid_block(const tilemap_component& map, const tileset_asset* ts, tile_coord cell, int32_t level,
    const block_ref& b) {
  if (b.thin() || b.shape == ramp_shape_id() || b.collision == block_collision::none)
    return false;
  return b.collision != block_collision::from_tiles ||
      (ts && any_slot(map, cell, level, [&](int32_t id) { return ts->collision(id) != tile_collision::None; }));
}

/// @brief Whether a thin wall entry decides for its walls, and how.
std::optional<bool> thin_wall_solid(const block_ref& b) {
  switch (b.collision) {
  case block_collision::solid:
    return true;
  case block_collision::none:
    return false;
  case block_collision::standard:
    return b.color ? std::optional<bool>{true} : std::nullopt;
  default:
    return std::nullopt;
  }
}

/// @brief @p outline (cell space) with at most the eight corners a polygon
///        shape takes, evenly spread.
std::vector<vec2> at_most_eight(const std::vector<vec2>& outline) {
  if (outline.size() <= 8)
    return outline;
  std::vector<vec2> out;
  for (size_t i = 0; i < 8; ++i)
    out.push_back(outline[i * outline.size() / 8]);
  return out;
}

/// @brief The atlas collider of the tile at @p cell as a local-space
///        polygon (a circle as an octagon), placed where the tile image is
///        drawn (`tile_image_rect()`); nothing if the image has no collider.
std::optional<collision_polygon> sprite_collision(
    const tilemap_component& map, const tileset_asset& ts, const tile_grid& grid, tile_coord cell, int32_t id) {
  const atlas_asset* atlas = map.cached_atlas();
  const tile_def* def = ts.tile(id);
  if (!atlas || atlas->state() != bison::key_t{"loaded"} || !def)
    return std::nullopt;
  const int32_t image = ts.image_at(*def, *atlas, 0.0);
  const atlas_image_entry* entry = image >= 0 ? &atlas->image(image) : nullptr;
  if (!entry || !entry->collider || entry->pixel_size.x <= 0 || entry->pixel_size.y <= 0)
    return std::nullopt;
  const rect r = tile_image_rect(grid, ts.definition().grid.tile_size, cell, entry->pixel_size);
  const vec2 scale{(r.max.x - r.min.x) / entry->pixel_size.x, (r.max.y - r.min.y) / entry->pixel_size.y};
  auto local = [&](vec2 px) { return vec2{r.min.x + px.x * scale.x, r.min.y + px.y * scale.y}; };
  const atlas_collider& c = *entry->collider;
  if (c.shape == atlas_collider::kind::Box)
    return collision_polygon{local(c.box.min), local({c.box.max.x, c.box.min.y}), local(c.box.max),
        local({c.box.min.x, c.box.max.y})};
  collision_polygon poly;
  for (int i = 0; i < 8; ++i) {
    const float a = static_cast<float>(i) * 0.785398163f; // clockwise with +y down
    poly.push_back(local({c.centre.x + c.radius * std::cos(a), c.centre.y + c.radius * std::sin(a)}));
  }
  return poly;
}

} // namespace

std::vector<collision_polygon> tilemap_chunk_collision(const tilemap_component& map, const tileset_asset& ts,
    tile_coord chunk, const std::function<bool(int32_t tile_id)>& include) {
  return tilemap_chunk_collision(map, ts, chunk, include, face_ref{});
}

std::vector<collision_polygon> tilemap_chunk_collision(const tilemap_component& map, const tileset_asset& ts,
    tile_coord chunk, const std::function<bool(int32_t tile_id)>& include, const face_ref& at_face) {
  std::vector<collision_polygon> out;
  const tile_grid grid = map.grid(&ts);
  const int32_t x0 = chunk.x * kTileChunkSize;
  const int32_t y0 = chunk.y * kTileChunkSize;

  // Per-cell collision of this chunk.
  std::array<cell_info, static_cast<size_t>(kTileChunkCells)> cells{};
  bool any = false;
  for (int32_t ly = 0; ly < kTileChunkSize; ++ly)
    for (int32_t lx = 0; lx < kTileChunkSize; ++lx) {
      int32_t id = map.get_tile({x0 + lx, y0 + ly}, std::nullopt, at_face);
      if (!id || (include && !include(id)))
        continue;
      cell_info info;
      info.kind = ts.collision(id);
      if (info.kind == tile_collision::Sprite) {
        // The image's own shape, never merged with its neighbours.
        if (auto poly = sprite_collision(map, ts, grid, {x0 + lx, y0 + ly}, id)) {
          out.push_back(std::move(*poly));
          continue;
        }
        info.kind = tile_collision::Full;
      }
      if (info.kind == tile_collision::RampLeft || info.kind == tile_collision::RampRight) {
        auto h = ts.ramp_heights(id);
        info.left = info.kind == tile_collision::RampRight ? h[0] : h[1];
        info.right = info.kind == tile_collision::RampRight ? h[1] : h[0];
      }
      any = any || info.kind != tile_collision::None;
      cells[static_cast<size_t>(ly * kTileChunkSize + lx)] = info;
    }
  if (!any)
    return out;
  auto at = [&](int32_t lx, int32_t ly) -> cell_info& {
    return cells[static_cast<size_t>(ly * kTileChunkSize + lx)];
  };

  const vec2 size = grid.cell_size();
  for_each_merged([&](int32_t lx, int32_t ly) { return at(lx, ly).kind == tile_collision::Full; },
      [&](int32_t lx, int32_t ly, int32_t end, int32_t bottom) {
        const float left = static_cast<float>(x0 + lx) * size.x;
        const float right = static_cast<float>(x0 + end + 1) * size.x;
        const float top = static_cast<float>(y0 + ly) * size.y;
        const float bot = static_cast<float>(y0 + bottom + 1) * size.y;
        out.push_back({{left, top}, {right, top}, {right, bot}, {left, bot}});
      });

  // Ramps: one trapezoid per continuous run in a row.
  for (int32_t ly = 0; ly < kTileChunkSize; ++ly)
    for (int32_t lx = 0; lx < kTileChunkSize;) {
      const cell_info& start = at(lx, ly);
      if (start.kind != tile_collision::RampLeft && start.kind != tile_collision::RampRight) {
        ++lx;
        continue;
      }
      const float slope = start.right - start.left;
      int32_t end = lx;
      float right_height = start.right;
      while (end + 1 < kTileChunkSize) {
        const cell_info& next = at(end + 1, ly);
        if (next.kind != start.kind || !nearly(next.left, right_height) || !nearly(next.right - next.left, slope))
          break;
        right_height = next.right;
        ++end;
      }
      const float left = static_cast<float>(x0 + lx) * size.x;
      const float right = static_cast<float>(x0 + end + 1) * size.x;
      const float bot = static_cast<float>(y0 + ly + 1) * size.y;
      collision_polygon poly{{left, bot}, {left, bot - start.left * size.y}, {right, bot - right_height * size.y},
          {right, bot}};
      // Drop the zero-height corner of a triangle.
      if (nearly(start.left, 0.0f))
        poly.erase(poly.begin() + 1);
      else if (nearly(right_height, 0.0f))
        poly.erase(poly.begin() + 2);
      if (poly.size() >= 3)
        out.push_back(std::move(poly));
      lx = end + 1;
    }
  return out;
}

std::vector<collision_polygon> tilemap_chunk_wall_collision(
    const tilemap_component& map, const tileset_asset& ts, tile_coord chunk, float grow, int32_t level) {
  std::vector<collision_polygon> out;
  const tile_grid grid = map.grid(&ts);
  const vec2 size = grid.cell_size();
  const transform2d world = map.world_transform(&ts);
  // Local units per world unit, along each axis.
  const float sx = std::hypot(world.m00, world.m10);
  const float sy = std::hypot(world.m01, world.m11);
  const vec2 unit{sx > 0.0f ? 1.0f / sx : 1.0f, sy > 0.0f ? 1.0f / sy : 1.0f};
  const float half = std::max(0.0f, map.wall_thickness()) * 0.5f + grow;

  const auto solid = [&](int32_t id) { return ts.collision(id) != tile_collision::None; };
  for (const wall_line_run& run : tilemap_wall_runs(map, chunk, solid, level, thin_wall_solid)) {
    const int32_t x0 = chunk.x * kTileChunkSize, y0 = chunk.y * kTileChunkSize;
    rect r;
    if (run.along_x) {
      const float y = static_cast<float>(y0 + run.line) * size.y;
      r.min = {static_cast<float>(x0 + run.start) * size.x - grow * unit.x, y - half * unit.y};
      r.max = {static_cast<float>(x0 + run.end) * size.x + grow * unit.x, y + half * unit.y};
    } else {
      const float x = static_cast<float>(x0 + run.line) * size.x;
      r.min = {x - half * unit.x, static_cast<float>(y0 + run.start) * size.y - grow * unit.y};
      r.max = {x + half * unit.x, static_cast<float>(y0 + run.end) * size.y + grow * unit.y};
    }
    out.push_back({r.min, {r.max.x, r.min.y}, r.max, {r.min.x, r.max.y}});
  }
  return out;
}

std::vector<collision_polygon> tilemap_chunk_ramp_guards(
    const tilemap_component& map, const tileset_asset& ts, tile_coord chunk, int32_t level) {
  std::vector<collision_polygon> out;
  const tile_grid grid = map.grid(&ts);
  const vec2 size = grid.cell_size();
  const transform2d world = map.world_transform(&ts);
  const float sx = std::hypot(world.m00, world.m10);
  const float sy = std::hypot(world.m01, world.m11);
  const vec2 unit{sx > 0.0f ? 1.0f / sx : 1.0f, sy > 0.0f ? 1.0f / sy : 1.0f};
  const float half = std::max(0.0f, map.wall_thickness()) * 0.5f;
  for (tile_face ramp : {tile_face::ramp_south, tile_face::ramp_west, tile_face::ramp_north, tile_face::ramp_east}) {
    const face_ref at{ramp, level};
    const tile_coord rise = ramp_rise_step(ramp);
    // The two sides are across the rise.
    const tile_coord across{rise.y, rise.x};
    const int32_t x0 = chunk.x * kTileChunkSize, y0 = chunk.y * kTileChunkSize;
    for (int32_t ly = 0; ly < kTileChunkSize; ++ly)
      for (int32_t lx = 0; lx < kTileChunkSize; ++lx) {
        const tile_coord c{x0 + lx, y0 + ly};
        if (!(map.get_tile(c, std::nullopt, at) & kTileIdMask))
          continue;
        for (int32_t side : {-1, 1}) {
          // The step to the neighbour across this side; its sign, not
          // `side`'s, picks the grid line (`across` is negative for ramps
          // rising north or west).
          const tile_coord step{across.x * side, across.y * side};
          const tile_coord next{c.x + step.x, c.y + step.y};
          if (map.get_tile(next, std::nullopt, at) & kTileIdMask)
            continue; // a parallel ramp: walk across
          rect r;
          if (step.x != 0) { // a north-south ramp: guards on its east and west lines
            const float x = static_cast<float>(step.x > 0 ? c.x + 1 : c.x) * size.x;
            r.min = {x - half * unit.x, static_cast<float>(c.y) * size.y};
            r.max = {x + half * unit.x, static_cast<float>(c.y + 1) * size.y};
          } else {
            const float y = static_cast<float>(step.y > 0 ? c.y + 1 : c.y) * size.y;
            r.min = {static_cast<float>(c.x) * size.x, y - half * unit.y};
            r.max = {static_cast<float>(c.x + 1) * size.x, y + half * unit.y};
          }
          out.push_back({r.min, {r.max.x, r.min.y}, r.max, {r.min.x, r.max.y}});
        }
      }
  }
  return out;
}

std::vector<collision_polygon> tilemap_chunk_ramp_blocks(
    const tilemap_component& map, const tileset_asset& ts, tile_coord chunk, int32_t level) {
  std::vector<collision_polygon> out;
  const vec2 size = map.grid(&ts).cell_size();
  const int32_t x0 = chunk.x * kTileChunkSize, y0 = chunk.y * kTileChunkSize;
  for (int32_t ly = 0; ly < kTileChunkSize; ++ly)
    for (int32_t lx = 0; lx < kTileChunkSize; ++lx) {
      const tile_coord c{x0 + lx, y0 + ly};
      if (map.ramp_at(c, level) == tile_face::floor)
        continue;
      const vec2 lo{static_cast<float>(c.x) * size.x, static_cast<float>(c.y) * size.y};
      const vec2 hi{lo.x + size.x, lo.y + size.y};
      out.push_back({lo, {hi.x, lo.y}, hi, {lo.x, hi.y}});
    }
  return out;
}

std::vector<wall_line_run> tilemap_wall_runs(const tilemap_component& map, tile_coord chunk,
    const std::function<bool(int32_t tile_id)>& solid, int32_t level,
    const std::function<std::optional<bool>(const block_ref&)>& by_block) {
  std::vector<wall_line_run> out;
  const bool blocks = !map.block_levels().empty();
  for (const bool along_x : {true, false}) {
    // The face on a line's far side and the one on its near side.
    const tile_face before = along_x ? tile_face::south : tile_face::east;
    const tile_face after = along_x ? tile_face::north : tile_face::west;
    for (int32_t line = 0; line <= kTileChunkSize; ++line) {
      auto has = [&](int32_t i, int32_t across, tile_face face) {
        const tile_coord cell{chunk.x * kTileChunkSize + (along_x ? i : across),
            chunk.y * kTileChunkSize + (along_x ? across : i)};
        if (blocks) {
          const block_ref b = map.block_at(cell, level);
          if (!b.thin() && b.shape != ramp_shape_id())
            return false;
          if (b.thin() && (map.thin_wall_sides(cell, level) & block_side_bit(face)) && by_block)
            if (const std::optional<bool> decided = by_block(b))
              return *decided;
        }
        const int32_t id = map.get_tile(cell, std::nullopt, {face, level}) & kTileIdMask;
        return id != 0 && solid(id);
      };
      int32_t start = -1;
      for (int32_t i = 0; i <= kTileChunkSize; ++i) {
        const bool here = i < kTileChunkSize &&
            ((line > 0 && has(i, line - 1, before)) || (line < kTileChunkSize && has(i, line, after)));
        if (here && start < 0)
          start = i;
        if (here || start < 0)
          continue;
        out.push_back({along_x, line, start, i});
        start = -1;
      }
    }
  }
  return out;
}

const tileset_asset* collision_tileset(const tilemap_component& map, const tileset_asset* tileset) {
  if (tileset && tileset->state() == bison::key_t{"loaded"})
    return tileset;
  if (tileset || !map.tileset_path().empty() || map.block_levels().empty())
    return nullptr;
  static const std::shared_ptr<tileset_asset> none =
      bison::dynamic::instantiate<tileset_asset>(bison::key_t{"genie"}, bison::key_t{"TilesetAsset"});
  return none.get();
}

bool tilemap_block_solid(const tilemap_component& map, const tileset_asset* tileset, tile_coord cell, int32_t level) {
  return solid_block(map, tileset, cell, level, map.block_at(cell, level));
}

std::vector<block_footprint> tilemap_chunk_block_collision(
    const tilemap_component& map, const tileset_asset& ts, tile_coord chunk, int32_t level) {
  std::vector<block_footprint> out;
  if (!map.chunk_tiles(chunk, {tile_face::block, level}))
    return out;
  const vec2 size = map.grid(&ts).cell_size();
  const int32_t x0 = chunk.x * kTileChunkSize, y0 = chunk.y * kTileChunkSize;
  std::array<bool, static_cast<size_t>(kTileChunkCells)> whole{};
  for (int32_t i = 0; i < kTileChunkCells; ++i) {
    const tile_coord cell{x0 + i % kTileChunkSize, y0 + i / kTileChunkSize};
    const block_ref b = map.block_at(cell, level);
    if (!solid_block(map, &ts, cell, level, b))
      continue;
    const block_shape& shape = shape_of(b);
    if (shape.covers == (15 | kCoversTop | kCoversBottom)) {
      whole[static_cast<size_t>(i)] = true;
      continue;
    }
    block_footprint f{{}, &shape, cell};
    for (const vec2 p : at_most_eight(shape.foot))
      f.polygon.push_back(
          {(static_cast<float>(cell.x) + p.x) * size.x, (static_cast<float>(cell.y) + p.y) * size.y});
    out.push_back(std::move(f));
  }
  for_each_merged([&](int32_t lx, int32_t ly) { return whole[static_cast<size_t>(ly * kTileChunkSize + lx)]; },
      [&](int32_t lx, int32_t ly, int32_t end, int32_t bottom) {
        const vec2 lo{static_cast<float>(x0 + lx) * size.x, static_cast<float>(y0 + ly) * size.y};
        const vec2 hi{static_cast<float>(x0 + end + 1) * size.x, static_cast<float>(y0 + bottom + 1) * size.y};
        out.push_back({{lo, {hi.x, lo.y}, hi, {lo.x, hi.y}}, &shape_of({}), {x0 + lx, y0 + ly}});
      });
  return out;
}

std::vector<building_footprint> tilemap_chunk_building_collision(
    const tilemap_component& map, const tileset_asset& ts, tile_coord chunk) {
  std::vector<building_footprint> out;
  const building_index& buildings = map.buildings(&ts);
  const building_index::chunk_part* part = buildings.in_chunk(chunk);
  if (!part)
    return out;
  const vec2 size = map.grid(&ts).cell_size();
  for (const uint32_t i : part->buildings) {
    const placed_building& b = buildings.all()[i];
    for (int32_t level = b.level; level < b.level + b.size[2]; ++level)
      for (const auto& r : b.solid_rects(level)) {
        const vec2 lo{static_cast<float>(r[0]) * size.x, static_cast<float>(r[1]) * size.y};
        const vec2 hi{static_cast<float>(r[2]) * size.x, static_cast<float>(r[3]) * size.y};
        out.push_back({{lo, {hi.x, lo.y}, hi, {lo.x, hi.y}}, level});
      }
  }
  return out;
}

namespace {

/// @brief Appends the buildings @p takes accepts to the rows of a side view:
///        rectangles of local x and height, y down.
template <typename Takes, typename Emit>
void building_silhouettes(const building_index& buildings, vec2 size, const Takes& takes, const Emit& emit) {
  for (const placed_building& b : buildings.all()) {
    if (!takes(b))
      continue;
    for (int32_t y = b.at.y; y < b.at.y + b.size[1]; ++y) {
      const auto add = [&](int32_t from, int32_t to, int32_t bottom, int32_t top) {
        const float left = static_cast<float>(from) * size.x, right = static_cast<float>(to) * size.x;
        const float low = -static_cast<float>(bottom) * size.y, high = -static_cast<float>(top) * size.y;
        emit(y, collision_polygon{{left, high}, {right, high}, {right, low}, {left, low}});
      };
      const int32_t end = b.at.x + b.size[0], roof = b.level + b.size[2];
      bool whole = true;
      for (int32_t x = b.at.x; x < end; ++x)
        whole = whole && b.solid_at({x, y}, b.level);
      if (whole) {
        add(b.at.x, end, b.level, roof);
        continue;
      }
      for (int32_t x = b.at.x; x < end; ++x) {
        const int32_t from = x;
        while (x < end && b.solid_at({x, y}, b.level))
          ++x;
        if (x > from)
          add(from, x, b.level, b.level + 1);
      }
      if (b.size[2] > 1)
        add(b.at.x, end, b.level + 1, roof);
    }
  }
}

/// @brief The outlines of the blocks (thin walls aside) that @p takes accepts,
///        as polygons of each row's vertical plane: local x and height, y down.
///        Whole blocks side by side make one rectangle.
template <typename Takes>
std::map<int32_t, std::vector<collision_polygon>> block_silhouettes(
    const tilemap_component& map, vec2 size, const Takes& takes) {
  std::map<int32_t, std::vector<collision_polygon>> out;
  std::map<std::pair<int32_t, int32_t>, std::set<int32_t>> whole; // (row, level) -> columns
  for (const int32_t level : map.block_levels())
    map.for_each_chunk(
        [&](tile_coord chunk, const int32_t* ids) {
          for (int32_t i = 0; i < kTileChunkCells; ++i) {
            const tile_coord cell{
                chunk.x * kTileChunkSize + i % kTileChunkSize, chunk.y * kTileChunkSize + i / kTileChunkSize};
            const block_ref b = ids[i] ? map.block_at(cell, level) : block_ref{};
            if (b.thin() || !takes(cell, level, b))
              continue;
            const block_shape& shape = shape_of(b);
            if (shape.covers == (15 | kCoversTop | kCoversBottom)) {
              whole[{cell.y, level}].insert(cell.x);
              continue;
            }
            float low = 0.0f, high = 1.0f;
            if (b.shape == ramp_shape_id())
              if (const auto run = map.ramp_run_at(cell, level)) {
                low = run->low() - static_cast<float>(level);
                high = run->high() - static_cast<float>(level);
              }
            collision_polygon poly;
            for (const vec2 p : shape.silhouette(false)) {
              // A Ramp in a run only rises its share.
              const float z = b.shape == ramp_shape_id() ? (p.y > 0.0f ? low + (high - low) * p.y : 0.0f) : p.y;
              poly.push_back({(static_cast<float>(cell.x) + p.x) * size.x, -(static_cast<float>(level) + z) * size.y});
            }
            if (b.shape == ramp_shape_id() && low > 0.0f && poly.size() == 3) {
              // The low end of a higher cell of the run is a step of its own.
              const bool east = ramp_face_of(b.turns) == tile_face::ramp_east;
              poly = {{static_cast<float>(cell.x) * size.x, -static_cast<float>(level) * size.y},
                  {static_cast<float>(cell.x) * size.x, -(static_cast<float>(level) + (east ? low : high)) * size.y},
                  {(static_cast<float>(cell.x) + 1.0f) * size.x,
                      -(static_cast<float>(level) + (east ? high : low)) * size.y},
                  {(static_cast<float>(cell.x) + 1.0f) * size.x, -static_cast<float>(level) * size.y}};
            }
            out[cell.y].push_back(std::move(poly));
          }
        },
        std::nullopt, {tile_face::block, level});
  for (const auto& [at, columns] : whole)
    for (auto it = columns.begin(); it != columns.end();) {
      const int32_t first = *it;
      int32_t last = first;
      for (++it; it != columns.end() && *it == last + 1; ++it)
        last = *it;
      const float left = static_cast<float>(first) * size.x, right = static_cast<float>(last + 1) * size.x;
      const float bottom = -static_cast<float>(at.second) * size.y, top = bottom - size.y;
      out[at.first].push_back({{left, top}, {right, top}, {right, bottom}, {left, bottom}});
    }
  return out;
}

} // namespace

std::vector<slice_occluders> tilemap_slice_occluders(const tilemap_component& map, const tileset_asset& ts) {
  std::vector<slice_occluders> out;
  const tile_grid grid = map.grid(&ts);
  const vec2 size = grid.cell_size();
  std::map<int32_t, std::shared_ptr<tilemap_component>> planes;
  for (const face_ref& at : map.faces()) {
    if (at.face != tile_face::north && at.face != tile_face::south)
      continue;
    map.for_each_chunk(
        [&](tile_coord chunk, const int32_t* ids) {
          for (int32_t i = 0; i < kTileChunkCells; ++i) {
            if (!(ids[i] & kTileIdMask))
              continue;
            const tile_coord cell{
                chunk.x * kTileChunkSize + i % kTileChunkSize, chunk.y * kTileChunkSize + i / kTileChunkSize};
            if (!map.block_at(cell, at.level).thin())
              continue; // its block is the occluder
            std::shared_ptr<tilemap_component>& plane = planes[cell.y];
            if (!plane) {
              plane = bison::dynamic::instantiate<tilemap_component>(
                  bison::key_t{"genie"}, bison::key_t{"TilemapComponent"});
              (*plane)[bison::key_t{"cell_size"}] = std::vector<float>{size.x, size.y};
            }
            plane->set_tiles({{cell.x, -at.level - 1}}, {ids[i]});
          }
        },
        std::nullopt, at);
  }
  std::map<int32_t, slice_occluders> rows;
  for (auto& [row, plane] : planes)
    for (tile_coord chunk : plane->chunk_coords())
      rows[row].outlines.push_back(tilemap_chunk_occluders(*plane, ts, chunk));
  for (auto& [row, polygons] : block_silhouettes(map, size, [&](tile_coord cell, int32_t level, const block_ref& b) {
         return b.color || any_slot(map, cell, level, [&](int32_t id) {
           return ts.occluder(id) != tile_occluder::None;
         });
       })) {
    tile_occluder_outline outline;
    outline.shapes = std::move(polygons);
    rows[row].outlines.push_back(std::move(outline));
  }
  building_silhouettes(map.buildings(&ts), size,
      [&](const placed_building& b) { return ts.occluder(b.tile) != tile_occluder::None; },
      [&](int32_t row, collision_polygon poly) {
        tile_occluder_outline outline;
        outline.shapes.push_back(std::move(poly));
        rows[row].outlines.push_back(std::move(outline));
      });
  for (auto& [row, slice] : rows) {
    slice.row = row;
    out.push_back(std::move(slice));
  }
  return out;
}

std::vector<slice_collision> tilemap_slice_collision(const tilemap_component& map, const tileset_asset& ts) {
  std::vector<slice_collision> out;
  const tile_grid grid = map.grid(&ts);
  const vec2 size = grid.cell_size();
  const transform2d world = map.world_transform(&ts);
  const float sy = std::hypot(world.m01, world.m11);
  const float half = std::max(0.0f, map.wall_thickness()) * 0.5f / (sy > 0.0f ? sy : 1.0f);

  // The facing faces of a row are the cells of a planar map in (x, height),
  // so its collision is that of one.
  std::map<int32_t, std::shared_ptr<tilemap_component>> planes, one_way_planes;
  std::map<int32_t, slice_collision> rows;
  // Facing cells one can jump up through, by row and level: their columns.
  std::map<std::pair<int32_t, int32_t>, std::set<int32_t>> planks;
  const auto one_way = [&](int32_t id) {
    const auto value = ts.property(id, "one_way");
    const bool* set = value ? std::get_if<bool>(&*value) : nullptr;
    return set && *set;
  };
  // A platform's top is its line, so that bodies stand where it is drawn.
  const auto platform = [&](float left, float right, float line) {
    return collision_polygon{{left, line}, {right, line}, {right, line + 2.0f * half}, {left, line + 2.0f * half}};
  };
  for (const face_ref& at : map.faces()) {
    if (is_ramp(at.face))
      continue; // ramps are floors of the top-down plane (spec/54)
    map.for_each_chunk(
        [&](tile_coord chunk, const int32_t* ids) {
          for (int32_t i = 0; i < kTileChunkCells; ++i) {
            const int32_t id = ids[i] & kTileIdMask;
            if (!id || ts.collision(id) == tile_collision::None)
              continue;
            const tile_coord cell{
                chunk.x * kTileChunkSize + i % kTileChunkSize, chunk.y * kTileChunkSize + i / kTileChunkSize};
            // The tiles of a block's slots collide as the block, if at all.
            const block_ref b = map.block_at(cell, at.face == tile_face::floor ? at.level - 1 : at.level);
            if (at.face == tile_face::floor ? !b.thin() && (shape_of(b).shows & kCoversTop)
                                            : !b.thin() || thin_wall_solid(b).has_value())
              continue;
            const float left = static_cast<float>(cell.x) * size.x, right = left + size.x;
            const float bottom = static_cast<float>(-at.level) * size.y, top = bottom - size.y;
            if (at.face == tile_face::north || at.face == tile_face::south) {
              const tile_collision kind = ts.collision(id);
              const bool jump_through =
                  (kind == tile_collision::Full || kind == tile_collision::Sprite) && one_way(id);
              if (jump_through && kind == tile_collision::Full) {
                planks[{cell.y, at.level}].insert(cell.x);
                continue;
              }
              std::shared_ptr<tilemap_component>& plane = (jump_through ? one_way_planes : planes)[cell.y];
              if (!plane) {
                plane = bison::dynamic::instantiate<tilemap_component>(
                    bison::key_t{"genie"}, bison::key_t{"TilemapComponent"});
                (*plane)[bison::key_t{"cell_size"}] = std::vector<float>{size.x, size.y};
              }
              plane->set_tiles({{cell.x, -at.level - 1}}, {id});
            } else if (at.face == tile_face::floor) {
              // A platform along the floor's height.
              (one_way(id) ? rows[cell.y].one_way : rows[cell.y].platforms).push_back(platform(left, right, bottom));
            } else {
              const float x = at.face == tile_face::west ? left : right;
              rows[cell.y].walls.push_back(
                  {{x - half, top}, {x + half, top}, {x + half, bottom}, {x - half, bottom}});
            }
          }
        },
        std::nullopt, at);
  }
  for (auto& [row, polygons] : block_silhouettes(map, size, [&](tile_coord cell, int32_t level, const block_ref& b) {
         return b.shape == ramp_shape_id() ? b.collision != block_collision::none
                                           : solid_block(map, &ts, cell, level, b);
       }))
    for (collision_polygon& poly : polygons)
      rows[row].polygons.push_back(std::move(poly));
  building_silhouettes(map.buildings(&ts), size, [](const placed_building&) { return true; },
      [&](int32_t row, collision_polygon poly) { rows[row].polygons.push_back(std::move(poly)); });
  for (const int32_t level : map.block_levels())
    map.for_each_chunk(
        [&](tile_coord chunk, const int32_t* ids) {
          for (int32_t i = 0; i < kTileChunkCells; ++i) {
            const tile_coord cell{
                chunk.x * kTileChunkSize + i % kTileChunkSize, chunk.y * kTileChunkSize + i / kTileChunkSize};
            const block_ref b = ids[i] ? map.block_at(cell, level) : block_ref{};
            if (!ids[i] || !b.thin() || !thin_wall_solid(b).value_or(false))
              continue;
            const uint8_t sides = map.thin_wall_sides(cell, level);
            const float left = static_cast<float>(cell.x) * size.x, right = left + size.x;
            const float bottom = static_cast<float>(-level) * size.y, top = bottom - size.y;
            // As tiles: a wall across the view fills its cell.
            if (sides & (block_side_bit(tile_face::south) | block_side_bit(tile_face::north)))
              rows[cell.y].polygons.push_back({{left, top}, {right, top}, {right, bottom}, {left, bottom}});
            for (const auto& [side, x] : {std::pair{tile_face::west, left}, std::pair{tile_face::east, right}})
              if (sides & block_side_bit(side))
                rows[cell.y].walls.push_back(
                    {{x - half, top}, {x + half, top}, {x + half, bottom}, {x - half, bottom}});
          }
        },
        std::nullopt, {tile_face::block, level});
  // Neighbouring planks make one, without seams to catch on.
  for (const auto& [at, columns] : planks)
    for (auto it = columns.begin(); it != columns.end();) {
      const int32_t first = *it;
      int32_t last = first;
      while (++it != columns.end() && *it == last + 1)
        ++last;
      rows[at.first].one_way.push_back(platform(static_cast<float>(first) * size.x,
          static_cast<float>(last + 1) * size.x, static_cast<float>(-at.second - 1) * size.y));
    }
  for (const bool jump_through : {false, true})
    for (auto& [row, plane] : jump_through ? one_way_planes : planes) {
      tilemap_component& slice = *plane;
      for (tile_coord chunk : slice.chunk_coords())
        for (collision_polygon& poly : tilemap_chunk_collision(slice, ts, chunk))
          (jump_through ? rows[row].one_way : rows[row].polygons).push_back(std::move(poly));
    }
  for (auto& [row, slice] : rows) {
    slice.row = row;
    out.push_back(std::move(slice));
  }
  return out;
}

namespace {

/// @brief Appends @p chunk to @p out unless @p seen already holds it: an
///        O(1) first-seen-order dedup (spec/59_main_loop_performance/
///        DESIGN.md section 4.2; a linear search here made the helpers
///        quadratic in the chunk count).
void append_unique(std::vector<tile_coord>& out, std::unordered_set<uint64_t>& seen, tile_coord chunk) {
  const uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(chunk.x)) << 32) |
      static_cast<uint32_t>(chunk.y);
  if (seen.insert(key).second)
    out.push_back(chunk);
}

} // namespace

std::vector<tile_coord> tilemap_collision_chunks(const tilemap_component& map) {
  std::vector<tile_coord> floors = map.chunk_coords();
  if (!map.has_structure())
    return floors;
  std::vector<tile_coord> out;
  std::unordered_set<uint64_t> seen;
  seen.reserve(floors.size() * 2);
  for (tile_coord chunk : floors)
    append_unique(out, seen, chunk);
  for (tile_face face :
      {tile_face::south, tile_face::west, tile_face::north, tile_face::east, tile_face::block})
    for (tile_coord chunk : map.chunk_coords(std::nullopt, {face, 0}))
      append_unique(out, seen, chunk);
  for (const placed_building& b : map.buildings().all()) // of any level: they may reach this one
    append_unique(out, seen, tile_grid::chunk_of(b.at));
  return out;
}

std::vector<tile_coord> tilemap_level_collision_chunks(const tilemap_component& map) {
  std::vector<tile_coord> out;
  std::unordered_set<uint64_t> seen;
  for (const face_ref& at : map.filled())
    for (tile_coord chunk : map.chunk_coords(std::nullopt, at))
      append_unique(out, seen, chunk);
  return out;
}

uint64_t tilemap_level_collision_revision(const tilemap_component& map, tile_coord chunk) {
  uint64_t rev = 1469598103934665603ull;
  auto mix = [&](uint64_t v) { rev = (rev ^ v) * 1099511628211ull; };
  for (const face_ref& at : map.filled()) {
    mix(static_cast<uint64_t>(static_cast<uint32_t>(at.level * 16 + static_cast<int32_t>(at.face))));
    mix(map.chunk_revision(chunk, at));
    if (is_ramp(at.face))
      for (tile_coord d : {tile_coord{-1, 0}, tile_coord{1, 0}, tile_coord{0, -1}, tile_coord{0, 1}})
        mix(map.chunk_revision({chunk.x + d.x, chunk.y + d.y}, at));
  }
  return rev;
}

uint64_t tilemap_collision_revision(const tilemap_component& map, tile_coord chunk) {
  uint64_t rev = map.chunk_revision(chunk);
  if (map.has_structure())
    for (tile_face face :
        {tile_face::south, tile_face::west, tile_face::north, tile_face::east, tile_face::block})
      rev = rev * 1099511628211ull ^ map.chunk_revision(chunk, {face, 0});
  if (const building_index::chunk_part* part = map.buildings().in_chunk(chunk))
    for (const uint32_t i : part->buildings)
      rev = rev * 1099511628211ull ^ map.chunk_revision(chunk, map.buildings().all()[i].face());
  return rev;
}

} // namespace bdg::genie
