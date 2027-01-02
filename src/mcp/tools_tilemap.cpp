// MIT License © 2026 Binary Dice Games
/// @file tools_tilemap.cpp
/// @brief MCP tools `paint_tiles` (spec/30_tilemaps/DESIGN.md section 5.5),
///        and the block tools `get_tilemap`, `get_tilemap_cells`,
///        `paint_blocks`, `paint_block_faces`, `list_block_shapes` and
///        `export_block_guides` (spec/71_block_shapes/DESIGN.md section 8),
///        and `place_buildings`, `remove_buildings` and
///        `export_building_guides` (spec/75_buildings/DESIGN.md section 7.3).

#include "src/assets/asset_manager.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/editor/block_tools.hpp"
#include "src/editor/building_tools.hpp"
#include "src/editor/editor_command.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/scene_path.hpp"
#include "src/mcp/tool_helpers.hpp"
#include "src/mcp/tool_registry.hpp"
#include "src/scene/building_index.hpp"
#include "src/scene/object.hpp"
#include "src/scene/tile_autotile.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/server/genie_context.hpp"
#include "src/sketch/sketch_palette.hpp"

#include <algorithm>
#include <array>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace bdg::genie::mcp {

using namespace bdg::bison;

namespace {

json obj_schema(json props, std::vector<std::string> required) {
  json s = {{"type", "object"}, {"properties", std::move(props)}};
  if (!required.empty())
    s["required"] = required;
  return s;
}

const json kObjectAddr = {{"description", "Object id (integer) or {\"scene\": name, \"id\": n}."},
    {"oneOf", json::array({json{{"type", "integer"}}, json{{"type", "object"}}})}};

/// @brief The cells @p a names: `rect` [x0, y0, x1, y1] (inclusive) or
///        `cells` [[x, y], ...].
std::vector<tile_coord> parse_cells(const json& a) {
  std::vector<tile_coord> cells;
  if (a.contains("rect")) {
    const json& r = a["rect"];
    if (!r.is_array() || r.size() != 4)
      throw tool_error("invalid_argument", "'rect' must be [x0, y0, x1, y1]");
    int32_t x0 = r[0], y0 = r[1], x1 = r[2], y1 = r[3];
    if (std::abs(static_cast<int64_t>(x1) - x0) * std::abs(static_cast<int64_t>(y1) - y0) > 1 << 20)
      throw tool_error("invalid_argument", "'rect' is too large");
    for (int32_t y = std::min(y0, y1); y <= std::max(y0, y1); ++y)
      for (int32_t x = std::min(x0, x1); x <= std::max(x0, x1); ++x)
        cells.push_back({x, y});
  } else if (a.contains("cells")) {
    for (const json& c : a["cells"]) {
      if (!c.is_array() || c.size() != 2)
        throw tool_error("invalid_argument", "'cells' entries must be [x, y]");
      cells.push_back({c[0].get<int32_t>(), c[1].get<int32_t>()});
    }
  } else {
    throw tool_error("invalid_argument", "give 'rect' or 'cells'");
  }
  return cells;
}

/// @brief The id of the tile @p tile names: its id, or its image (or
///        animation) in the atlas.
int32_t tile_id(const tileset_asset& ts, const json& tile) {
  if (tile.is_number_integer()) {
    const int32_t id = tile;
    if (!ts.tile(id))
      throw tool_error("not_found", "the tileset has no tile " + std::to_string(id),
          "list the tileset's tiles with get_asset");
    return id;
  }
  if (!tile.is_string())
    throw tool_error("invalid_argument", "'tile' must be a tile's id or name");
  const std::string name = tile;
  std::vector<int32_t> ids;
  for (const tile_def& t : ts.definition().tiles)
    if ((t.image.empty() ? t.animation : t.image) == name)
      ids.push_back(t.id);
  if (ids.empty())
    throw tool_error("not_found", "the tileset has no tile '" + name + "'", "list the tileset's tiles with get_asset");
  if (ids.size() > 1)
    throw tool_error("invalid_argument", "several tiles show '" + name + "': give an id", "ids: " + json(ids).dump());
  return ids.front();
}

/// @brief The view from which wall face @p face is seen.
view_heading heading_facing(tile_face face) {
  return face == tile_face::north ? view_heading::south
      : face == tile_face::east   ? view_heading::west
      : face == tile_face::west   ? view_heading::east
                                  : view_heading::north;
}

/// @brief `paint_tiles` on a wall face: the exact 'tile', a terrain 'group''s
///        full tile, a stamp 'group' rising from 'level', a block stamp on
///        'level' whatever the face, or 'erase'; one undo step.
json paint_wall_tiles(tool_context& tc, const json& a, const object_ref& ref, tilemap_component& map,
    const tileset_asset& ts, const std::vector<tile_coord>& cells, face_ref at, const std::string& page) {
  const view_heading heading = heading_facing(at.face);
  const bool erase = a.value("erase", false);
  const tile_group* group = !erase && a.contains("group") ? ts.group(a["group"].get<int32_t>()) : nullptr;
  std::vector<wall_write> writes;
  // With "depth", the cells are [column, level] on the faces of that row or
  // column of blocks, as a side view shows them (spec/55_side_view).
  const bool side = a.contains("depth");
  if (side && is_floor_like(at.face))
    throw tool_error("invalid_argument", "with 'depth', 'face' must be north, south, east or west");
  const bool sideways = heading == view_heading::east || heading == view_heading::west;
  const tile_coord step = wall_run_step(heading);
  auto block_of = [&](int32_t column) {
    tile_coord c{column * step.x, column * step.y};
    (sideways ? c.x : c.y) = a["depth"].get<int32_t>();
    return c;
  };
  if (side) {
    auto face_of = [&](tile_coord p) {
      return std::pair<tile_coord, face_ref>{block_of(p.x), {at.face, p.y}};
    };
    auto add = [&](tile_coord p, int32_t id) { writes.push_back({block_of(p.x), {at.face, p.y}, id}); };
    if (erase) {
      for (tile_coord p : cells)
        add(p, 0);
    } else if (a.contains("tile")) {
      const int32_t id = tile_id(ts, a["tile"]);
      for (tile_coord p : cells)
        add(p, id);
    } else if (group && group->kind == tile_group_kind::Terrain) {
      const paint_result painted = paint_plane_terrain(map, ts, cells, group->id, map.seed(), face_of);
      for (size_t i = 0; i < painted.cells.size(); ++i)
        add(painted.cells[i], painted.ids[i]);
    } else if (group) {
      for (tile_coord p : cells)
        for (const wall_write& w :
            place_wall_stamp(ts, block_of(p.x), heading, group->id, a.value("variant", -1), map.seed(), {}, p.y))
          writes.push_back(w);
    } else {
      throw tool_error("invalid_argument", "give 'group', 'tile' or 'erase'");
    }
  } else if (!erase && a.contains("tile")) {
    const int32_t id = tile_id(ts, a["tile"]);
    for (tile_coord c : cells)
      writes.push_back({c, at, id});
  } else if (group && group->kind == tile_group_kind::Terrain) {
    const std::vector<int32_t> full(kTileVertices, group->id);
    for (tile_coord c : cells)
      writes.push_back({c, at, pick_weighted(ts.candidates(full), c, map.seed())});
  } else if (group) {
    if (is_floor_like(at.face) && !group->block_depth)
      throw tool_error("invalid_argument", "stamps cannot be painted on a raised floor or a ramp");
    for (tile_coord c : cells)
      for (wall_write w : place_wall_stamp(ts, c, heading, group->id, a.value("variant", -1), map.seed())) {
        w.at.level += at.level;
        writes.push_back(w);
      }
  } else if (erase) {
    for (tile_coord c : cells)
      writes.push_back({c, at, 0});
  } else {
    throw tool_error("invalid_argument", "give 'group', 'tile' or 'erase'");
  }
  if (erase && !a.value("single_piece", false))
    writes = with_whole_blocks(map, ts, std::move(writes));
  const size_t covered = std::erase_if(writes, [&](const wall_write& w) { // what a building covers it owns
    const placed_building* b = w.value ? map.buildings(&ts, page).at(w.cell, w.at.level) : nullptr;
    return b && !(w.at.face == tile_face::floor && w.at.level == b->level);
  });

  // A floor or ramp replaces the cell's other floor and ramps on its level
  // (spec/54_tilemap_levels DESIGN 3.1): clear them first, as undoable steps.
  std::vector<wall_write> clears;
  for (const wall_write& w : writes)
    if (w.value && is_floor_like(w.at.face))
      for (tile_face other : {tile_face::floor, tile_face::ramp_south, tile_face::ramp_west, tile_face::ramp_north,
               tile_face::ramp_east})
        if (other != w.at.face && map.get_tile(w.cell, page, {other, w.at.level}))
          clears.push_back({w.cell, {other, w.at.level}, 0});
  struct change {
    std::vector<tile_coord> cells;
    std::vector<int32_t> ids, old_ids;
  };
  // Keyed (clear first, face, level); old ids are read before any write.
  std::map<std::tuple<int, int32_t, int32_t>, change> changes;
  for (const auto* list : {&clears, &writes})
    for (const wall_write& w : *list) {
      const int32_t old_id = map.get_tile(w.cell, page, w.at);
      if (old_id == w.value)
        continue;
      change& c = changes[{list == &clears ? 0 : 1, static_cast<int32_t>(w.at.face), w.at.level}];
      c.cells.push_back(w.cell);
      c.ids.push_back(w.value);
      c.old_ids.push_back(old_id);
    }
  size_t changed = 0;
  const bool grouped = changes.size() > 1 && tc.em.begin_group("Paint walls");
  for (const auto& [key, change] : changes) {
    const auto [phase, face, level] = key;
    auto params = [&, &cells_of = change.cells, f = face, lvl = level](const std::vector<int32_t>& ids) {
      dynamic p;
      p["cells"_key] = pack_cells(cells_of);
      p["ids"_key] = ids;
      p["page"_key] = page;
      p["face"_key] = std::string{tile_face_name(static_cast<tile_face>(f))};
      p["level"_key] = lvl;
      return p;
    };
    if (!tc.em.execute(tc.ctx, std::make_unique<call_method_command>(ref, "set_tiles"_key, params(change.ids),
                                   "set_tiles"_key, params(change.old_ids), "TilemapComponent"_key)))
      throw tool_error("wrong_state", "the layer is locked; unlock it first");
    if (phase == 1)
      changed += change.cells.size();
  }
  if (grouped)
    tc.em.end_group();
  json out = {{"id", ref.object_id.id}, {"changed", changed}, {"unresolved", json::array()}};
  if (covered)
    out["inside_buildings"] = covered;
  return out;
}

/// @brief The tilemap a call names, and the page of it.
struct map_target {
  object_ref ref;
  tilemap_component* map = nullptr;
  std::string page;
};

map_target require_map(tool_context& tc, const json& a) {
  auto sc = resolve_scene(tc, a);
  if (!a.contains("object"))
    throw tool_error("invalid_argument", "'object' is required");
  map_target out{parse_object_ref(tc, a["object"], sc), nullptr, {}};
  out.map = require_object(tc, out.ref).component_as<tilemap_component>();
  if (!out.map)
    throw tool_error("invalid_argument", "the object has no TilemapComponent");
  if (tc.ctx.asset_manager)
    out.map->resolved_tileset(*tc.ctx.asset_manager);
  out.page = a.value("page", out.map->active_page());
  if (!out.map->has_page(out.page))
    throw tool_error("not_found", "the tilemap has no page '" + out.page + "'");
  return out;
}

/// @brief The loaded tileset of @p map; null if it has none, or a broken one.
std::shared_ptr<tileset_asset> find_tileset(tool_context& tc, const tilemap_component& map) {
  if (!tc.ctx.asset_manager || map.tileset_path().empty())
    return nullptr;
  auto ts = std::dynamic_pointer_cast<tileset_asset>(
      tc.ctx.asset_manager->load_sync(map.tileset_path(), "TilesetAsset"_key));
  return ts && ts->state() == "loaded"_key ? ts : nullptr;
}

std::shared_ptr<tileset_asset> require_tileset(tool_context& tc, const tilemap_component& map) {
  if (!tc.ctx.asset_manager || map.tileset_path().empty())
    throw tool_error("wrong_state", "the tilemap has no tileset");
  auto ts = find_tileset(tc, map);
  if (!ts)
    throw tool_error("not_found", "tileset '" + map.tileset_path() + "' could not be loaded");
  return ts;
}

/// @brief Makes a page active for an edit, then shows the former one again.
class page_guard {
 public:
  page_guard(tilemap_component& map, const std::string& page) : map_(map), former_(map.page()) { map.set_page(page); }
  ~page_guard() { map_.set_page(former_); }
  page_guard(const page_guard&) = delete;
  page_guard& operator=(const page_guard&) = delete;

