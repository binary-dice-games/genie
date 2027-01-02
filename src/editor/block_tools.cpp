// MIT License © 2026 Binary Dice Games
/// @file block_tools.cpp
#include "src/editor/block_tools.hpp"
#include "src/editor/editor_command.hpp"
#include "src/server/genie_context.hpp"
#include "src/toolchains/thumbnail.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

constexpr std::array<tile_face, 4> kSides{tile_face::south, tile_face::west, tile_face::north, tile_face::east};

/// Whether shape @p id starts out turned with the view: it rises toward a side,
/// like a ramp, or faces one.
bool follows_view(uint16_t id) {
  const auto& all = block_shape_catalogue();
  const auto it = std::find_if(all.begin(), all.end(), [&](const block_shape_info& s) { return s.id == id; });
  return it != all.end() && (std::string_view{it->group} == "Slopes" || std::string_view{it->group} == "Flat");
}

} // namespace

block_ref oriented_block(const block_brush& brush, view_heading heading) {
  block_ref block = brush.block;
  if (!brush.turned)
    block.turns = follows_view(block.shape) ? static_cast<uint8_t>(quarter_heading(heading)) : uint8_t{0};
  return block;
}

void turn_block_brush(editor_manager& em, int quarters) {
  block_brush brush = em.current_block_brush();
  brush.block = oriented_block(brush, em.view_direction());
  brush.block.turns = static_cast<uint8_t>((brush.block.turns + quarters) & 3);
  brush.turned = true;
  em.set_block_brush(brush);
}

block_ref placed_block(
    const tilemap_component& map, tile_coord cell, int32_t level, const block_ref& block, tile_face side) {
  block_ref out = block;
  if (!block.thin())
    return out;
  out.turns = 0;
  out.flipped = false;
  if (!out.shape)
    out.shape = block_side_bit(side);
  if (const block_ref there = map.block_at(cell, level); there.thin())
    out.shape = static_cast<uint16_t>(out.shape | there.shape);
  return out;
}

bool has_block(
    const tilemap_component& map, tile_coord cell, int32_t level, const tilemap_component::page_ref& page) {
  return !map.block_at(cell, level, page).thin() || map.thin_wall_sides(cell, level, page) ||
      is_ramp(map.ramp_at(cell, level, page));
}

block_ref shown_block(
    const tilemap_component& map, tile_coord cell, int32_t level, const tilemap_component::page_ref& page) {
  block_ref out = map.block_at(cell, level, page);
  if (const tile_face ramp = map.ramp_at(cell, level, page); is_ramp(ramp))
    out = {ramp_shape_id(), ramp_turns_of(ramp), false, out.collision, out.color};
  return out;
}

std::vector<block_slot> block_slots(
    const tilemap_component& map, tile_coord cell, int32_t level, const tilemap_component::page_ref& page) {
  std::vector<block_slot> out;
  if (!has_block(map, cell, level, page))
    return out;
  const block_ref block = shown_block(map, cell, level, page);
  const uint8_t panels = block.thin() ? map.thin_wall_sides(cell, level, page) : uint8_t{0};
  const block_shape* shape = block.thin() ? nullptr : &shape_of(block);
  // Whether the block of a neighbour hides side `side` (`covers` bits) of its
  // cell: as drawing decides it, one without a color may show through.
  const auto fills = [&](tile_coord c, int32_t z, uint8_t side) {
    const block_ref b = map.block_at(c, z, page);
    return b.color && !b.thin() && b.shape != ramp_shape_id() && (shape_of(b).covers & side);
  };
  // Whether every face that shows `side` lies on that side of the cell.
  const auto flush = [&](tile_face side, uint8_t bit) {
    if (!shape)
      return true;
    for (const auto& part : shape->parts)
      for (const block_face& f : part)
        if (f.side == side && !(f.on & bit))
          return false;
    return true;
  };
  const auto add = [&](tile_face side, face_ref at, bool covered) {
    const int32_t id = map.get_tile(cell, page, at) & kTileIdMask;
    out.push_back({side, at, id == kSolidRampTile ? 0 : id, covered});
  };
  if (shape && (shape->shows & kCoversTop)) {
    const tile_face ramp = map.ramp_at(cell, level, page);
    const bool covered = flush(tile_face::floor, kCoversTop) && fills(cell, level + 1, kCoversBottom);
    if (is_ramp(ramp))
      add(tile_face::floor, {ramp, level}, covered);
    else
      add(tile_face::floor, {tile_face::floor, level + 1}, covered || is_ramp(map.ramp_at(cell, level + 1, page)));
  }
  for (const tile_face side : kSides) {
    const uint8_t bit = block_side_bit(side);
    if (!((shape ? shape->shows : panels) & bit))
      continue;
    const tile_coord step = ramp_rise_step(ramp_toward(side));
    add(side, {side, level},
        flush(side, bit) && fills({cell.x + step.x, cell.y + step.y}, level, block_side_bit(opposite_side(side))));
  }
  return out;
}

