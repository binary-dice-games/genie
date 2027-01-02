// MIT License © 2026 Binary Dice Games
/// @file building_tools.cpp
#include "src/editor/building_tools.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/editor/block_tools.hpp"
#include "src/editor/tileset_meta.hpp"
#include "src/math/direction_set.hpp"
#include "src/math/facing.hpp"
#include "src/scene/tile_autotile.hpp"
#include "src/server/genie_context.hpp"
#include "src/toolchains/thumbnail.hpp"
#include "src/toolchains/toolchain.hpp"

#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>
#include <tuple>

namespace bdg::genie {

namespace {

/// Draws lines into RGBA pixels; what is drawn first stays on top.
class guide_canvas {
 public:
  explicit guide_canvas(building_guide& out) : out_(out) {
    out_.rgba.assign(static_cast<size_t>(out.width) * static_cast<size_t>(out.height) * 4, 0);
  }

  void line(vec2 a, vec2 b, std::array<uint8_t, 4> color) {
    const vec2 limit{static_cast<float>(out_.width) - 0.5f, static_cast<float>(out_.height) - 0.5f};
    const auto kept = [&](vec2 p) { return vec2{std::clamp(p.x, 0.5f, limit.x), std::clamp(p.y, 0.5f, limit.y)}; };
    a = kept(a), b = kept(b);
    const vec2 d = b - a;
    const float steps = std::max(std::ceil(std::max(std::abs(d.x), std::abs(d.y))), 1.0f);
    for (float i = 0.0f; i <= steps; i += 1.0f)
      plot(a + d * (i / steps), color);
  }