 private:
  tilemap_component& map_;
  std::string former_;
};

json paint_tiles(tool_context& tc, const json& a) {
  const map_target target = require_map(tc, a);
  const object_ref& ref = target.ref;
  tilemap_component* const map = target.map;
  const std::string& page = target.page;
  const auto ts = require_tileset(tc, *map);
  const std::vector<tile_coord> cells = parse_cells(a);
  const page_guard restore{*map, page};
  // The other faces of a map's blocks (spec/53_view_directions), on a map
  // that takes them (spec/57_one_tilemap_model/DESIGN.md section 3.1).
  const std::string face_name = a.value("face", std::string{a.contains("depth") ? "south" : "floor"});
  const auto at = parse_face_ref(face_name.empty() ? "floor" : face_name, a.value("level", 0));
  if (!at)
    throw tool_error("invalid_argument", "'face' must be bottom, top, north, south, east, west or ramp_north, ramp_south, ramp_east, ramp_west");
  const tile_group* stamp = a.contains("group") && !a.value("erase", false) && !a.contains("tile")
      ? ts->group(a["group"].get<int32_t>())
      : nullptr;
  if (stamp && stamp->kind == tile_group_kind::Building)
    throw tool_error("invalid_argument", "'" + stamp->name + "' is a building", "place it with place_buildings");
  const bool block = stamp && stamp->block_depth;
  if (!at->is_default() || a.contains("depth") || block) {
    if (!map->takes_structure(ts.get()))
      throw tool_error("wrong_state", "this map takes floors of level 0 only (subdivided, or a tile sprite)");
    return paint_wall_tiles(tc, a, ref, *map, *ts, cells, *at, page);
  }
  paint_result r;
  if (a.value("erase", false)) {
    r = erase_cells(*map, *ts, cells, !a.value("single_piece", false));
  } else if (a.contains("tile")) {
    const int32_t id = tile_id(*ts, a["tile"]);
    for (tile_coord c : cells)
      if (map->get_tile(c) != id) {
        r.cells.push_back(c);
        r.ids.push_back(id);
      }
  } else if (a.contains("group")) {
    const int32_t id = a["group"];
    const tile_group* g = ts->group(id);
    if (!g)
      throw tool_error("not_found", "the tileset has no group " + std::to_string(id),
          "list the tileset's groups with get_asset");
    if (g->kind == tile_group_kind::Terrain) {
      r = paint_terrain(*map, *ts, cells, id, map->seed());
    } else {
      // A stamp at each cell (its anchor), applied in order.
      for (tile_coord c : cells) {
        paint_result one = place_stamp(*map, *ts, c, id, a.value("variant", -1), map->seed());
        r.cells.insert(r.cells.end(), one.cells.begin(), one.cells.end());
        r.ids.insert(r.ids.end(), one.ids.begin(), one.ids.end());
      }
    }
  } else {
    throw tool_error("invalid_argument", "give 'group', 'tile' or 'erase'");
  }

  // Net diff, first old id per cell, as one undoable set_tiles call.
  std::vector<tile_coord> order;
  std::vector<int32_t> old_ids;
  for (tile_coord c : r.cells)
    if (std::find(order.begin(), order.end(), c) == order.end()) {
      order.push_back(c);
      old_ids.push_back(map->get_tile(c));
    }
  apply_paint(*map, r);
  std::vector<int32_t> new_ids;
  for (tile_coord c : order)
    new_ids.push_back(map->get_tile(c));
  map->set_tiles(order, old_ids);  // the command's redo applies the change
  dynamic redo, undo;
  redo["cells"_key] = pack_cells(order);
  redo["ids"_key] = new_ids;
  redo["page"_key] = page;
  undo["cells"_key] = pack_cells(order);
  undo["ids"_key] = old_ids;
  undo["page"_key] = page;
  if (!order.empty() &&
      !tc.em.execute(tc.ctx, std::make_unique<call_method_command>(ref, "set_tiles"_key, std::move(redo),
                                 "set_tiles"_key, std::move(undo), "TilemapComponent"_key)))
    throw tool_error("wrong_state", "the layer is locked; unlock it first");
  json unresolved = json::array();
  for (tile_coord c : r.unresolved)
    unresolved.push_back({c.x, c.y});
  return {{"id", ref.object_id.id}, {"changed", order.size()}, {"unresolved", unresolved}};
}

// ── Blocks (spec/71_block_shapes) ────────────────────────────────────────────

/// @brief The block @p a describes, without a thin wall's default sides.
block_ref parse_block(const json& a) {
  const std::string shape = a.value("shape", "cube");
  const auto id = parse_block_shape(shape);
  if (!id)
    throw tool_error("invalid_argument", "there is no block shape '" + shape + "'", "see list_block_shapes");
  const auto collision = parse_block_collision(a.value("collision", "standard"));
  if (!collision)
    throw tool_error("invalid_argument", "'collision' must be standard, solid, from_tiles or none");
  const int color = a.value("color", 1);
  if (color < 0 || color >= kBlockColors)
    throw tool_error("invalid_argument", "'color' must be 0.." + std::to_string(kBlockColors - 1));
  block_ref b{*id, static_cast<uint8_t>(a.value("turns", 0) & 3), a.value("flipped", false), *collision,
      static_cast<uint8_t>(color)};
  if (!b.thin())
    return b;
  b.turns = 0;
  b.flipped = false;
  for (const json& name : a.value("sides", json::array({"south"}))) {
    const auto side = name.is_string() ? parse_tile_face(name.get<std::string>()) : std::nullopt;
    if (!side || !block_side_bit(*side))
      throw tool_error("invalid_argument", "'sides' takes north, south, east and west");
    b.shape |= block_side_bit(*side);
  }
  return b;
}

json paint_blocks(tool_context& tc, const json& a) {
  const map_target target = require_map(tc, a);
  const object_ref& ref = target.ref;
  tilemap_component* const map = target.map;
  const std::string& page = target.page;
  if (!map->takes_structure())
    throw tool_error("wrong_state", "this map takes no blocks (subdivided, or a tile sprite)");
  const bool erase = a.value("erase", false), recolor = a.value("recolor", false);
  const block_ref block = erase ? block_ref{} : parse_block(a);
  const std::vector<tile_coord> cells = parse_cells(a);
  const int32_t level = a.value("level", 0), height = a.value("height", 1);
  if (height < 1 || height > 256 || cells.size() * static_cast<size_t>(height) > 1u << 20)
    throw tool_error("invalid_argument", "'height' must be 1..256, and the volume at most 1048576 blocks");

  const page_guard restore{*map, page};
  surface_tiles old;
  size_t covered = 0;
  const building_index buildings = map->buildings(find_tileset(tc, *map).get(), page);
  for (int32_t z = level; z < level + height; ++z)
    for (const tile_coord c : cells) {
      if ((erase || recolor) && !has_block(*map, c, z))
        continue;
      if (!erase && buildings.at(c, z)) { // it owns its cells
        ++covered;
        continue;
      }
      block_write w{c, z, block, erase};
      if (recolor) {
        w.block = map->block_at(c, z);
        if (const tile_face ramp = map->ramp_at(c, z); is_ramp(ramp))
          w.block = {ramp_shape_id(), ramp_turns_of(ramp), false, w.block.collision};
        w.block.color = block.color;
      }
      for (const face_ref& at : block_write_faces(z))
        old.try_emplace({at.level, static_cast<int32_t>(at.face), c.x, c.y}, map->get_tile(c, std::nullopt, at));
      apply_block_write(*map, w);
    }
  const auto changed = commit_surface_writes(tc.ctx, ref, page, old);
  if (!changed)
    throw tool_error("wrong_state", "the layer is locked; unlock it first");
  json out = {{"id", ref.object_id.id}, {"changed", *changed}};
  if (covered)
    out["inside_buildings"] = covered;
  return out;
}

/// @brief The name tools use for block side @p side: its top is `floor`.
const char* side_name(tile_face side) {
  return side == tile_face::floor ? "top" : tile_face_name(side);
}

/// @brief The cells and blocks a call is about: `rect` or `cells`, `level` with
///        `height`, `shape` and `color`, each optional.
struct block_filter {
  std::optional<std::array<int32_t, 4>> rect;
  std::optional<std::set<std::pair<int32_t, int32_t>>> cells;
  std::optional<std::pair<int32_t, int32_t>> levels; ///< First and last.
  std::optional<uint16_t> shape;
  std::optional<int> color;