bool shape_turns(uint16_t id) {
  const block_ref block{id};
  if (block.thin() || shape_of(block).faces_view)
    return false;
  // It looks the same turned if its corners fall on each other.
  const auto corners = [&](uint8_t turns) {
    std::set<std::tuple<long, long, long>> out;
    for (const auto& part : shape_of({id, turns}).parts)
      for (const block_face& f : part)
        for (const vec3& p : f.p)
          out.insert({std::lround(p.x * 1000.0f), std::lround(p.y * 1000.0f), std::lround(p.z * 1000.0f)});
    return out;
  };
  return corners(0) != corners(1);
}

std::optional<uint8_t> repainted_turns(
    const tilemap_component& map, tile_coord cell, int32_t level, const block_ref& block) {
  const block_ref there = shown_block(map, cell, level);
  if (there.shape != block.shape || there.flipped != block.flipped || !shape_turns(block.shape))
    return std::nullopt;
  return static_cast<uint8_t>((there.turns + 1) & 3);
}

std::vector<face_ref> block_write_faces(int32_t level) {
  std::vector<face_ref> out{{tile_face::floor, level + 1}};
  for (int face = 0; face <= static_cast<int>(tile_face::block); ++face)
    out.push_back({static_cast<tile_face>(face), level});
  return out;
}

void apply_block_write(tilemap_component& map, const block_write& write) {
  if (!write.erase) {
    map.set_blocks({write.cell}, write.level, write.block);
    return;
  }
  const block_ref there = map.block_at(write.cell, write.level);
  if (!there.thin() && (shape_of(there).shows & kCoversTop))
    map.set_tiles({write.cell}, {0}, std::nullopt, {tile_face::floor, write.level + 1});
  for (const tile_face side : kSides)
    map.set_tiles({write.cell}, {0}, std::nullopt, {side, write.level});
  map.set_blocks({write.cell}, write.level, {});
}

std::vector<tile_coord> connected_blocks(const tilemap_component& map, tile_coord start, int32_t level) {
  if (!has_block(map, start, level))
    return {};
  const auto what = [&](tile_coord c) {
    return std::tuple{pack_block(map.block_at(c, level)), map.thin_wall_sides(c, level), map.ramp_at(c, level)};
  };
  const auto same = what(start);
  std::set<std::pair<int32_t, int32_t>> seen{{start.x, start.y}};
  std::vector<tile_coord> out{start};
  for (size_t i = 0; i < out.size() && out.size() < 4096; ++i)
    for (const tile_coord d : {tile_coord{1, 0}, tile_coord{-1, 0}, tile_coord{0, 1}, tile_coord{0, -1}}) {
      const tile_coord next{out[i].x + d.x, out[i].y + d.y};
      if (what(next) == same && seen.insert({next.x, next.y}).second)
        out.push_back(next);
    }
  return out;
}

