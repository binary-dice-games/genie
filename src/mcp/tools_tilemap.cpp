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

json paint_tiles(tool_context& tc, const json& a) {
  auto sc = resolve_scene(tc, a);
  if (!a.contains("object"))
    throw tool_error("invalid_argument", "'object' is required");
  auto ref = parse_object_ref(tc, a["object"], sc);
  object& obj = require_object(tc, ref);
  auto* map = dynamic_cast<tilemap_component*>(obj.find_component("TilemapComponent"_key));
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
  const std::string page = a.value("page", shown);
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
  paint_result r;
  if (a.value("erase", false)) {
    r = erase_cells(*map, *ts, cells, !a.value("single_piece", false));
  } else if (a.contains("tile")) {
    const int32_t id = a["tile"];
    if (!ts->tile(id))
      throw tool_error("not_found", "the tileset has no tile " + std::to_string(id));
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
      "transitions), a stamp 'group' (placed with its anchor at each cell), an exact 'tile' id, or 'erase'. "
      "Cells are a 'rect' [x0, y0, x1, y1] (inclusive) or 'cells' [[x, y], ...]. Returns the number of changed "
      "cells and the cells without an exact transition tile. One undo step.";
  json props = {
      {"scene", {{"type", "string"}, {"description", "Scene name; defaults to the active scene."}}},
      {"object", kObjectAddr},
      {"group", {{"type", "integer"}, {"description", "Terrain or stamp group id of the tileset."}}},
      {"tile", {{"type", "integer"}, {"description", "Exact tile id (no transitions)."}}},
      {"variant", {{"type", "integer"}, {"description", "Stamp variant; default random."}}},
      {"erase", {{"type", "boolean"}}},
      {"single_piece", {{"type", "boolean"}, {"description", "With erase: clear only the cell of a stamp."}}},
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