  explicit block_filter(const json& a) {
    if (a.contains("rect")) {
      const json& r = a["rect"];
      if (!r.is_array() || r.size() != 4)
        throw tool_error("invalid_argument", "'rect' must be [x0, y0, x1, y1]");
      const int32_t x0 = r[0], y0 = r[1], x1 = r[2], y1 = r[3];
      rect = {std::min(x0, x1), std::min(y0, y1), std::max(x0, x1), std::max(y0, y1)};
    } else if (a.contains("cells")) {
      cells.emplace();
      for (const tile_coord c : parse_cells(a))
        cells->insert({c.x, c.y});
    }
    const int32_t height = a.value("height", 1);
    if (height < 1 || height > 256)
      throw tool_error("invalid_argument", "'height' must be 1..256");
    if (a.contains("level"))
      levels = {a["level"].get<int32_t>(), a["level"].get<int32_t>() + height - 1};
    else if (a.contains("height"))
      throw tool_error("invalid_argument", "'height' needs a 'level' to start from");
    if (a.contains("shape")) {
      shape = parse_block_shape(a["shape"].get<std::string>());
      if (!shape)
        throw tool_error("invalid_argument", "there is no block shape '" + a["shape"].get<std::string>() + "'",
            "see list_block_shapes");
    }
    if (a.contains("color"))
      color = a["color"].get<int>();
  }

  bool has_level(int32_t level) const { return !levels || (level >= levels->first && level <= levels->second); }
  bool has_cell(tile_coord c) const {
    return rect ? c.x >= (*rect)[0] && c.y >= (*rect)[1] && c.x <= (*rect)[2] && c.y <= (*rect)[3]
                : !cells || cells->count({c.x, c.y});
  }
  bool picks_blocks() const { return shape || color; }
  /// @brief Whether a cell of @p b is one of them.
  bool touches(const placed_building& b) const {
    for (int32_t z = b.level; z < b.level + b.size[2]; ++z)
      for (int32_t y = b.at.y; has_level(z) && y < b.at.y + b.size[1]; ++y)
        for (int32_t x = b.at.x; x < b.at.x + b.size[0]; ++x)
          if (has_cell({x, y}))
            return true;
    return false;
  }
  bool has_block(const block_ref& b) const {
    return (!shape || (b.thin() ? *shape == 0 : b.shape == *shape)) && (!color || b.color == *color);
  }
};

/// @brief What a cell holds on one level.
struct cell_content {
  tile_coord cell;
  int32_t level = 0;
  std::optional<block_ref> block;
  std::vector<block_slot> slots; ///< Of the block.
  int32_t floor = 0;             ///< The floor tile that is not the top of the block below.