std::optional<size_t> commit_surface_writes(
    context& gs, const object_ref& target, const std::string& page, const surface_tiles& old) {
  object* obj = resolve_object(gs, target);
  auto* map = obj ? obj->component_as<tilemap_component>() : nullptr;
  if (!map)
    return std::nullopt;
  struct change {
    std::vector<int32_t> cells, old_ids, new_ids;
  };
  std::map<std::pair<int32_t, int32_t>, change> surfaces; // (level, face)
  std::set<std::pair<int32_t, int32_t>> changed;
  for (const auto& [key, old_id] : old) {
    const auto [level, face, x, y] = key;
    const int32_t now = map->get_tile({x, y}, page, {static_cast<tile_face>(face), level});
    if (now == old_id)
      continue;
    changed.insert({x, y});
    change& c = surfaces[{level, face}];
    c.cells.insert(c.cells.end(), {x, y});
    c.old_ids.push_back(old_id);
    c.new_ids.push_back(now);
  }
  if (surfaces.empty())
    return 0;
  // Writing a ramp tile may drop the ramp's block: blocks go back last both
  // ways, undone and redone.
  constexpr auto kBlock = static_cast<int32_t>(tile_face::block);
  std::vector<std::pair<std::pair<int32_t, int32_t>, change>> steps;
  for (const auto& s : surfaces)
    if (s.first.second == kBlock)
      steps.push_back(s);
  const bool blocks = !steps.empty();
  steps.insert(steps.end(), surfaces.begin(), surfaces.end());
  const bool buildings = std::any_of(surfaces.begin(), surfaces.end(),
      [](const auto& s) { return is_building(static_cast<tile_face>(s.first.second)); });
  const bool grouped =
      gs.editor_manager->begin_group(buildings ? "Paint buildings" : blocks ? "Paint blocks" : "Paint walls");
  bool done = true;
  for (const auto& [surface, c] : steps) {
    const auto params = [&, &where = surface, &cells = c.cells](const std::vector<int32_t>& ids) {
      dynamic p;
      p["cells"_key] = cells;
      p["ids"_key] = ids;
      p["page"_key] = page;
      p["face"_key] = std::string{tile_face_name(static_cast<tile_face>(where.second))};
      p["level"_key] = where.first;
      return p;
    };
    done = gs.editor_manager->execute(gs, std::make_unique<call_method_command>(target, "set_tiles"_key,
                                              params(c.new_ids), "set_tiles"_key, params(c.old_ids),
                                              "TilemapComponent"_key)) &&
        done;
  }
  if (grouped)
    gs.editor_manager->end_group();
  if (done)
    return changed.size();
  for (auto it = steps.rbegin(); it != steps.rend(); ++it)
    map->set_tiles(unpack_cells(it->second.cells), it->second.old_ids, page,
        {static_cast<tile_face>(it->first.second), it->first.first});
  return std::nullopt;
}

std::vector<std::filesystem::path> export_block_guides(const std::filesystem::path& dir, int32_t size) {
  size = std::clamp(size, 8, 1024);
  std::vector<std::filesystem::path> written;
  const auto write = [&](const char* shape, const block_ref& block, tile_face side) {
    if (block_guide_lines(block, side).empty())
      return;
    const std::filesystem::path file =
        dir / shape / (std::string{side == tile_face::floor ? "top" : tile_face_name(side)} + ".png");
    std::filesystem::create_directories(file.parent_path());
    toolchains::thumbnail_image image;
    image.width = image.height = size;
    image.rgba = block_guide_pixels(block, side, size);
    if (!toolchains::write_thumbnail_png(file, image))
      throw std::runtime_error("cannot write " + file.generic_string());
    written.push_back(file);
  };
  for (const tile_face side : kSides)
    write("thin_wall", {block_side_bit(side)}, side);
  for (const block_shape_info& shape : block_shape_catalogue())
    if (shape.id != ramp_shape_id()) // the Wedge's
      for (const tile_face side : {tile_face::floor, kSides[0], kSides[1], kSides[2], kSides[3]})
        write(shape.name, {shape.id}, side);
  return written;
}

} // namespace bdg::genie
