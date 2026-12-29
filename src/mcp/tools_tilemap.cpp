// MIT License © 2026 Binary Dice Games
/// @file tools_tilemap.cpp
/// @brief MCP tool `paint_tiles` (spec/30_tilemaps/DESIGN.md section 5.5).

#include "src/assets/asset_manager.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/editor/editor_command.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/scene_path.hpp"
#include "src/mcp/tool_helpers.hpp"
#include "src/mcp/tool_registry.hpp"
#include "src/scene/object.hpp"
#include "src/scene/tile_autotile.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/server/genie_context.hpp"

#include <algorithm>
#include <map>
#include <tuple>
#include <memory>
#include <string>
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

/// @brief `paint_tiles` on a wall face: the exact 'tile', a terrain 'group''s
///        full tile, a stamp 'group' rising from 'level', a block stamp on
///        'level' whatever the face, or 'erase'; one undo step.
json paint_wall_tiles(tool_context& tc, const json& a, const object_ref& ref, tilemap_component& map,
    const tileset_asset& ts, const std::vector<tile_coord>& cells, face_ref at, const std::string& page) {
  // The view from which the face is seen.
  const view_heading heading = at.face == tile_face::north ? view_heading::south
      : at.face == tile_face::east                         ? view_heading::west
      : at.face == tile_face::west                         ? view_heading::east
                                                           : view_heading::north;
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
  return {{"id", ref.object_id.id}, {"changed", changed}, {"unresolved", json::array()}};
}

json paint_tiles(tool_context& tc, const json& a) {
  auto sc = resolve_scene(tc, a);
  if (!a.contains("object"))
    throw tool_error("invalid_argument", "'object' is required");
  auto ref = parse_object_ref(tc, a["object"], sc);
  object& obj = require_object(tc, ref);
  auto* map = obj.component_as<tilemap_component>();
  if (!map)
    throw tool_error("invalid_argument", "the object has no TilemapComponent");
  if (!tc.ctx.asset_manager || map->tileset_path().empty())
    throw tool_error("wrong_state", "the tilemap has no tileset");
  auto ts = std::dynamic_pointer_cast<tileset_asset>(
      tc.ctx.asset_manager->load_sync(map->tileset_path(), "TilesetAsset"_key));
  if (!ts || ts->state() != "loaded"_key)
    throw tool_error("not_found", "tileset '" + map->tileset_path() + "' could not be loaded");
  map->resolved_tileset(*tc.ctx.asset_manager);

  const std::vector<tile_coord> cells = parse_cells(a);
  // Paint on the asked page, leaving the shown one as it was.
  const std::string shown = map->page();
  const std::string page = a.value("page", map->active_page());
  if (!map->has_page(page))
    throw tool_error("not_found", "the tilemap has no page '" + page + "'");
  struct page_guard {
    tilemap_component& map;
    const std::string& former;
    ~page_guard() {
      map.set_page(former);
    }
  } restore{*map, shown};
  map->set_page(page);
  // The other faces of a map's blocks (spec/53_view_directions), on a map
  // that takes them (spec/57_one_tilemap_model/DESIGN.md section 3.1).
  const std::string face_name = a.value("face", std::string{a.contains("depth") ? "south" : "floor"});
  const auto at = parse_face_ref(face_name.empty() ? "floor" : face_name, a.value("level", 0));
  if (!at)
    throw tool_error("invalid_argument", "'face' must be bottom, top, north, south, east, west or ramp_north, ramp_south, ramp_east, ramp_west");
  const tile_group* stamp = a.contains("group") && !a.value("erase", false) && !a.contains("tile")
      ? ts->group(a["group"].get<int32_t>())
      : nullptr;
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

} // namespace

void register_tilemap_tools(tool_registry& reg) {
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