  bool unpainted() const {
    return std::any_of(slots.begin(), slots.end(), [](const block_slot& s) { return !s.tile && !s.covered; });
  }
};

/// @brief Visits what page @p page holds within @p filter: levels from the lowest,
///        cells row by row.
void for_each_content(const tilemap_component& map, const std::string& page, const block_filter& filter,
    const std::function<void(const cell_content&)>& fn) {
  // Chunk rows first, so that whole rows of cells can be visited in order.
  std::map<int32_t, std::map<int32_t, std::set<int32_t>>> chunks; // level, cy, cx
  for (const face_ref& at : map.filled(page))
    if (filter.has_level(at.level))
      for (const tile_coord c : map.chunk_coords(page, at))
        chunks[at.level][c.y].insert(c.x);
  for (const auto& [level, rows] : chunks)
    for (const auto& [cy, columns] : rows)
      for (int32_t y = cy * kTileChunkSize; y < (cy + 1) * kTileChunkSize; ++y)
        for (const int32_t cx : columns)
          for (int32_t x = cx * kTileChunkSize; x < (cx + 1) * kTileChunkSize; ++x) {
            cell_content out{{x, y}, level, std::nullopt, {}, 0};
            if (!filter.has_cell(out.cell))
              continue;
            if (has_block(map, out.cell, level, page)) {
              out.block = shown_block(map, out.cell, level, page);
              out.slots = block_slots(map, out.cell, level, page);
            }
            if (filter.picks_blocks() && !(out.block && filter.has_block(*out.block)))
              continue;
            out.floor = map.get_tile(out.cell, page, {tile_face::floor, level}) & kTileIdMask;
            if (out.floor)
              for (const block_slot& s : block_slots(map, out.cell, level - 1, page))
                if (s.at == face_ref{tile_face::floor, level})
                  out.floor = 0;
            if (out.block || out.floor)
              fn(out);
          }
}

/// @brief The word a person would use for block color @p c, by its hue.
const char* block_color_name(const color3& c) {
  const float high = std::max({c.r, c.g, c.b}), chroma = high - std::min({c.r, c.g, c.b});
  const float saturation = high > 0.0f ? chroma / high : 0.0f;
  if (saturation < 0.2f)
    return high > 0.9f ? "white" : high < 0.15f ? "black" : "gray";
  float hue = high == c.r ? (c.g - c.b) / chroma
      : high == c.g       ? (c.b - c.r) / chroma + 2.0f
                          : (c.r - c.g) / chroma + 4.0f;
  hue = hue * 60.0f + (hue < 0.0f ? 360.0f : 0.0f);
  if (hue >= 15.0f && hue < 50.0f && (high < 0.65f || saturation < 0.6f))
    return high < 0.65f ? "brown" : "tan";
  constexpr std::pair<float, const char*> kNames[] = {{15.0f, "red"}, {45.0f, "orange"}, {70.0f, "yellow"},
      {165.0f, "green"}, {195.0f, "teal"}, {260.0f, "blue"}, {300.0f, "purple"}, {345.0f, "pink"}};
  for (const auto& [end, name] : kNames)
    if (hue < end)
      return name;
  return "red";
}

/// @brief A building of a map as tools list it.
json building_json(const placed_building& b) {
  json out = {{"name", b.group->name}, {"x", b.at.x}, {"y", b.at.y}, {"level", b.level},
      {"facing", building_facing_name(b.turns)}, {"size", b.size}};
  if (b.group->variants.size() > 1)
    out["variant"] = b.variant();
  return out;
}

json get_tilemap(tool_context& tc, const json& a) {
  const map_target target = require_map(tc, a);
  const object_ref& ref = target.ref;
  tilemap_component* const map = target.map;
  const std::string& page = target.page;
  const auto ts = find_tileset(tc, *map);
  struct level_info {
    std::array<int32_t, 4> bounds{};
    int64_t blocks = 0, floors = 0, unpainted = 0;
    std::map<std::string, int64_t> shapes, tiles;
  };
  std::map<int32_t, level_info> levels;
  std::map<int, int64_t> colors;
  for_each_content(*map, page, block_filter{json::object()}, [&](const cell_content& c) {
    auto [it, first] = levels.try_emplace(c.level);
    level_info& l = it->second;
    if (first)
      l.bounds = {c.cell.x, c.cell.y, c.cell.x, c.cell.y};
    l.bounds = {std::min(l.bounds[0], c.cell.x), std::min(l.bounds[1], c.cell.y), std::max(l.bounds[2], c.cell.x),
        std::max(l.bounds[3], c.cell.y)};
    l.floors += c.floor != 0;
    if (!c.block)
      return;
    ++l.blocks;
    ++l.shapes[block_shape_name(c.block->shape)];
    ++colors[c.block->color];
    for (const block_slot& s : c.slots) {
      if (s.tile)
        ++l.tiles[side_name(s.side)];
      else if (!s.covered)
        ++l.unpainted;
    }
  });
  json level_list = json::array();
  for (const auto& [level, l] : levels)
    level_list.push_back({{"level", level}, {"bounds", l.bounds}, {"blocks", l.blocks}, {"shapes", l.shapes},
        {"painted_faces", l.tiles}, {"unpainted_faces", l.unpainted}, {"floor_tiles", l.floors}});
  json color_list = json::array();
  const std::vector<color3> palette = map->block_colors();
  if (colors.count(0))
    color_list.push_back({{"color", 0}, {"blocks", colors[0]}});
  for (size_t i = 0; i < palette.size(); ++i) {
    const color4 c{palette[i].r, palette[i].g, palette[i].b, 1.0f};
    const int index = static_cast<int>(i) + 1;
    color_list.push_back({{"color", index}, {"hex", sketch_color_hex(c)}, {"name", block_color_name(palette[i])},
        {"blocks", colors.count(index) ? colors[index] : 0}});
  }
  std::map<std::string, int64_t> buildings;
  for (const placed_building& b : map->buildings(ts.get(), page).all())
    ++buildings[b.group->name];
  const vec2 cell = map->cell_size(ts.get());
  return {{"id", ref.object_id.id}, {"buildings", buildings}, {"tileset", map->tileset_path()}, {"tileset_loaded", ts != nullptr},
      {"cell_size", {cell.x, cell.y}}, {"takes_blocks", map->takes_structure(ts.get())}, {"page", page},
      {"pages", map->page_names()}, {"levels", std::move(level_list)}, {"block_colors", std::move(color_list)}};
}

json get_tilemap_cells(tool_context& tc, const json& a) {
  const map_target target = require_map(tc, a);
  const object_ref& ref = target.ref;
  tilemap_component* const map = target.map;
  const std::string& page = target.page;
  const block_filter filter{a};
  const bool unpainted = a.value("unpainted", false);
  const int64_t limit = a.value("limit", int64_t{200}), offset = a.value("offset", int64_t{0});
  if (limit < 1 || limit > 2000 || offset < 0)
    throw tool_error("invalid_argument", "'limit' must be 1..2000 and 'offset' not negative");

  // Cells that hold the same, by (level, y, x).
  std::vector<json> contents;
  std::map<std::string, size_t> known;
  std::map<std::tuple<int32_t, int32_t, int32_t>, size_t> cells;
  for_each_content(*map, page, filter, [&](const cell_content& c) {
    if (unpainted && !c.unpainted())
      return;
    json entry = json::object();
    if (c.block) {
      entry["shape"] = block_shape_name(c.block->shape);
      entry["color"] = c.block->color;
      if (c.block->turns)
        entry["turns"] = c.block->turns;
      if (c.block->flipped)
        entry["flipped"] = true;
      if (c.block->collision != block_collision::standard)
        entry["collision"] = block_collision_name(c.block->collision);
      json tiles = json::object(), covered = json::array();
      for (const block_slot& s : c.slots) {
        tiles[side_name(s.side)] = s.tile;
        if (s.covered)
          covered.push_back(side_name(s.side));
      }
      entry["tiles"] = std::move(tiles);
      if (!covered.empty())
        entry["covered"] = std::move(covered);
    }
    if (c.floor)
      entry["floor"] = c.floor;
    const auto [it, added] = known.try_emplace(entry.dump(), contents.size());
    if (added)
      contents.push_back(std::move(entry));
    cells[{c.level, c.cell.y, c.cell.x}] = it->second;
  });

  // Each rectangle grows to the right, then down, over equal cells.
  const auto same = [&](int32_t level, int32_t x, int32_t y, size_t what) {
    const auto it = cells.find({level, y, x});
    return it != cells.end() && it->second == what;
  };
  json entries = json::array();
  std::set<int32_t> used;
  int64_t total = 0;
  while (!cells.empty()) {
    const size_t what = cells.begin()->second;
    const int32_t level = std::get<0>(cells.begin()->first);
    const int32_t y0 = std::get<1>(cells.begin()->first), x0 = std::get<2>(cells.begin()->first);
    int32_t x1 = x0, y1 = y0;
    while (same(level, x1 + 1, y0, what))
      ++x1;
    const auto row = [&](int32_t y) {
      for (int32_t x = x0; x <= x1; ++x)
        if (!same(level, x, y, what))
          return false;
      return true;
    };
    while (row(y1 + 1))
      ++y1;
    for (int32_t y = y0; y <= y1; ++y)
      for (int32_t x = x0; x <= x1; ++x)
        cells.erase({level, y, x});
    if (total >= offset && total < offset + limit) {
      json entry = contents[what];
      entry["rect"] = {x0, y0, x1, y1};
      entry["level"] = level;
      if (entry.contains("floor"))
        used.insert(entry["floor"].get<int32_t>());
      if (entry.contains("tiles"))
        for (const json& id : entry["tiles"])
          used.insert(id.get<int32_t>());
      entries.push_back(std::move(entry));
    }
    ++total;
  }
  json names = json::object();
  if (const auto ts = find_tileset(tc, *map))
    for (const int32_t id : used)
      if (const tile_def* t = ts->tile(id)) {
        json tile = {{"name", t->image.empty() ? t->animation : t->image}};
        if (t->group)
          tile["group"] = t->group;
        names[std::to_string(id)] = std::move(tile);
      }
  json out = {{"id", ref.object_id.id}, {"page", page}, {"cells", std::move(entries)}, {"tile_names", std::move(names)},
      {"total", total}};
  if (!offset && !filter.picks_blocks() && !unpainted) {
    json buildings = json::array();
    for (const placed_building& b : map->buildings(find_tileset(tc, *map).get(), page).all())
      if (filter.touches(b))
        buildings.push_back(building_json(b));
    out["buildings"] = std::move(buildings);
  }
  if (offset + limit < total)
    out["next_offset"] = offset + limit;
  return out;
}

/// @brief The block sides 'faces' names, as `tile_face` bits.
unsigned parse_block_sides(const json& a) {
  const auto bit = [](tile_face side) { return 1u << static_cast<int>(side); };
  const unsigned sides =
      bit(tile_face::south) | bit(tile_face::west) | bit(tile_face::north) | bit(tile_face::east);
  unsigned out = 0;
  for (const json& name : a.value("faces", json::array({"top", "sides"}))) {
    const std::string face = name.is_string() ? name.get<std::string>() : "";
    const auto side = parse_tile_face(face);
    if (face == "sides")
      out |= sides;
    else if (face == "top")
      out |= bit(tile_face::floor);
    else if (side && block_side_bit(*side))
      out |= bit(*side);
    else
      throw tool_error("invalid_argument", "'faces' takes top, sides, north, south, east and west");
  }
  return out;
}

/// @brief Paints terrain @p group on @p faces, all on one plane of the map,
///        with transitions between them. A face the terrain has no exact tile
///        for is added to @p unresolved.
void paint_faces_terrain(const tilemap_component& map, const tileset_asset& ts, const std::vector<wall_write>& faces,
    int32_t group, std::vector<wall_write>& writes, json& unresolved) {
  // Plane coordinates: the column to the right and the row up, as seen from
  // outside the blocks.
  const wall_write& first = faces.front();
  const bool top = first.at.face == tile_face::floor;
  const tile_coord step = wall_run_step(heading_facing(first.at.face));
  const auto to_plane = [&](const wall_write& w) {
    return top ? tile_coord{w.cell.x, -w.cell.y}
               : tile_coord{w.cell.x * step.x + w.cell.y * step.y, w.at.level};
  };
  const auto face_of = [&](tile_coord p) -> std::pair<tile_coord, face_ref> {
    if (top)
      return {{p.x, -p.y}, first.at};
    return {{step.x ? p.x * step.x : first.cell.x, step.y ? p.x * step.y : first.cell.y}, {first.at.face, p.y}};
  };
  std::vector<tile_coord> cells;
  tile_coord lo = to_plane(first), hi = lo;
  for (const wall_write& w : faces) {
    const tile_coord p = cells.emplace_back(to_plane(w));
    lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
    hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
  }
  if ((int64_t{hi.x} - lo.x + 1) * (int64_t{hi.y} - lo.y + 1) > int64_t{1} << 21)
    throw tool_error("invalid_argument", "the blocks are too far apart for one terrain", "give a smaller 'rect'");
  const paint_result painted = paint_plane_terrain(map, ts, cells, group, map.seed(), face_of);
  for (size_t i = 0; i < painted.cells.size(); ++i) {
    const auto [cell, at] = face_of(painted.cells[i]);
    writes.push_back({cell, at, painted.ids[i]});
  }
  for (const tile_coord p : painted.unresolved) {
    const auto [cell, at] = face_of(p);
    unresolved.push_back(
        {{"cell", {cell.x, cell.y}}, {"level", at.level - (top ? 1 : 0)}, {"face", side_name(at.face)}});
  }
}

json paint_block_faces(tool_context& tc, const json& a) {
  const map_target target = require_map(tc, a);
  const object_ref& ref = target.ref;
  tilemap_component* const map = target.map;
  const std::string& page = target.page;
  const block_filter filter{a};
  const unsigned sides = parse_block_sides(a);
  const bool erase = a.value("erase", false), unpainted = a.value("unpainted", false),
             covered = a.value("covered", false);
  if (erase + a.contains("tile") + a.contains("group") != 1)
    throw tool_error("invalid_argument", "give one of 'group', 'tile' or 'erase'");
  const auto ts = erase ? nullptr : require_tileset(tc, *map);
  int32_t id = 0;
  if (!erase && a.contains("tile"))
    id = tile_id(*ts, a["tile"]);
  const tile_group* terrain = nullptr;
  if (!erase && a.contains("group")) {
    terrain = ts->group(a["group"].get<int32_t>());
    if (!terrain)
      throw tool_error("not_found", "the tileset has no group " + a["group"].dump(),
          "list the tileset's groups with get_asset");
    if (terrain->kind != tile_group_kind::Terrain)
      throw tool_error("invalid_argument", "'group' must be a terrain", "place a stamp with paint_tiles");
  }

  const page_guard restore{*map, page};
  std::vector<wall_write> writes;
  // Faces of one plane, by (face, level or depth): transitions join them.
  std::map<std::pair<tile_face, int32_t>, std::vector<wall_write>> planes;
  size_t faces = 0;
  for_each_content(*map, page, filter, [&](const cell_content& c) {
    for (const block_slot& s : c.slots) {
      if (!(sides & (1u << static_cast<int>(s.side))) || (s.covered && !covered) || (s.tile && unpainted))
        continue;
      // A tile there would replace the ramp standing on the block.
      if (s.at.face == tile_face::floor && is_ramp(map->ramp_at(c.cell, s.at.level)))
        continue;
      ++faces;
      const wall_write w{c.cell, s.at, id};
      if (!terrain) {
        // A ramp without a tile keeps its slope, and so its block.
        writes.push_back({c.cell, s.at, erase && is_ramp(s.at.face) ? kSolidRampTile : id});
      } else if (is_ramp(s.at.face)) {
        const std::vector<int32_t> full(kTileVertices, terrain->id);
        writes.push_back({c.cell, s.at, pick_weighted(ts->candidates(full), c.cell, map->seed())});
      } else {
        const bool along_x = s.side == tile_face::south || s.side == tile_face::north;
        planes[{s.at.face, s.side == tile_face::floor ? s.at.level : along_x ? c.cell.y : c.cell.x}].push_back(w);
      }
    }
  });
  json unresolved = json::array();
  for (const auto& [plane, list] : planes)
    paint_faces_terrain(*map, *ts, list, terrain->id, writes, unresolved);

  surface_tiles old;
  size_t changed = 0;
  std::map<std::pair<int32_t, tile_face>, std::pair<std::vector<tile_coord>, std::vector<int32_t>>> surfaces;
  for (const wall_write& w : writes) {
    const int32_t before = map->get_tile(w.cell, std::nullopt, w.at);
    // No tile fits: leave what is there.
    if (before == w.value || (terrain && !w.value))
      continue;
    old.try_emplace({w.at.level, static_cast<int32_t>(w.at.face), w.cell.x, w.cell.y}, before);
    auto& [cells, ids] = surfaces[{w.at.level, w.at.face}];
    cells.push_back(w.cell);
    ids.push_back(w.value);
    ++changed;
  }
  for (const auto& [at, tiles] : surfaces)
    map->set_tiles(tiles.first, tiles.second, std::nullopt, {at.second, at.first});
  if (!commit_surface_writes(tc.ctx, ref, page, old))
    throw tool_error("wrong_state", "the layer is locked; unlock it first");
  return {{"id", ref.object_id.id}, {"faces", faces}, {"changed", changed}, {"unresolved", std::move(unresolved)}};
}

/// @brief The arguments of `block_filter`, for a tool's schema.
json filter_props() {
  return {
      {"scene", {{"type", "string"}, {"description", "Scene name; defaults to the active scene."}}},
      {"object", kObjectAddr},
      {"rect", {{"type", "array"}, {"items", {{"type", "integer"}}},
           {"description", "Only cells in [x0, y0, x1, y1] (inclusive); default the whole map."}}},
      {"cells", {{"type", "array"}, {"items", {{"type", "array"}, {"items", {{"type", "integer"}}}}},
           {"description", "Only these cells, [[x, y], ...]."}}},
      {"level", {{"type", "integer"}, {"description", "Only this block level, 0 = on the ground; default all."}}},
      {"height", {{"type", "integer"}, {"description", "Levels from 'level' up, default 1."}}},
      {"shape", {{"type", "string"}, {"description", "Only blocks of this shape (list_block_shapes)."}}},
      {"color", {{"type", "integer"}, {"description", "Only blocks of this color (get_tilemap lists them)."}}},
      {"page", {{"type", "string"}, {"description", "Page of the map; default the shown one."}}},
  };
}

json list_block_shapes(tool_context&, const json&) {
  json shapes = json::array();
  const auto add = [&](const block_ref& b, const char* title, const char* group) {
    json sides = json::array();
    for (const tile_face side : {tile_face::floor, tile_face::south, tile_face::west, tile_face::north, tile_face::east})
      if (!block_guide_lines(b, side).empty())
        sides.push_back(side == tile_face::floor ? "top" : tile_face_name(side));
    shapes.push_back({{"name", block_shape_name(b.shape)}, {"title", title}, {"group", group}, {"sides", sides}});
  };
  add({15}, "Thin wall", "Full");
  for (const block_shape_info& s : block_shape_catalogue())
    add({s.id}, s.title, s.group);
  return {{"shapes", shapes}};
}

json export_guides(tool_context& tc, const json& a) {
  const int size = a.value("size", 32);
  if (size < 8 || size > 1024)
    throw tool_error("invalid_argument", "'size' must be 8..1024");
  const auto dir = (tc.ctx.project_dir.empty() ? tc.ctx.resource_dir : tc.ctx.project_dir) / "reference_tiles";
  return {{"path", dir.generic_string()}, {"files", export_block_guides(dir, size).size()}};
}

/// @brief Remembers in @p old what @p writes change on the active page, then applies them.
void write_surfaces(tilemap_component& map, const std::vector<wall_write>& writes, surface_tiles& old) {
  for (const wall_write& w : writes)
    old.try_emplace({w.at.level, static_cast<int32_t>(w.at.face), w.cell.x, w.cell.y},
        map.get_tile(w.cell, std::nullopt, w.at));
  apply_writes(map, writes);
}

json place_buildings(tool_context& tc, const json& a) {
  const map_target target = require_map(tc, a);
  tilemap_component* const map = target.map;
  const auto ts = require_tileset(tc, *map);
  if (!map->takes_structure(ts.get()))
    throw tool_error("wrong_state", "this map takes no buildings (subdivided, or a tile sprite)");
  if (!a.contains("buildings") || !a["buildings"].is_array() || a["buildings"].empty())
    throw tool_error("invalid_argument", "'buildings' must be a list of {name, x, y, ...}");
  // All are read before any is placed, so that a wrong one changes nothing.
  std::vector<placed_building> wanted;
  for (const json& b : a["buildings"]) {
    const std::string name = b.value("name", std::string{});
    const tile_group* group = find_building(*ts, name);
    if (!group)
      throw tool_error("not_found", "the tileset has no building '" + name + "'",
          "list its buildings with get_asset");
    if (!b.contains("x") || !b.contains("y"))
      throw tool_error("invalid_argument", "each building needs 'x' and 'y'");
    const auto turns = parse_building_facing(b.value("facing", std::string{"South"}));
    if (!turns)
      throw tool_error("invalid_argument", "'facing' must be South, West, North or East");
    const tile_coord at{b["x"].get<int32_t>(), b["y"].get<int32_t>()};
    wanted.push_back(make_building(
        *group, at, b.value("level", 0), *turns, pick_variant(*group, b.value("variant", -1), at, map->seed())));
  }
  const page_guard restore{*map, target.page};
  surface_tiles old;
  json placed = json::array(), refused = json::array();
  for (const placed_building& b : wanted) {
    const building_index& there = map->buildings(ts.get());
    if (building_blocked(there, b)) {
      json entry = building_json(b);
      for (const placed_building& other : there.all())
        if (other.at.x < b.at.x + b.size[0] && b.at.x < other.at.x + other.size[0] && other.at.y < b.at.y + b.size[1] &&
            b.at.y < other.at.y + other.size[1] && other.level < b.level + b.size[2] &&
            b.level < other.level + other.size[2]) {
          entry["blocked_by"] = building_json(other);
          break;
        }
      refused.push_back(std::move(entry));
      continue;
    }
    write_surfaces(*map, building_writes(*map, b), old);
    placed.push_back(building_json(b));
  }
  if (!commit_surface_writes(tc.ctx, target.ref, target.page, old))
    throw tool_error("wrong_state", "the layer is locked; unlock it first");
  return {{"id", target.ref.object_id.id}, {"placed", std::move(placed)}, {"refused", std::move(refused)}};
}

json remove_buildings(tool_context& tc, const json& a) {
  const map_target target = require_map(tc, a);
  const auto ts = require_tileset(tc, *target.map);
  const block_filter filter{a};
  const std::string name = a.value("name", std::string{});
  if (!filter.rect && !filter.cells && name.empty())
    throw tool_error("invalid_argument", "give 'rect', 'cells' or 'name'");
  const page_guard restore{*target.map, target.page};
  std::vector<wall_write> writes;
  json removed = json::array();
  for (const placed_building& b : target.map->buildings(ts.get()).all())
    if ((name.empty() || b.group->name == name) && filter.touches(b)) {
      writes.push_back({b.at, b.face(), 0});
      removed.push_back(building_json(b));
    }
  surface_tiles old;
  write_surfaces(*target.map, writes, old);
  if (!commit_surface_writes(tc.ctx, target.ref, target.page, old))
    throw tool_error("wrong_state", "the layer is locked; unlock it first");
  return {{"id", target.ref.object_id.id}, {"removed", std::move(removed)}};
}

json export_guides_of_buildings(tool_context& tc, const json& a) {
  const std::string path = a.value("tileset", std::string{});
  const auto ts = tc.ctx.asset_manager ? std::dynamic_pointer_cast<tileset_asset>(
                                             tc.ctx.asset_manager->load_sync(path, "TilesetAsset"_key))
                                       : nullptr;
  if (!ts || ts->state() != "loaded"_key)
    throw tool_error("not_found", "tileset '" + path + "' could not be loaded");
  const std::string name = a.value("name", std::string{});
  if (!name.empty() && !find_building(*ts, name))
    throw tool_error("not_found", "the tileset has no building '" + name + "'", "list its buildings with get_asset");
  const auto dir = (tc.ctx.project_dir.empty() ? tc.ctx.resource_dir : tc.ctx.project_dir) / "reference_tiles";
  json files = json::array();
  for (const auto& file : export_building_guides(dir, ts->definition(), name))
    files.push_back(file.generic_string());
  return {{"path", (dir / "buildings").generic_string()}, {"files", std::move(files)}};
}

void register_building_tools(tool_registry& reg) {
  const json scene = {{"type", "string"}, {"description", "Scene name; defaults to the active scene."}};
  const json label = {{"type", "string"}, {"description", "Text shown as the undo entry (\"AI: <label>\")."}};
  const json revision = {
      {"type", "integer"}, {"description", "Fail with stale_state if the scene changed since this revision."}};
  tool_def place;
  place.name = "place_buildings";
  place.description =
      "Place buildings of a tilemap's tileset (boxes of cells drawn with one picture per direction; get_asset lists "
      "them with their box [cells along x, along y, levels] as they stand facing South). 'x', 'y' is the north-west "
      "cell each covers, on 'level'. Facing West or East swaps its width and depth. It replaces the blocks and walls "
      "in its box; the ground under it stays. Where another building is in the way it is refused and nothing of it "
      "changes: 'refused' lists those with 'blocked_by'. One undo step.";
  place.input_schema = obj_schema(
      {{"scene", scene}, {"object", kObjectAddr},
          {"buildings",
              {{"type", "array"},
                  {"items",
                      obj_schema({{"name", {{"type", "string"}}}, {"x", {{"type", "integer"}}},
                                     {"y", {{"type", "integer"}}},
                                     {"level", {{"type", "integer"}, {"description", "Lowest level, default 0."}}},
                                     {"facing", {{"type", "string"}, {"enum", json::array({"South", "West", "North", "East"})},
                                                    {"description", "Where its front looks, default South."}}},
                                     {"variant", {{"type", "integer"}, {"description", "Default random."}}}},
                          {"name", "x", "y"})}}},
          {"page", {{"type", "string"}, {"description", "Page to change; default the shown one."}}}, {"label", label},
          {"expected_revision", revision}},
      {"object", "buildings"});
  place.kind = tool_kind::edit;
  place.default_label = "Place buildings";
  place.fn = place_buildings;
  reg.add(std::move(place));

  tool_def remove;
  remove.name = "remove_buildings";
  remove.description =
      "Remove whole buildings from a tilemap: those with a cell in 'rect' or 'cells' (on 'level' up to 'height' "
      "levels, if given), and called 'name', if given. Returns them. One undo step.";
  const json filter = filter_props();
  json props = {{"name", {{"type", "string"}}}, {"label", label}, {"expected_revision", revision}};
  for (const char* key : {"scene", "object", "rect", "cells", "level", "height", "page"})
    props[key] = filter[key];
  remove.input_schema = obj_schema(std::move(props), {"object"});
  remove.kind = tool_kind::edit;
  remove.default_label = "Remove buildings";
  remove.fn = remove_buildings;
  reg.add(std::move(remove));

  tool_def guides;
  guides.name = "export_building_guides";
  guides.description =
      "Write the outline of a tileset's buildings as PNGs at art scale to paint over, one per direction, into the "
      "project's reference_tiles/buildings folder. A picture of that size fits its building without a pivot. "
      "'<name>-down-left.png' and the other diagonals are for isometric views (a tileset with an isometric_width), "
      "'<name>-down.png' and the other straight ones for top views. Returns the files.";
  guides.input_schema = obj_schema(
      {{"tileset", {{"type", "string"}, {"description", "Path of the tileset asset."}}},
          {"name", {{"type", "string"}, {"description", "Only this building; default all."}}}},
      {"tileset"});
  guides.kind = tool_kind::editor;
  guides.fn = export_guides_of_buildings;
  reg.add(std::move(guides));
}

void register_block_tools(tool_registry& reg) {
  tool_def d;
  d.name = "paint_blocks";
  d.description =
      "Fill cells of a tilemap (an object with a TilemapComponent) with a block shape in a color of the map's "
      "palette, shaded and solid without any tile; the tiles already on the cell's faces show on it, and "
      "paint_tiles adds more. 'height' stacks levels, 'recolor' only colors the blocks there, 'erase' removes "
      "blocks and their tiles. Cells are a 'rect' [x0, y0, x1, y1] (inclusive) or 'cells' [[x, y], ...]. Returns the "
      "number of changed cells. One undo step.";
  d.input_schema = obj_schema(
      {
          {"scene", {{"type", "string"}, {"description", "Scene name; defaults to the active scene."}}},
          {"object", kObjectAddr},
          {"shape", {{"type", "string"}, {"description", "A name of list_block_shapes; default cube."}}},
          {"color", {{"type", "integer"},
               {"description", "1..63 of the map's block_colors (default 1); 0: only its tiles are drawn."}}},
          {"turns", {{"type", "integer"},
               {"description", "Quarter turns to the right; 0: slopes rise toward the north, 1: east, ..."}}},
          {"flipped", {{"type", "boolean"}, {"description", "Upside down."}}},
          {"sides", {{"type", "array"}, {"items", {{"type", "string"}}},
               {"description", "Of thin_wall: the cell sides with a wall; default [\"south\"]."}}},
          {"collision", {{"type", "string"}, {"enum", json::array({"standard", "solid", "from_tiles", "none"})}}},
          {"level", {{"type", "integer"}, {"description", "Block level, 0 = on the ground."}}},
          {"height", {{"type", "integer"}, {"description", "Levels to fill, default 1."}}},
          {"recolor", {{"type", "boolean"}}},
          {"erase", {{"type", "boolean"}}},
          {"rect", {{"type", "array"}, {"items", {{"type", "integer"}}}}},
          {"cells", {{"type", "array"}, {"items", {{"type", "array"}, {"items", {{"type", "integer"}}}}}}},
          {"page", {{"type", "string"}, {"description", "Page to change; default the shown one."}}},
          {"label", {{"type", "string"}, {"description", "Text shown as the undo entry (\"AI: <label>\")."}}},
          {"expected_revision",
              {{"type", "integer"}, {"description", "Fail with stale_state if the scene changed since this revision."}}},
      },
      {"object"});
  d.kind = tool_kind::edit;
  d.default_label = "Paint blocks";
  d.fn = paint_blocks;
  reg.add(std::move(d));

  tool_def summary;
  summary.name = "get_tilemap";
  summary.description =
      "What a tilemap (an object with a TilemapComponent) holds: its tileset, cell size and pages, and per level the "
      "bounds [x0, y0, x1, y1], the blocks by shape, the painted faces by side and how many visible faces are still "
      "unpainted; the buildings by name; and the block colors with hex, name and number of blocks. Read it before "
      "painting; "
      "get_tilemap_cells gives the cells. +x is east, +y south, levels go up.";
  json page_props = filter_props();
  summary.input_schema = obj_schema(
      {{"scene", page_props["scene"]}, {"object", kObjectAddr}, {"page", page_props["page"]}}, {"object"});
  summary.kind = tool_kind::query;
  summary.fn = get_tilemap;
  reg.add(std::move(summary));

  tool_def query;
  query.name = "get_tilemap_cells";
  query.description =
      "The blocks and tiles of a tilemap, or of a part of it. Equal neighbouring cells are one entry: 'rect' "
      "[x0, y0, x1, y1] (inclusive) on 'level', the block's shape and color (turns, flipped and collision only when "
      "not the default), 'tiles', the tile id on each side the block shows (0: unpainted, its color shows), and "
      "'covered', the sides nobody sees because a block stands against them. 'floor' is a floor tile that is not the "
      "top of a block. 'tile_names' names the ids. 'buildings' lists the buildings with a cell there: name, "
      "north-west cell, lowest level, facing and size. Long results are cut at 'limit': go on from 'next_offset'.";
  json query_props = filter_props();
  query_props["unpainted"] = {
      {"type", "boolean"}, {"description", "Only blocks with a visible side that has no tile."}};
  query_props["limit"] = {{"type", "integer"}, {"description", "Entries to return, 1..2000, default 200."}};
  query_props["offset"] = {{"type", "integer"}, {"description", "Entries to skip."}};
  query.input_schema = obj_schema(std::move(query_props), {"object"});
  query.kind = tool_kind::query;
  query.fn = get_tilemap_cells;
  reg.add(std::move(query));

  tool_def faces;
  faces.name = "paint_block_faces";
  faces.description =
      "Paint tiles on the blocks a tilemap already has, picked by area, level, shape and color: a terrain 'group' "
      "(random variants, transitions on each flat surface), one 'tile' by id or name, or 'erase' to show the "
      "blocks' colors again. Only existing blocks are painted, on the sides their shape shows, and sides covered by "
      "other blocks are skipped. Example: {\"color\": 3, \"faces\": [\"sides\"], \"tile\": \"brick\"}. The blocks "
      "stay as they are. For single details on top (doors, windows, stamps) use paint_tiles with 'face' and "
      "'level'. Returns the faces picked, the faces changed and those without an exact transition tile. One undo step.";
  json face_props = filter_props();
  face_props["faces"] = {{"type", "array"},
      {"items", {{"type", "string"}, {"enum", json::array({"top", "sides", "north", "south", "east", "west"})}}},
      {"description", "Sides to paint; default [\"top\", \"sides\"]."}};
  face_props["group"] = {{"type", "integer"}, {"description", "Terrain group id of the tileset."}};
  face_props["tile"] = {
      {"type", json::array({"integer", "string"})}, {"description", "One exact tile, by id or by name."}};
  face_props["erase"] = {{"type", "boolean"}};
  face_props["unpainted"] = {
      {"type", "boolean"}, {"description", "Only sides without a tile: keeps what is painted."}};
  face_props["covered"] = {{"type", "boolean"}, {"description", "Also the sides hidden by other blocks."}};
  face_props["label"] = {{"type", "string"}, {"description", "Text shown as the undo entry (\"AI: <label>\")."}};
  face_props["expected_revision"] = {
      {"type", "integer"}, {"description", "Fail with stale_state if the scene changed since this revision."}};
  faces.input_schema = obj_schema(std::move(face_props), {"object"});
  faces.kind = tool_kind::edit;
  faces.default_label = "Paint block faces";
  faces.fn = paint_block_faces;
  reg.add(std::move(faces));

  tool_def list;
  list.name = "list_block_shapes";
  list.description = "The block shapes paint_blocks takes, each with the cell sides whose tiles show on it.";
  list.input_schema = obj_schema(json::object(), {});
  list.kind = tool_kind::query;
  list.fn = list_block_shapes;
  reg.add(std::move(list));

  tool_def guides;
  guides.name = "export_block_guides";
  guides.description =
      "Write the reference tile of every side of every block shape, the outlines of the faces a tile of that side "
      "lands on, as PNGs into the project's reference_tiles folder, to paint over. Returns the folder and file count.";
  guides.input_schema = obj_schema(
      {{"size", {{"type", "integer"}, {"description", "Pixels per tile side, 8..1024; default 32."}}}}, {});
  guides.kind = tool_kind::editor;
  guides.fn = export_guides;
  reg.add(std::move(guides));
}

} // namespace