 private:
  void plot(vec2 p, const std::array<uint8_t, 4>& color) {
    const auto x = static_cast<size_t>(p.x), y = static_cast<size_t>(p.y);
    uint8_t* px = &out_.rgba[(y * static_cast<size_t>(out_.width) + x) * 4];
    if (px[3] < color[3])
      std::copy(color.begin(), color.end(), px);
  }
  building_guide& out_;
};

} // namespace

const tile_group* building_brush(const tileset_asset& tileset, const tile_brush& brush) {
  const tile_group* g = brush.kind == tile_brush::kind_t::building ? tileset.group(brush.id) : nullptr;
  return g && g->kind == tile_group_kind::Building ? g : nullptr;
}

placed_building brushed_building(
    const tileset_asset& tileset, const tile_brush& brush, tile_coord cell, int32_t level, int32_t seed) {
  const tile_group& group = *building_brush(tileset, brush);
  const auto size = make_building(group, cell, level, brush.turns).size;
  const tile_coord at{cell.x - (size[0] - 1) / 2, cell.y - (size[1] - 1) / 2};
  return make_building(group, at, level, brush.turns, pick_variant(group, brush.variant, at, seed));
}

std::optional<cell_box> block_out_at(const tilemap_component& map, tile_coord cell, int32_t level, size_t most) {
  if (!has_block(map, cell, level))
    return std::nullopt;
  using spot = std::array<int32_t, 3>;
  spot lo{cell.x, cell.y, level}, hi = lo;
  std::set<spot> seen{lo};
  std::vector<spot> todo{lo};
  while (!todo.empty()) {
    const spot s = todo.back();
    todo.pop_back();
    for (size_t axis = 0; axis < 3; ++axis) {
      lo[axis] = std::min(lo[axis], s[axis]);
      hi[axis] = std::max(hi[axis], s[axis]);
      for (const int32_t step : {-1, 1}) {
        spot next = s;
        next[axis] += step;
        if (seen.contains(next) || !has_block(map, {next[0], next[1]}, next[2]))
          continue;
        if (seen.size() == most)
          return std::nullopt;
        seen.insert(next);
        todo.push_back(next);
      }
    }
  }
  const cell_box box{{lo[0], lo[1]}, lo[2], {hi[0] - lo[0] + 1, hi[1] - lo[1] + 1, hi[2] - lo[2] + 1}};
  const size_t volume =
      static_cast<size_t>(box.size[0]) * static_cast<size_t>(box.size[1]) * static_cast<size_t>(box.size[2]);
  return volume == seen.size() ? std::optional(box) : std::nullopt;
}

std::optional<placed_building> building_for_blocks(const tilemap_component& map, const tileset_asset& tileset,
    const tile_brush& brush, tile_coord cell, int32_t level, int32_t seed) {
  const tile_group* group = building_brush(tileset, brush);
  if (!group)
    return std::nullopt;
  const auto& b = group->box;
  const auto box = block_out_at(
      map, cell, level, static_cast<size_t>(b[0]) * static_cast<size_t>(b[1]) * static_cast<size_t>(b[2]));
  if (!box)
    return std::nullopt;
  for (const int turns : {brush.turns + 0, brush.turns + 1}) {
    const placed_building fit =
        make_building(*group, box->at, box->level, turns, pick_variant(*group, brush.variant, box->at, seed));
    if (fit.size == box->size)
      return fit;
  }
  return std::nullopt;
}

std::vector<placed_building> buildings_in_area(const building_index& placed, const tileset_asset& tileset,
    const tile_brush& brush, tile_coord a, tile_coord b, int32_t level, int32_t seed) {
  std::vector<placed_building> out;
  const tile_group* group = building_brush(tileset, brush);
  if (!group)
    return out;
  const auto size = make_building(*group, a, level, brush.turns).size;
  const tile_coord last{std::max(a.x, b.x), std::max(a.y, b.y)};
  for (int32_t y = std::min(a.y, b.y); y + size[1] - 1 <= last.y; y += size[1])
    for (int32_t x = std::min(a.x, b.x); x + size[0] - 1 <= last.x && out.size() < 4096; x += size[0]) {
      const tile_coord at{x, y};
      const placed_building one =
          make_building(*group, at, level, brush.turns, pick_variant(*group, brush.variant, at, seed));
      if (!building_blocked(placed, one))
        out.push_back(one);
    }
  return out;
}

std::vector<std::string> drawn_directions(
    const tileset_asset& tileset, const atlas_asset& atlas, const tile_group& group, view_pitch pitch) {
  std::vector<std::string> out;
  const tile_def* tile = group.variants.empty() ? nullptr : tileset.tile(group.variants[0][0]);
  if (!tile)
    return out;
  const auto& pictures = tileset.pictures_of(*tile, atlas, pitch);
  const int turn = view_turn(heading_for(view_heading::north, pitch));
  for (int turns = 0; turns < 4; ++turns)
    if (const auto slot = static_cast<size_t>(direction_slot(building_front(turns), turn)); pictures.first[slot] >= 0)
      out.emplace_back(kDirectionNames[slot]);
  return out;
}

// ── Guides ───────────────────────────────────────────────────────────────────

std::vector<building_guide> building_guides(const tile_group& group, const tileset_grid& grid, view_pitch pitch) {
  std::vector<building_guide> out;
  const bool isometric = pitch == view_pitch::isometric;
  if (pitch == view_pitch::side || (isometric && !grid.isometric_width))
    return out;
  const view_heading heading = heading_for(view_heading::north, pitch);
  const auto half = static_cast<float>(grid.isometric_width) * 0.5f;
  // Heights are not foreshortened: a level is a cell high.
  const float rise = isometric ? half * std::sqrt(2.0f) : grid.tile_size.x;
  for (int turns = 0; turns < 4; ++turns) {
    const auto size = make_building(group, {}, 0, turns).size;
    const auto w = static_cast<float>(size[0]), d = static_cast<float>(size[1]), h = static_cast<float>(size[2]);
    building_guide g;
    const int slot = direction_slot(building_front(turns), view_turn(heading));
    g.direction = kDirectionNames[static_cast<size_t>(slot)];
    // From the north-west cell corner on the ground to pixels, before the
    // whole is moved into the picture.
    const auto at = [&](float x, float y, float z) {
      return isometric ? vec2{(x - y) * half, (x + y) * half * 0.5f - z * rise}
                       : vec2{x * grid.tile_size.x, y * grid.tile_size.x - z * rise};
    };
    const vec2 near = isometric ? at(w, d, 0.0f) : at(w * 0.5f, d, 0.0f);
    const float left = at(0.0f, d, 0.0f).x, right = at(w, 0.0f, 0.0f).x, top = at(0.0f, 0.0f, h).y;
    g.width = static_cast<int32_t>(std::lround(right - left));
    g.height = static_cast<int32_t>(std::ceil(near.y - top - 1e-3f));
    const vec2 move{-left, static_cast<float>(g.height) - near.y};
    g.pivot = {static_cast<int32_t>(std::lround(near.x + move.x)), g.height};
    guide_canvas canvas{g};
    // The box's visible edges, then lighter the cells on its visible faces.
    constexpr std::array<uint8_t, 4> kEdge{214, 20, 90, 255}, kCell{214, 20, 90, 96};
    const auto draw = [&](std::array<float, 3> a, std::array<float, 3> b, bool edge) {
      canvas.line(at(a[0], a[1], a[2]) + move, at(b[0], b[1], b[2]) + move, edge ? kEdge : kCell);
    };
    for (int32_t x = 0; x <= size[0]; ++x) {
      const auto fx = static_cast<float>(x);
      const bool edge = x == 0 || x == size[0];
      draw({fx, 0.0f, h}, {fx, d, h}, edge);
      draw({fx, d, 0.0f}, {fx, d, h}, edge);
    }
    for (int32_t y = 0; y <= size[1]; ++y) {
      const auto fy = static_cast<float>(y);
      const bool edge = y == 0 || y == size[1];
      draw({0.0f, fy, h}, {w, fy, h}, edge);
      if (isometric)
        draw({w, fy, 0.0f}, {w, fy, h}, edge);
    }
    for (int32_t z = 0; z < size[2]; ++z) {
      const auto fz = static_cast<float>(z);
      draw({0.0f, d, fz}, {w, d, fz}, z == 0);
      if (isometric)
        draw({w, 0.0f, fz}, {w, d, fz}, z == 0);
    }
    out.push_back(std::move(g));
  }
  return out;
}

std::vector<std::filesystem::path> export_building_guides(
    const std::filesystem::path& dir, const tileset_definition& tileset, const std::string& name) {
  std::vector<std::filesystem::path> written;
  for (const tile_group& group : tileset.groups) {
    if (group.kind != tile_group_kind::Building || (!name.empty() && group.name != name))
      continue;
    for (const view_pitch pitch : {view_pitch::isometric, view_pitch::top})
      for (building_guide& g : building_guides(group, tileset.grid, pitch)) {
        const std::filesystem::path file = dir / "buildings" / (group.name + "-" + g.direction + ".png");
        std::filesystem::create_directories(file.parent_path());
        toolchains::thumbnail_image image;
        image.width = g.width;
        image.height = g.height;
        image.rgba = std::move(g.rgba);
        if (!toolchains::write_thumbnail_png(file, image))
          throw std::runtime_error("cannot write " + file.generic_string());
        written.push_back(file);
      }
  }
  return written;
}

// ── New building ─────────────────────────────────────────────────────────────

std::unique_ptr<editor_command> make_new_building_command(
    context& ctx, const std::string& path, const new_building& b, std::string& error) {
  error.clear();
  if (b.name.empty() || b.name.find_first_of("/\\") != std::string::npos) {
    error = "a building needs a name without slashes";
    return nullptr;
  }
  for (const int32_t edge : b.box)
    if (edge < 1 || edge > kMaxBuildingEdge) {
      error = "a building is 1 to " + std::to_string(kMaxBuildingEdge) + " cells along each edge";
      return nullptr;
    }
  const tileset_meta::source_info source = tileset_meta::classify(ctx, path);
  tileset_definition def;
  if (source.kind == tileset_meta::source_kind::None) {
    error = "the tileset has no source to write to";
    return nullptr;
  }
  if (!tileset_meta::load_definition(ctx, path, source, def, error))
    return nullptr;
  const auto named = [&](const auto& g) { return g.name == b.name; };
  if (std::any_of(def.groups.begin(), def.groups.end(), named)) {
    error = "the tileset already has a \"" + b.name + "\"";
    return nullptr;
  }
  const std::string what = "building " + b.name;
  std::unique_ptr<editor_command> command;
  if (source.kind == tileset_meta::source_kind::Generated) {
    command = make_tileset_meta_command(ctx, path, what, [&](tileset_meta::ojson& meta) {
      auto& list = meta["buildings"];
      if (list.is_null())
        list = tileset_meta::ojson::array();
      if (!list.is_array() || std::any_of(list.begin(), list.end(), [&](const auto& entry) {
            return entry.is_object() && entry.value("name", std::string{}) == b.name;
          })) {
        error = "the source already has a \"" + b.name + "\": wait for its bake";
        return false;
      }
      tileset_meta::ojson color = tileset_meta::ojson::array();
      for (const float c : b.color)
        color.push_back(std::round(static_cast<double>(c) * 1000.0) / 1000.0);
      list.push_back({{"name", b.name}, {"box", b.box}, {"color", std::move(color)}});
      return true;
    });
  } else {
    command = make_tileset_definition_command(ctx, path, what, [&](tileset_definition& to) {
      tile_group group;
      group.id = to.next_group_id++;
      group.name = b.name;
      group.kind = tile_group_kind::Building;
      group.box = b.box;
      group.color = b.color;
      tile_def tile;
      tile.id = to.next_tile_id++;
      tile.group = group.id;
      tile.image = b.name;
      group.variants = {{tile.id}};
      to.groups.push_back(std::move(group));
      to.tiles.push_back(std::move(tile));
      return true;
    });
  }
  if (!command && error.empty())
    error = "the tileset's source cannot be changed";
  return command;
}

} // namespace bdg::genie