void register_tilemap_tools(tool_registry& reg) {
  register_block_tools(reg);
  register_building_tools(reg);
  tool_def d;
  d.name = "paint_tiles";
  d.description =
      "Paint a tilemap (an object with a TilemapComponent): a terrain 'group' (random variants and automatic "
      "transitions), a stamp 'group' (placed with its anchor at each cell; a block stamp, one with a block_depth, "
      "stands on 'level' and covers three sides), an exact 'tile' by id or name, or 'erase' (get_asset lists a tileset's groups and tiles). "
      "Cells are a 'rect' [x0, y0, x1, y1] (inclusive) or 'cells' [[x, y], ...]. Returns the number of changed "
      "cells and the cells without an exact transition tile. One undo step.";
  json props = {
      {"scene", {{"type", "string"}, {"description", "Scene name; defaults to the active scene."}}},
      {"object", kObjectAddr},
      {"group", {{"type", "integer"}, {"description", "Terrain or stamp group id of the tileset."}}},
      {"tile", {{"type", json::array({"integer", "string"})},
           {"description", "One exact tile, by id or by name, the image it shows (no transitions)."}}},
      {"variant", {{"type", "integer"}, {"description", "Stamp variant; default random."}}},
      {"erase", {{"type", "boolean"}}},
      {"face", {{"type", "string"}, {"enum", json::array({"floor", "bottom", "top", "north", "south", "east", "west", "ramp_north", "ramp_south", "ramp_east", "ramp_west"})},
           {"description", "Orthogonal maps with the scene cell: which face of the cell's block; 'top' is the floor one level up; 'ramp_<dir>' a ramp rising toward <dir> (replaces the cell's floor on that level)."}}},
      {"level", {{"type", "integer"}, {"description", "Block level, 0 = on the ground."}}},
      {"depth", {{"type", "integer"},
           {"description", "Orthogonal maps, side view: cells are [column, level] on the 'face' (default south) of this "
                           "depth row; terrain gets transitions."}}},
      {"single_piece", {{"type", "boolean"}, {"description", "With erase: clear only the cell of a stamp or block."}}},
      {"rect", {{"type", "array"}, {"items", {{"type", "integer"}}}}},
      {"cells", {{"type", "array"}, {"items", {{"type", "array"}, {"items", {{"type", "integer"}}}}}}},
      {"page", {{"type", "string"}, {"description", "Page to paint; default the shown one (\"\": default page)."}}},
      {"label", {{"type", "string"}, {"description", "Text shown as the undo entry (\"AI: <label>\")."}}},
      {"expected_revision",
       {{"type", "integer"}, {"description", "Fail with stale_state if the scene changed since this revision."}}},
  };
  d.input_schema = obj_schema(std::move(props), {"object"});
  d.kind = tool_kind::edit;
  d.default_label = "Paint tiles";
  d.fn = paint_tiles;
  reg.add(std::move(d));
}

} // namespace bdg::genie::mcp
