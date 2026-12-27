// MIT License © 2026 Binary Dice Games
/**
 * @file tile_tools.cpp
 * @brief The tile painting tools and the stamp picker.
 */
#include "src/imgui/viewport_editor.hpp"
#include "src/animation/property_animation_manager.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/config/config.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/math/view_2d.hpp"
#include "src/navigation/nav_manager.hpp"
#include "src/scene/object.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/tile_autotile.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/tilemap_draw.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/vision/vision_manager.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/editor/editor_command.hpp"
#include "src/editor/prefab_commands.hpp"
#include "src/editor/scene_path.hpp"
#include "src/editor/sketch_tool.hpp"
#include "src/imgui/asset_preview.hpp"
#endif

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#ifdef WISH_IMGUI_ENABLED

#ifndef GENIE_PLAYER_ONLY

namespace bdg::genie::viewport {

using namespace bdg::bison;
namespace wish = bdg::wish;

std::optional<tile_target> selected_tilemap(context& gs) {
  if (!gs.editor_manager || !gs.asset_manager)
    return std::nullopt;
  auto selection = gs.editor_manager->current_selection();
  if (!selection)
    return std::nullopt;
  object* obj = resolve_object(gs, *selection);
  if (!obj || in_locked_layer(*obj))
    return std::nullopt;
  auto* map = obj->component_as<tilemap_component>();
  if (!map)
    return std::nullopt;
  tileset_asset* ts = map->resolved_tileset(*gs.asset_manager);
  if (!ts || ts->state() != "loaded"_key)
    return std::nullopt;
  return tile_target{obj, map, ts, map->resolved_atlas(*gs.asset_manager), *selection};
}

bool tile_tool_owns_clicks(context& gs) {
  return gs.editor_manager && gs.editor_manager->current_tile_tool() != tile_tool::none && selected_tilemap(gs);
}

/// @brief Cells of the grid-space rectangle spanned by @p a and @p b.
std::vector<tile_coord> rect_cells(tile_coord a, tile_coord b) {
  std::vector<tile_coord> out;
  for (int32_t y = std::min(a.y, b.y); y <= std::max(a.y, b.y); ++y)
    for (int32_t x = std::min(a.x, b.x); x <= std::max(a.x, b.x); ++x)
      out.push_back({x, y});
  return out;
}

/// @brief What the current brush would write over @p cells (not applied).
///        Terrain paints with transitions (or, with @p exact, weighted
///        full tiles without transitions); a tile brush writes its tile;
///        a stamp brush places one stamp at each of @p cells (callers pass
///        anchor cells); erase clears (@p exact: single stamp pieces).
paint_result tile_brush_result(const tile_target& t, tile_tool tool, const tile_brush& brush,
    const std::vector<tile_coord>& cells, bool exact) {
  paint_result r;
  if (tool == tile_tool::erase)
    return erase_cells(*t.map, *t.ts, cells, /*whole_stamps=*/!exact);
  const int32_t seed = t.seed;
  auto write_each = [&](const std::function<int32_t(tile_coord)>& id_at) {
    for (tile_coord c : cells) {
      int32_t id = id_at(c);
      if (id && t.map->get_tile(c) != id) {
        r.cells.push_back(c);
        r.ids.push_back(id);
      }
    }
  };
  switch (brush.kind) {
  case tile_brush::kind_t::terrain:
    if (!exact)
      return paint_terrain(*t.map, *t.ts, cells, brush.id, seed);
    {
      std::vector<int32_t> full(kTileVertices, brush.id);
      const auto& cands = t.ts->candidates(full);
      write_each([&](tile_coord c) { return pick_weighted(cands, c, seed); });
    }
    break;
  case tile_brush::kind_t::tile:
    write_each([&](tile_coord) { return brush.id; });
    break;
  case tile_brush::kind_t::stamp:
    for (tile_coord c : cells) {
      paint_result one = place_stamp(*t.map, *t.ts, c, brush.id, brush.variant, seed, brush.region);
      r.cells.insert(r.cells.end(), one.cells.begin(), one.cells.end());
      r.ids.insert(r.ids.end(), one.ids.begin(), one.ids.end());
    }
    break;
  }
  return r;
}

/// @brief Anchor cells that tile @p area with stamps of @p brush's group
///        (one per stamp size step from the area's top-left).
std::vector<tile_coord> stamp_anchors(const tile_target& t, const tile_brush& brush, tile_coord a, tile_coord b) {
  const tile_group* whole = t.ts->group(brush.id);
  if (!whole)
    return {};
  const tile_group part = crop_stamp(*whole, brush.region);
  const tile_group* g = &part;
  std::vector<tile_coord> out;
  for (int32_t y = std::min(a.y, b.y); y + g->size[1] - 1 <= std::max(a.y, b.y); y += g->size[1])
    for (int32_t x = std::min(a.x, b.x); x + g->size[0] - 1 <= std::max(a.x, b.x); x += g->size[0])
      out.push_back({x + g->anchor[0], y + g->anchor[1]});
  return out;
}

void commit_tile_stroke(gizmo_drag_state& state, context& gs);

/// @brief Writes wall slots live, remembering each one's first old value.
void apply_wall_stroke(gizmo_drag_state& state, const tile_target& t, const std::vector<wall_write>& writes) {
  state.tile_page = t.map->active_page();
  for (const wall_write& w : writes) {
    state.wall_old.try_emplace({w.at.level, static_cast<int32_t>(w.at.face), w.cell.x, w.cell.y},
        t.map->get_tile(w.cell, std::nullopt, w.at));
    // A floor or ramp clears the cell's others on its level: keep them for undo.
    if (w.value && is_floor_like(w.at.face))
      for (tile_face other : {tile_face::floor, tile_face::ramp_south, tile_face::ramp_west, tile_face::ramp_north,
               tile_face::ramp_east})
        state.wall_old.try_emplace({w.at.level, static_cast<int32_t>(other), w.cell.x, w.cell.y},
            t.map->get_tile(w.cell, std::nullopt, {other, w.at.level}));
    t.map->set_tiles({w.cell}, {w.value}, std::nullopt, w.at);
  }
}

/// @brief Ends a wall stroke: one undo step, a `set_tiles` call per surface.
void commit_wall_stroke(gizmo_drag_state& state, context& gs) {
  if (state.wall_old.empty())
    return;
  object* obj = resolve_object(gs, state.tile_target);
  auto* map = obj ? obj->component_as<tilemap_component>() : nullptr;
  struct change {
    std::vector<int32_t> cells, old_ids, new_ids;
  };
  std::map<std::pair<int32_t, int32_t>, change> surfaces; // (level, face)
  for (const auto& [key, old_id] : state.wall_old) {
    const auto [level, face, x, y] = key;
    if (!map)
      break;
    const int32_t now = map->get_tile({x, y}, state.tile_page, {static_cast<tile_face>(face), level});
    if (now == old_id)
      continue;
    change& c = surfaces[{level, face}];
    c.cells.push_back(x);
    c.cells.push_back(y);
    c.old_ids.push_back(old_id);
    c.new_ids.push_back(now);
  }
  state.wall_old.clear();
  if (surfaces.empty())
    return;
  const bool grouped = gs.editor_manager->begin_group("Paint walls");
  for (const auto& [surface, c] : surfaces) {
    auto params = [&, &where = surface, &chg = c](const std::vector<int32_t>& ids) {
      dynamic p;
      p["cells"_key] = chg.cells;
      p["ids"_key] = ids;
      p["page"_key] = state.tile_page;
      p["face"_key] = std::string{tile_face_name(static_cast<tile_face>(where.second))};
      p["level"_key] = where.first;
      return p;
    };
    gs.editor_manager->execute(gs, std::make_unique<call_method_command>(state.tile_target, "set_tiles"_key,
                                       params(c.new_ids), "set_tiles"_key, params(c.old_ids), "TilemapComponent"_key));
  }
  if (grouped)
    gs.editor_manager->end_group();
}

/// @brief Writes @p r live, remembering each cell's first old id. A page
///        switch mid-stroke ends the stroke on the old page first.
void apply_tile_stroke(gizmo_drag_state& state, context& gs, const tile_target& t, const paint_result& r) {
  if (!state.tile_old.empty() && state.tile_page != t.map->active_page()) {
    const bool painting = state.tile_stroke;
    commit_tile_stroke(state, gs);
    state.tile_stroke = painting;
  }
  state.tile_page = t.map->active_page();
  for (tile_coord c : r.cells)
    state.tile_old.try_emplace({c.x, c.y}, t.map->get_tile(c));
  apply_paint(*t.map, r);
  state.tile_unresolved = r.unresolved;
}

/// @brief Whether the pointer still rests on @p at, where the last stroke
///        ended.
bool just_painted(gizmo_drag_state& state, tile_coord at) {
  state.tile_fresh = state.tile_fresh && at == state.tile_last;
  return state.tile_fresh;
}

/// @brief Ends a stroke: one undoable `set_tiles` call for its net diff.
void commit_tile_stroke(gizmo_drag_state& state, context& gs) {
  state.tile_stroke = false;
  state.tile_fresh = true;
  gs.editor_manager->advance_tile_roll();
  commit_wall_stroke(state, gs);
  if (state.tile_old.empty())
    return;
  object* obj = resolve_object(gs, state.tile_target);
  auto* map = obj ? obj->component_as<tilemap_component>() : nullptr;
  if (!map) {
    state.tile_old.clear();
    return;
  }
  std::vector<int32_t> cells, old_ids, new_ids;
  for (const auto& [key, old_id] : state.tile_old) {
    int32_t now = map->get_tile({key.first, key.second}, state.tile_page);
    if (now == old_id)
      continue;
    cells.push_back(key.first);
    cells.push_back(key.second);
    old_ids.push_back(old_id);
    new_ids.push_back(now);
  }
  state.tile_old.clear();
  if (old_ids.empty())
    return;
  dynamic redo;
  redo["cells"_key] = cells;
  redo["ids"_key] = new_ids;
  redo["page"_key] = state.tile_page;
  dynamic undo;
  undo["cells"_key] = cells;
  undo["ids"_key] = old_ids;
  undo["page"_key] = state.tile_page;
  gs.editor_manager->execute(gs, std::make_unique<call_method_command>(state.tile_target, "set_tiles"_key,
                                     std::move(redo), "set_tiles"_key, std::move(undo), "TilemapComponent"_key));
}

/// @brief Draws @p poly (local tilemap space) as a closed outline.
void draw_tile_outline(ImDrawList* dl, const view_2d& view, const transform2d& world, const tile_polygon& poly,
    ImU32 color, float thickness) {
  ImVec2 pts[kTileVertices];
  for (size_t i = 0; i < poly.size(); ++i)
    pts[i] = to_im(view.to_screen(world.apply(poly[i])));
  dl->AddPolyline(pts, kTileVertices, color, ImDrawFlags_Closed, thickness);
}

/// @brief Draws translucent images of the tiles @p r would write.
void draw_tile_ghosts(wish::imgui_renderer& r, const wish::context& s, ImDrawList* dl, const view_2d& view,
    const tile_target& t, const paint_result& result) {
  const transform2d world = t.map->world_transform();
  const tile_grid grid = t.map->grid(t.ts);
  for (size_t i = 0; i < result.cells.size(); ++i) {
    if (!result.ids[i]) {
      draw_tile_outline(dl, view, world, grid.cell_polygon(result.cells[i]), IM_COL32(255, 80, 80, 220), 2.0f);
      continue;
    }
    const tile_def* def = t.ts->tile(result.ids[i]);
    if (!def || !t.atlas)
      continue;
    const int32_t image = t.ts->image_at(*def, *t.atlas, 0.0);
    if (image < 0)
      continue;
    const atlas_image_entry* entry = &t.atlas->image(image);
    ImTextureID tex =
        resolve_atlas_page_texture(r, *t.atlas, t.ts->definition().atlas, atlas_channel::Albedo, entry->page, s);
    if (!tex)
      continue;
    const vec2 page = t.atlas->page_size();
    rect local = tile_image_rect(grid, t.ts->definition().grid.tile_size, result.cells[i],
        {(entry->uv.max.x - entry->uv.min.x) * page.x, (entry->uv.max.y - entry->uv.min.y) * page.y});
    // Upright tiles stay standing in a turned view (spec/53_view_directions).
    const bool stands = view.heading != view_heading::north && !t.map->flat_on_ground();
    const view_2d shown = stands ? view.facing_north() : view;
    const transform2d placed = stands
        ? view.view_transform(world, true, tile_floor_point(*t.map, result.cells[i], view.heading))
        : world;
    auto at = [&](float x, float y) { return to_im(shown.to_screen(placed.apply({x, y}))); };
    dl->AddImageQuad(tex, at(local.min.x, local.min.y), at(local.max.x, local.min.y), at(local.max.x, local.max.y),
        at(local.min.x, local.max.y), ImVec2(entry->uv.min.x, entry->uv.min.y), ImVec2(entry->uv.max.x, entry->uv.min.y),
        ImVec2(entry->uv.max.x, entry->uv.max.y), ImVec2(entry->uv.min.x, entry->uv.max.y), IM_COL32(255, 255, 255, 160));
  }
}

/// @brief Draws the tile grid over the visible part of @p t's map.
void draw_tile_grid(ImDrawList* dl, const view_2d& view, const tile_target& t) {
  const transform2d world = t.map->world_transform();
  const transform2d inv = inverse_transform(world);
  const tile_grid grid = t.map->grid(t.ts);
  // A raised grid shows ground that far down the screen.
  rect vis = view.visible_rect();
  const vec2 rise = view.ground_vector({0.0f, view.lift});
  vis = {{vis.min.x + std::min(rise.x, 0.0f), vis.min.y + std::min(rise.y, 0.0f)},
      {vis.max.x + std::max(rise.x, 0.0f), vis.max.y + std::max(rise.y, 0.0f)}};
  int32_t x0 = INT32_MAX, y0 = INT32_MAX, x1 = INT32_MIN, y1 = INT32_MIN;
  for (vec2 corner : {vis.min, vec2{vis.max.x, vis.min.y}, vis.max, vec2{vis.min.x, vis.max.y}}) {
    tile_coord c = grid.local_to_cell(inv.apply(corner));
    x0 = std::min(x0, c.x);
    y0 = std::min(y0, c.y);
    x1 = std::max(x1, c.x);
    y1 = std::max(y1, c.y);
  }
  // Too many cells on screen (zoomed far out): skip the grid.
  if (static_cast<int64_t>(x1 - x0 + 3) * static_cast<int64_t>(y1 - y0 + 3) > 6000)
    return;
  for (int32_t y = y0 - 1; y <= y1 + 1; ++y)
    for (int32_t x = x0 - 1; x <= x1 + 1; ++x)
      draw_tile_outline(dl, view, world, grid.cell_polygon({x, y}), IM_COL32(255, 255, 255, 40), 1.0f);
}

/// @brief Sets the brush from what is at @p cell (the picker): the intact
///        stamp there, else the cell's terrain group (exact: its tile).
void pick_tile_brush(context& gs, const tile_target& t, tile_coord cell, bool exact) {
  const int32_t id = t.map->get_tile(cell);
  const tile_def* def = t.ts->tile(id);
  if (!def)
    return;
  tile_brush brush;
  if (exact) {
    brush = {tile_brush::kind_t::tile, id, -1};
  } else if (auto stamp = find_intact_stamp(*t.map, *t.ts, cell)) {
    brush = {tile_brush::kind_t::stamp, stamp->group, stamp->variant};
  } else if (const tile_group* g = t.ts->group(def->group); g && g->kind == tile_group_kind::Terrain) {
    brush = {tile_brush::kind_t::terrain, g->id, -1};
  } else {
    brush = {tile_brush::kind_t::tile, id, -1};
  }
  gs.editor_manager->set_tile_brush(brush);
}

/// @brief Keyboard shortcuts while a tilemap is selected and the viewport
///        hovered: B/R/G/E/I pick a tile tool, `[`/`]` cycle a stamp's
///        variant.
void handle_tile_tool_keys(context& gs, const tile_target& t) {
  auto& em = *gs.editor_manager;
  const std::pair<ImGuiKey, tile_tool> keys[] = {{ImGuiKey_B, tile_tool::brush}, {ImGuiKey_R, tile_tool::rect},
      {ImGuiKey_G, tile_tool::fill}, {ImGuiKey_E, tile_tool::erase}, {ImGuiKey_I, tile_tool::pick}};
  for (const auto& [key, tool] : keys)
    if (ImGui::IsKeyPressed(key, false))
      em.set_tile_tool(tool);
  tile_brush brush = em.current_tile_brush();
  if (brush.kind != tile_brush::kind_t::stamp)
    return;
  const tile_group* g = t.ts->group(brush.id);
  const int32_t n = g ? static_cast<int32_t>(g->variants.size()) : 0;
  if (n == 0)
    return;
  if (ImGui::IsKeyPressed(ImGuiKey_RightBracket, false))
    brush.variant = brush.variant + 1 >= n ? -1 : brush.variant + 1;
  else if (ImGui::IsKeyPressed(ImGuiKey_LeftBracket, false))
    brush.variant = brush.variant < 0 ? n - 1 : brush.variant - 1;
  else
    return;
  em.set_tile_brush(brush);
}

/// @brief Draws translucent images of the wall faces @p writes would draw,
///        and marks their slots on the ground (only that without @p images).
/// @param outlines  Also outline the faces, those to erase included: in a view
///                  they are not painted from they may be edge on.
void draw_wall_ghosts(wish::imgui_renderer& r, const wish::context& s, ImDrawList* dl, const view_2d& view,
    const tile_target& t, const std::vector<wall_write>& writes, bool images = true, bool outlines = false) {
  const view_2d north = view.facing_north();
  for (const wall_write& write : writes) {
    const rect cell = t.map->grid(t.ts).cell_bounds(write.cell);
    const transform2d world = t.map->world_transform();
    const ImU32 color = write.value ? IM_COL32(255, 220, 60, 220) : IM_COL32(255, 80, 80, 230);
    // Mark the slot on the plane of its level.
    const float z = static_cast<float>(write.at.level) * (cell.max.y - cell.min.y) * world.m11;
    auto slot = [&](vec2 local) {
      const vec2 g = view.turn(world.apply(local));
      return to_im(north.to_screen_raised(g, {g.x, g.y - z}));
    };
    if (is_floor_like(write.at.face)) {
      const ImVec2 outline[4] = {slot(cell.min), slot({cell.max.x, cell.min.y}), slot(cell.max),
          slot({cell.min.x, cell.max.y})};
      dl->AddPolyline(outline, 4, color, ImDrawFlags_Closed, 2.0f);
    } else {
      const auto [from, to] = tile_face_segment(cell, write.at.face);
      dl->AddLine(slot(from), slot(to), color, 3.0f);
    }
    const bool image = images && write.value && t.atlas;
    if (!image && (!outlines || write.value))
      continue;
    const int32_t shape = write.value ? write.value : t.map->get_tile(write.cell, std::nullopt, write.at);
    for (const wall_draw& w : wall_preview(*t.map, write.cell, write.at, shape)) {
      const vec2 a = view.turn(w.left), b = view.turn(w.right);
      auto at = [&](vec2 g, float z) { return to_im(north.to_screen_raised(g, {g.x, g.y - z})); };
      ImVec2 quad[4] = {at(a, w.top), at(b, w.top), at(b, w.bottom), at(a, w.bottom)};
      if (w.flat())
        for (int i = 0; i < 4; ++i)
          quad[i] = at(view.turn(w.ground[i]), w.heights[i]);
      if (outlines)
        dl->AddPolyline(quad, 4, color, ImDrawFlags_Closed, 1.5f);
      if (!image)
        continue;
      const atlas_image_entry* entry = &t.atlas->image(w.image);
      ImTextureID tex = resolve_atlas_page_texture(
          r, *t.atlas, t.ts->definition().atlas, atlas_channel::Albedo, entry->page, s);
      if (!tex)
        continue;
      const float u0 = entry->uv.min.x, u1 = entry->uv.max.x;
      dl->AddImageQuad(tex, quad[0], quad[1], quad[2], quad[3], ImVec2(u0, entry->uv.min.y),
          ImVec2(u1, entry->uv.min.y), ImVec2(u1, entry->uv.max.y), ImVec2(u0, entry->uv.max.y),
          IM_COL32(255, 255, 255, 160));
    }
  }
}

/// @brief Tells the other Scene views what @p view, the one under the pointer,
///        previews this frame (spec/21_editor_ux/DESIGN.md section 4.1).
void share_tile_preview(context& gs, const tile_target& t, int32_t view, tile_preview preview) {
  preview.frame = ImGui::GetFrameCount();
  preview.view = view;
  preview.map = t.ref;
  gs.editor_manager->set_tile_preview(std::move(preview));
}

/// @brief Draws in Scene view @p scene_view the ghost another one shares.
void draw_shared_ghosts(wish::imgui_renderer& r, const wish::context& s, ImDrawList* dl, const context& gs,
    const view_2d& view, const tile_target& t, int32_t scene_view) {
  const tile_preview shared = gs.editor_manager->current_tile_preview();
  // A view drawn later in the frame than this one shared it in the previous.
  if (shared.view == scene_view || ImGui::GetFrameCount() - shared.frame > 1 ||
      shared.map.object_id != t.ref.object_id || shared.map.scene_name != t.ref.scene_name)
    return;
  const transform2d world = t.map->world_transform();
  const tile_grid grid = t.map->grid(t.ts);
  for (tile_coord c : shared.cells)
    draw_tile_outline(dl, view, world, grid.cell_polygon(c), IM_COL32(255, 220, 60, 200), 1.5f);
  draw_tile_ghosts(r, s, dl, view, t, shared.tiles);
  draw_wall_ghosts(r, s, dl, view, t, shared.walls, shared.wall_images, /*outlines=*/true);
}

/// @brief Whether tile @p id is one @p brush paints.
bool brush_paints(const tile_target& t, const tile_brush& brush, int32_t id) {
  const tile_def* def = t.ts->tile(id & kTileIdMask);
  return def && (brush.kind == tile_brush::kind_t::tile ? def->id == (brush.id & kTileIdMask) : def->group == brush.id);
}

/// @brief The ramp face the tile tool paints at @p cell (spec/54_tilemap_levels):
///        the quarter turn clockwise of a ramp of the brush's own tiles that is
///        there already, else one rising toward the editor's chosen side or,
///        without one, the way @p view looks.
/// @param turns  Set to whether it turns a ramp.
tile_face painted_ramp(const editor_manager& em, const tile_target& t, const view_2d& view, tile_coord cell,
    int32_t level, bool& turns) {
  constexpr tile_face kSide[] = {tile_face::north, tile_face::east, tile_face::south, tile_face::west};
  const tile_face there = t.map->ramp_at(cell, level);
  turns = is_ramp(there) &&
      brush_paints(t, em.current_tile_brush(), t.map->get_tile(cell, std::nullopt, {there, level}));
  if (turns)
    for (size_t i = 0; i < 4; ++i)
      if (ramp_toward(kSide[i]) == there)
        return ramp_toward(kSide[(i + 1) % 4]);
  const view_heading rise = em.tile_ramp_rise().value_or(quarter_heading(view.heading));
  return ramp_toward(kSide[static_cast<size_t>(rise) % 4]);
}

int32_t painted_level(const editor_manager& em) {
  return em.tile_level() + (em.current_tile_surface() == tile_surface::top ? 1 : 0);
}

float level_height(const tile_target& t, int32_t level) {
  return static_cast<float>(level) * t.map->level_unit();
}

/// @brief The cell under @p screen on the plane of @p level.
tile_coord level_cell(const tile_target& t, const view_2d& view, vec2 screen, int32_t level) {
  const auto point = view.point_on_floor(screen, level_height(t, level));
  return t.map->world_to_cell(t.ts, point ? *point : view.to_world(screen));
}

/// @brief The view a wall under the pointer is painted from: the view's own
///        direction, or in an isometric view, which shows two sides of every
///        block, the one of the near side on the hovered half of @p cell.
view_heading wall_heading(const tile_target& t, const view_2d& view, vec2 screen, int32_t level, tile_coord cell) {
  const view_heading quarter = quarter_heading(view.heading);
  if (!is_diagonal(view.heading))
    return quarter;
  const auto point = view.point_on_floor(screen, level_height(t, level));
  const transform2d world = t.map->world_transform();
  const vec2 centre = world.apply(t.map->grid(t.ts).cell_centre(cell));
  const vec2 off = view.turn_vector((point ? *point : view.to_world(screen)) - centre);
  return off.x > 0.0f ? turned_heading(quarter, -1) : quarter;
}

float facing_row(const view_2d& view, vec2 origin, vec2 cell, int32_t slice) {
  const bool sideways = view.heading == view_heading::east || view.heading == view_heading::west;
  const vec2 lo = origin +
      (sideways ? vec2{static_cast<float>(slice) * cell.x, 0.0f} : vec2{0.0f, static_cast<float>(slice) * cell.y});
  return std::max(view.turn(lo).y, view.turn(lo + cell).y);
}

/// @brief The stamp of @p brush if it is a block, which covers three sides of
///        a box of cells (spec/62_glb_import/DESIGN.md section 5).
const tile_group* block_brush(const tile_target& t, const tile_brush& brush) {
  const tile_group* g = brush.kind == tile_brush::kind_t::stamp ? t.ts->group(brush.id) : nullptr;
  return g && g->block_depth ? g : nullptr;
}

/// @brief What the eraser clears with a block brush: the whole block of the
///        brush over @p cell on @p level (nothing with @p exact, which erases
///        single faces), as writes of 0.
std::vector<wall_write> erased_block(
    const tile_target& t, const tile_brush& brush, tile_coord cell, int32_t level, bool exact) {
  if (exact || !block_brush(t, brush))
    return {};
  std::vector<wall_write> out = find_block_over(*t.map, *t.ts, cell, brush.id, level);
  for (wall_write& w : out)
    w.value = 0;
  return out;
}

/// @brief The tile tool on a map's faces (spec/53_view_directions
///        DESIGN section 4). Walls: the slot at the bottom of the hovered cell,
///        runs along the screen's horizontal axis, stamps rising level by
///        level. Floors above level 0 and block tops (4.1): the hovered cell
///        on that floor's plane, stamps laid flat. Sides: all four faces of
///        each block of a square brush or rectangle; a stamp gives each face
///        the column that falls on it along that face's run. A block stamp
///        stands on the hovered cell whatever the surface.
void handle_wall_tool(wish::imgui_renderer& r, const wish::context& s, gizmo_drag_state& state, context& gs,
    const tile_target& t, const view_2d& view, tile_tool tool, int32_t scene_view) {
  ImGuiIO& io = ImGui::GetIO();
  const bool exact = io.KeyShift;
  const tile_brush brush = gs.editor_manager->current_tile_brush();
  const int32_t size = gs.editor_manager->tile_brush_size();
  const tile_surface surface = gs.editor_manager->current_tile_surface();
  const bool floors =
      surface == tile_surface::floor || surface == tile_surface::top || surface == tile_surface::ramp;
  const bool sides = surface == tile_surface::sides;
  const tile_group* block = block_brush(t, brush);
  // Walls paint runs; floors and blocks paint areas.
  const bool area = floors || sides || block;
  const int32_t level = painted_level(*gs.editor_manager);
  const tile_coord cell = level_cell(t, view, to_vec(io.MousePos), level);
  // A stroke keeps to the side of the blocks and the ramp it began on.
  bool turns = false;
  if (!state.tile_stroke) {
    state.tile_heading = area ? quarter_heading(view.heading) : wall_heading(t, view, to_vec(io.MousePos), level, cell);
    state.tile_ramp = painted_ramp(*gs.editor_manager, t, view, cell, level, turns);
  }
  const view_heading heading = state.tile_heading;
  const tile_coord step = wall_run_step(heading);
  const tile_coord down = wall_run_step(turned_heading(heading, 1));
  ImDrawList* dl = ImGui::GetWindowDrawList();
  auto ghost = [&](std::vector<wall_write> writes, bool images) {
    draw_wall_ghosts(r, s, dl, view, t, writes, images);
    tile_preview preview;
    preview.walls = std::move(writes);
    preview.wall_images = images;
    share_tile_preview(gs, t, scene_view, std::move(preview));
  };
  auto along = [&](tile_coord from, int32_t n) { return tile_coord{from.x + n * step.x, from.y + n * step.y}; };
  auto below = [&](tile_coord from, int32_t n) { return tile_coord{from.x + n * down.x, from.y + n * down.y}; };
  // Ramps are floors that rise toward one side (spec/54).
  const face_ref floor_at{surface == tile_surface::ramp ? state.tile_ramp : tile_face::floor, level};
  // A stamp placed whole; on block sides it is split into columns instead.
  const bool stamped = brush.kind == tile_brush::kind_t::stamp && tool != tile_tool::erase && (!sides || block);

  auto id_at = [&](tile_coord c) {
    if (brush.kind == tile_brush::kind_t::terrain) {
      // Transitions are for floors: a terrain paints its full tiles.
      const std::vector<int32_t> full(kTileVertices, brush.id);
      return pick_weighted(t.ts->candidates(full), c, t.seed);
    }
    return brush.id;
  };
  // The stamp's layout laid on the floor, columns to the screen's right.
  auto floor_stamp = [&](tile_coord c) {
    std::vector<wall_write> out;
    const tile_group* whole = t.ts->group(brush.id);
    if (!whole || whole->kind != tile_group_kind::Stamp || whole->variants.empty())
      return out;
    const tile_group g = crop_stamp(*whole, brush.region);
    const size_t variant = brush.variant >= 0 && brush.variant < static_cast<int32_t>(g.variants.size())
        ? static_cast<size_t>(brush.variant)
        : 0;
    const auto& layout = g.variants[variant];
    for (size_t i = 0; i < layout.size(); ++i) {
      const int32_t col = static_cast<int32_t>(i) % g.size[0] - g.anchor[0];
      const int32_t row = static_cast<int32_t>(i) / g.size[0] - g.anchor[1];
      if (layout[i])
        out.push_back({below(along(c, col), row), floor_at, layout[i]});
    }
    return out;
  };
  // The faces of the block at @p c painted from the view @p h.
  auto face_writes = [&](tile_coord c, view_heading h, tile_tool how) {
    if (how == tile_tool::erase)
      return erase_wall(*t.map, c, h, exact, level);
    const tile_edge slot = wall_slot(c, h);
    if (brush.kind == tile_brush::kind_t::stamp) {
      const tile_group* g = t.ts->group(brush.id);
      if (!g)
        return std::vector<wall_write>{};
      stamp_region column = brush.region;
      if (column[2] <= 0 || column[3] <= 0)
        column = {0, 0, g->size[0], g->size[1]};
      const tile_coord run = wall_run_step(h);
      const int32_t width = std::max(column[2], 1);
      column[0] += ((c.x * run.x + c.y * run.y) % width + width) % width;
      column[2] = 1;
      return place_wall_stamp(*t.ts, c, h, brush.id, brush.variant, t.seed, column, level);
    }
    const int32_t id = id_at(slot.cell);
    return id ? std::vector<wall_write>{{slot.cell, {slot.face, level}, id}} : std::vector<wall_write>{};
  };
  auto surface_writes = [&](tile_coord c, tile_tool how) {
    if (block && how != tile_tool::erase)
      return place_wall_stamp(*t.ts, c, heading, brush.id, brush.variant, t.seed, brush.region, level);
    if (floors) {
      if (how == tile_tool::erase) {
        // The ramp tool erases a ramp of any direction.
        const face_ref gone{surface == tile_surface::ramp ? t.map->ramp_at(c, level) : tile_face::floor, level};
        if (gone.is_default()) { // the ground, reached with a block brush
          const paint_result r = erase_cells(*t.map, *t.ts, {c}, !exact);
          std::vector<wall_write> out;
          for (tile_coord e : r.cells)
            out.push_back({e, gone, 0});
          return out;
        }
        return is_floor_like(gone.face) && t.map->get_tile(c, std::nullopt, gone)
            ? std::vector<wall_write>{{c, gone, 0}}
            : std::vector<wall_write>{};
      }
      if (brush.kind == tile_brush::kind_t::stamp)
        return floor_stamp(c);
      const int32_t id = id_at(c);
      return id ? std::vector<wall_write>{{c, floor_at, id}} : std::vector<wall_write>{};
    }
    if (sides) {
      std::vector<wall_write> out;
      for (const view_heading h :
          {view_heading::north, view_heading::east, view_heading::south, view_heading::west}) {
        const auto one = face_writes(c, h, how);
        out.insert(out.end(), one.begin(), one.end());
      }
      return out;
    }
    if (how != tile_tool::erase && brush.kind == tile_brush::kind_t::stamp)
      return place_wall_stamp(*t.ts, c, heading, brush.id, brush.variant, t.seed, brush.region, level);
    return face_writes(c, heading, how);
  };
  auto writes_at = [&](tile_coord c, tile_tool how) {
    if (how != tile_tool::erase)
      return surface_writes(c, how);
    if (auto whole = erased_block(t, brush, c, level, exact); !whole.empty())
      return whole;
    auto out = surface_writes(c, how);
    return exact ? out : with_whole_blocks(*t.map, *t.ts, std::move(out));
  };
  auto brush_writes = [&](tile_coord c) {
    std::vector<wall_write> out;
    const int32_t n = stamped ? 1 : size;
    // A wall brush is a run; a floor or block brush a square.
    for (int32_t j = 0; j < (area ? n : 1); ++j)
      for (int32_t i = 0; i < n; ++i) {
        const auto one = writes_at(below(along(c, i - n / 2), area ? j - n / 2 : 0), tool);
        out.insert(out.end(), one.begin(), one.end());
      }
    return out;
  };
  // The run from the stroke's start to the hovered column.
  auto rect_writes = [&] {
    const tile_coord start = state.tile_rect_start;
    if (block) {
      // As many whole blocks as fit, along the map's own axes.
      std::vector<wall_write> out;
      const int32_t width = block->size[0] - block->block_depth, depth = block->block_depth;
      for (int32_t y = std::min(start.y, cell.y); y + depth - 1 <= std::max(start.y, cell.y); y += depth)
        for (int32_t x = std::min(start.x, cell.x); x + width - 1 <= std::max(start.x, cell.x); x += width) {
          const auto one = writes_at({x + block->anchor[0], y + block->anchor[1]}, tile_tool::brush);
          out.insert(out.end(), one.begin(), one.end());
        }
      return out;
    }
    const int32_t end = (cell.x - start.x) * step.x + (cell.y - start.y) * step.y;
    // Floors and blocks fill the rectangle; walls only its run.
    const int32_t depth = area ? (cell.x - start.x) * down.x + (cell.y - start.y) * down.y : 0;
    int32_t width = 1, height = 1;
    if (stamped)
      if (const tile_group* g = t.ts->group(brush.id)) {
        width = std::max(crop_stamp(*g, brush.region).size[0], 1);
        height = std::max(crop_stamp(*g, brush.region).size[1], 1);
      }
    std::vector<wall_write> out;
    for (int32_t j = std::min(0, depth); j <= std::max(0, depth); j += height)
      for (int32_t i = std::min(0, end); i <= std::max(0, end); i += width) {
        const auto one = writes_at(below(along(start, i), j), tile_tool::brush);
        out.insert(out.end(), one.begin(), one.end());
      }
    return out;
  };
  auto overlaps_last = [&](const std::vector<wall_write>& writes) {
    for (const wall_write& w : writes)
      if (std::find(state.tile_last_stamp.begin(), state.tile_last_stamp.end(), w.cell) !=
          state.tile_last_stamp.end())
        return true;
    return false;
  };
  auto remember = [&](const std::vector<wall_write>& writes) {
    state.tile_last_stamp.clear();
    for (const wall_write& w : writes)
      state.tile_last_stamp.push_back(w.cell);
  };

  if (state.tile_stroke) {
    if (tool == tile_tool::rect) {
      const std::vector<wall_write> preview = rect_writes();
      ghost(preview, true);
      if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        apply_wall_stroke(state, t, preview);
        state.tile_last = cell;
        commit_tile_stroke(state, gs);
      }
      return;
    }
    if (!(cell == state.tile_last)) {
      const auto path = t.map->grid(t.ts).line(state.tile_last, cell);
      for (size_t i = 1; i < path.size(); ++i) {
        const std::vector<wall_write> next = brush_writes(path[i]);
        if (stamped && tool == tile_tool::brush) {
          if (overlaps_last(next))
            continue;
          remember(next);
        }
        apply_wall_stroke(state, t, next);
      }
      state.tile_last = cell;
    }
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left) || !ImGui::IsMouseDown(ImGuiMouseButton_Left))
      commit_tile_stroke(state, gs);
    return;
  }
  if (!ImGui::IsItemHovered())
    return;

  // The ghost of the next turn would hide the ramp a click just painted.
  if (tool != tile_tool::pick)
    ghost(brush_writes(cell),
        !(turns && surface == tile_surface::ramp) && (tool == tile_tool::erase || !just_painted(state, cell)));
  if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    return;
  state.tile_target = t.ref;
  state.wall_old.clear();
  state.tile_last_stamp.clear();
  state.tile_last = cell;
  // The picker and fill read a ramp of any direction under the pointer.
  const tile_face hovered_ramp = surface == tile_surface::ramp ? t.map->ramp_at(cell, level) : tile_face::floor;
  const tile_edge slot = floors ? tile_edge{cell, is_ramp(hovered_ramp) ? hovered_ramp : floor_at.face}
                                : wall_slot(cell, heading);
  switch (tool) {
  case tile_tool::pick: {
    const tile_def* def = t.ts->tile(t.map->get_tile(slot.cell, std::nullopt, {slot.face, level}) & kTileIdMask);
    if (!def)
      break;
    const tile_group* g = t.ts->group(def->group);
    tile_brush picked{tile_brush::kind_t::tile, def->id, -1};
    if (!exact && g)
      picked = {g->kind == tile_group_kind::Stamp ? tile_brush::kind_t::stamp : tile_brush::kind_t::terrain, g->id, -1};
    gs.editor_manager->set_tile_brush(picked);
    break;
  }
  case tile_tool::fill: {
    // The unbroken run of one value along the wall line, or the connected
    // area of one value on a raised floor.
    const face_ref at{slot.face, level};
    const int32_t value = t.map->get_tile(slot.cell, std::nullopt, at);
    if (!value || brush.kind == tile_brush::kind_t::stamp)
      break;
    std::vector<wall_write> writes;
    if (area) {
      std::set<std::pair<int32_t, int32_t>> seen{{slot.cell.x, slot.cell.y}};
      std::vector<tile_coord> open{slot.cell};
      while (!open.empty() && seen.size() < 4096) {
        const tile_coord c = open.back();
        open.pop_back();
        const auto one = writes_at(c, tile_tool::brush);
        writes.insert(writes.end(), one.begin(), one.end());
        for (const tile_coord next : {tile_coord{c.x + 1, c.y}, tile_coord{c.x - 1, c.y}, tile_coord{c.x, c.y + 1},
                 tile_coord{c.x, c.y - 1}})
          if (t.map->get_tile(next, std::nullopt, at) == value && seen.insert({next.x, next.y}).second)
            open.push_back(next);
      }
      apply_wall_stroke(state, t, writes);
      commit_tile_stroke(state, gs);
      break;
    }
    for (const int sign : {1, -1})
      for (int32_t i = sign == 1 ? 0 : 1; i < 4096; ++i) {
        const tile_coord c = along(slot.cell, sign * i);
        if (t.map->get_tile(c, std::nullopt, at) != value)
          break;
        writes.push_back({c, at, id_at(c)});
      }
    apply_wall_stroke(state, t, writes);
    commit_tile_stroke(state, gs);
    break;
  }
  case tile_tool::rect:
    state.tile_stroke = true;
    state.tile_rect_start = cell;
    break;
  case tile_tool::brush:
  case tile_tool::erase: {
    state.tile_stroke = true;
    state.tile_last = cell;
    const std::vector<wall_write> first = brush_writes(cell);
    if (stamped && tool == tile_tool::brush)
      remember(first);
    apply_wall_stroke(state, t, first);
    break;
  }
  case tile_tool::none:
    break;
  }
}

/**
 * @brief The Scene view's tile tool (spec/30_tilemaps/DESIGN.md section
 *        6.1): grid overlay, brush preview, and brush/rectangle/fill/
 *        erase/picker input on the selected tilemap, each stroke committed
 *        as one undoable `set_tiles` call. Alt held picks; Shift paints
 *        exact (no transitions) or erases single stamp pieces.
 */
/// @brief The tile tool in a side view (spec/55_side_view/DESIGN.md section
///        4): the painted plane is columns along the screen and levels up it,
///        on the depth row or column its slice control names. Brush and rectangle cover
///        areas of that plane; stamps rise level by level.
void handle_side_tool(wish::imgui_renderer& r, const wish::context& s, gizmo_drag_state& state, context& gs,
    const tile_target& t, const view_2d& view, tile_tool tool, int32_t scene_view) {
  ImGuiIO& io = ImGui::GetIO();
  const view_heading heading = view.heading;
  const tile_coord step = wall_run_step(heading);
  const tile_coord down = wall_run_step(turned_heading(heading, 1));
  const tile_brush brush = gs.editor_manager->current_tile_brush();
  const tile_surface surface = gs.editor_manager->current_tile_surface();
  const int32_t slice = gs.editor_manager->tile_slice(slice_axis(view.pitch, heading));
  const int32_t size = gs.editor_manager->tile_brush_size();
  const float cell_height = level_height(t, 1);
  if (cell_height <= 0.0f)
    return;
  const tile_group* block = block_brush(t, brush);

  // The paint plane: x is a cell's place along the screen, y its level.
  const transform2d map_world = t.map->world_transform();
  const vec2 cell_size{t.map->grid(t.ts).cell_size().x * std::abs(map_world.m00),
      t.map->grid(t.ts).cell_size().y * std::abs(map_world.m11)};
  const float row = facing_row(view, {map_world.tx, map_world.ty}, cell_size, slice);
  const vec2 on_plane = view.point_on_row(to_vec(io.MousePos), row);
  const tile_coord under = t.map->world_to_cell(t.ts, view.unturn({on_plane.x, row}));
  const tile_coord hovered{
      under.x * step.x + under.y * step.y, static_cast<int32_t>(std::floor(on_plane.y / cell_height))};
  auto ground_cell = [&](int32_t column) {
    tile_coord c{column * step.x, column * step.y};
    if (down.x != 0)
      c.x = slice;
    else
      c.y = slice;
    return c;
  };

  bool turns = false;
  if (!state.tile_stroke)
    state.tile_ramp = painted_ramp(*gs.editor_manager, t, view, ground_cell(hovered.x), hovered.y, turns);

  std::vector<view_heading> sides{heading};
  if (surface == tile_surface::sides)
    sides = {view_heading::north, view_heading::east, view_heading::south, view_heading::west};
  // The faces painted at @p at; those @p there already include a ramp of any
  // direction.
  auto face_refs = [&](tile_coord at, bool there = false) {
    std::vector<std::pair<tile_coord, face_ref>> out;
    const tile_coord c = ground_cell(at.x);
    if (surface == tile_surface::ramp) {
      const tile_face ramp = there ? t.map->ramp_at(c, at.y) : state.tile_ramp;
      out.push_back({c, {is_ramp(ramp) ? ramp : state.tile_ramp, at.y}});
    } else if (surface == tile_surface::floor || surface == tile_surface::top) {
      out.push_back({c, {tile_face::floor, at.y + (surface == tile_surface::top ? 1 : 0)}});
    } else {
      for (const view_heading h : sides) {
        const tile_edge edge = wall_slot(c, h);
        out.push_back({edge.cell, {edge.face, at.y}});
      }
    }
    return out;
  };
  auto writes_at = [&](tile_coord at, tile_tool how) {
    std::vector<wall_write> out;
    if (how != tile_tool::erase && block)
      return place_wall_stamp(
          *t.ts, ground_cell(at.x), heading, brush.id, brush.variant, t.seed, brush.region, at.y);
    if (how != tile_tool::erase && brush.kind == tile_brush::kind_t::stamp) {
      if (surface != tile_surface::floor && surface != tile_surface::top && surface != tile_surface::ramp)
        for (const view_heading h : sides) {
          const auto one = place_wall_stamp(
              *t.ts, ground_cell(at.x), h, brush.id, brush.variant, t.seed, brush.region, at.y);
          out.insert(out.end(), one.begin(), one.end());
        }
      return out;
    }
    if (how == tile_tool::erase)
      if (auto whole = erased_block(t, brush, ground_cell(at.x), at.y, io.KeyShift); !whole.empty())
        return whole;
    for (const auto& [c, ref] : face_refs(at, how == tile_tool::erase)) {
      int32_t value = 0;
      if (how != tile_tool::erase) {
        value = brush.id;
        if (brush.kind == tile_brush::kind_t::terrain) {
          const std::vector<int32_t> full(kTileVertices, brush.id);
          value = pick_weighted(t.ts->candidates(full), {at.x, at.y}, t.seed);
        }
        if (!value)
          continue;
      } else if (!t.map->get_tile(c, std::nullopt, ref)) {
        continue;
      }
      out.push_back({c, ref, value});
    }
    if (how == tile_tool::erase && !io.KeyShift)
      return with_whole_blocks(*t.map, *t.ts, std::move(out));
    return out;
  };
  const bool stamped = brush.kind == tile_brush::kind_t::stamp && tool != tile_tool::erase;
  auto append = [](std::vector<wall_write>& out, const std::vector<wall_write>& more) {
    out.insert(out.end(), more.begin(), more.end());
  };
  // Facing faces take terrain with its transitions (Shift: full tiles only).
  auto autotiles = [&](tile_tool how) {
    return how != tile_tool::erase && brush.kind == tile_brush::kind_t::terrain && !io.KeyShift &&
        surface != tile_surface::floor && surface != tile_surface::top && surface != tile_surface::ramp;
  };
  auto terrain_writes = [&](const std::vector<tile_coord>& cells) {
    const paint_result painted = paint_plane_terrain(*t.map, *t.ts, cells, brush.id, t.seed, [&](tile_coord p) {
      const tile_edge edge = wall_slot(ground_cell(p.x), heading);
      return std::pair<tile_coord, face_ref>{edge.cell, {edge.face, p.y}};
    });
    std::vector<wall_write> out;
    for (size_t i = 0; i < painted.cells.size(); ++i)
      for (const auto& [c, ref] : face_refs(painted.cells[i]))
        out.push_back({c, ref, painted.ids[i]});
    return out;
  };
  auto paint_cells = [&](const std::vector<tile_coord>& cells, tile_tool how) {
    if (autotiles(how))
      return terrain_writes(cells);
    std::vector<wall_write> out;
    for (tile_coord p : cells)
      append(out, writes_at(p, how));
    return out;
  };
  auto brush_writes = [&](tile_coord at) {
    std::vector<tile_coord> cells;
    const int32_t n = stamped ? 1 : size;
    for (int32_t j = 0; j < n; ++j)
      for (int32_t i = 0; i < n; ++i)
        cells.push_back({at.x + i - n / 2, at.y - (j - n / 2)});
    return paint_cells(cells, tool);
  };
  auto rect_writes = [&] {
    const tile_coord a = state.tile_rect_start;
    int32_t width = 1, rows = 1;
    if (stamped)
      if (const tile_group* g = t.ts->group(brush.id)) {
        width = std::max(crop_stamp(*g, brush.region).size[0], 1);
        rows = std::max(crop_stamp(*g, brush.region).size[1], 1);
      }
    if (block) {
      width = down.x != 0 ? block->block_depth : block->size[0] - block->block_depth;
      rows = block->size[1] - block->block_depth;
    }
    std::vector<tile_coord> cells;
    for (int32_t y = std::min(a.y, hovered.y); y <= std::max(a.y, hovered.y); y += rows)
      for (int32_t x = std::min(a.x, hovered.x); x <= std::max(a.x, hovered.x); x += width)
        cells.push_back({x, y});
    return paint_cells(cells, tile_tool::brush);
  };

  ImDrawList* dl = ImGui::GetWindowDrawList();
  auto ghost = [&](std::vector<wall_write> writes, bool images) {
    draw_wall_ghosts(r, s, dl, view, t, writes, images);
    tile_preview preview;
    preview.walls = std::move(writes);
    preview.wall_images = images;
    share_tile_preview(gs, t, scene_view, std::move(preview));
  };
  if (state.tile_stroke) {
    if (tool == tile_tool::rect) {
      const std::vector<wall_write> preview = rect_writes();
      ghost(preview, true);
      if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        apply_wall_stroke(state, t, preview);
        state.tile_last = hovered;
        commit_tile_stroke(state, gs);
      }
      return;
    }
    if (!(hovered == state.tile_last)) {
      // Every plane cell between the last and this one.
      const tile_coord from = state.tile_last;
      const int32_t n = std::max(std::abs(hovered.x - from.x), std::abs(hovered.y - from.y));
      for (int32_t i = 1; i <= n; ++i)
        if (!stamped)
          apply_wall_stroke(state, t,
              brush_writes({from.x + (hovered.x - from.x) * i / n, from.y + (hovered.y - from.y) * i / n}));
      state.tile_last = hovered;
    }
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left) || !ImGui::IsMouseDown(ImGuiMouseButton_Left))
      commit_tile_stroke(state, gs);
    return;
  }
  if (!ImGui::IsItemHovered())
    return;
  if (tool != tile_tool::pick)
    ghost(brush_writes(hovered),
        !(turns && surface == tile_surface::ramp) && (tool == tile_tool::erase || !just_painted(state, hovered)));
  if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    return;
  state.tile_target = t.ref;
  state.wall_old.clear();
  state.tile_last_stamp.clear();
  state.tile_last = hovered;
  const auto [cell, at] = face_refs(hovered, true).front();
  switch (tool) {
  case tile_tool::pick: {
    const tile_def* def = t.ts->tile(t.map->get_tile(cell, std::nullopt, at) & kTileIdMask);
    if (!def)
      break;
    const tile_group* g = t.ts->group(def->group);
    tile_brush picked{tile_brush::kind_t::tile, def->id, -1};
    if (!io.KeyShift && g)
      picked = {g->kind == tile_group_kind::Stamp ? tile_brush::kind_t::stamp : tile_brush::kind_t::terrain, g->id, -1};
    gs.editor_manager->set_tile_brush(picked);
    break;
  }
  case tile_tool::fill: {
    const int32_t value = t.map->get_tile(cell, std::nullopt, at);
    if (!value || brush.kind == tile_brush::kind_t::stamp)
      break;
    auto value_at = [&](tile_coord p) {
      const auto [c, ref] = face_refs(p, true).front();
      return t.map->get_tile(c, std::nullopt, ref);
    };
    std::set<std::pair<int32_t, int32_t>> seen{{hovered.x, hovered.y}};
    std::vector<tile_coord> open{hovered};
    std::vector<tile_coord> region;
    while (!open.empty() && seen.size() < 4096) {
      const tile_coord p = open.back();
      open.pop_back();
      region.push_back(p);
      for (const tile_coord next : {tile_coord{p.x + 1, p.y}, tile_coord{p.x - 1, p.y}, tile_coord{p.x, p.y + 1},
               tile_coord{p.x, p.y - 1}})
        if (value_at(next) == value && seen.insert({next.x, next.y}).second)
          open.push_back(next);
    }
    apply_wall_stroke(state, t, paint_cells(region, tile_tool::brush));
    commit_tile_stroke(state, gs);
    break;
  }
  case tile_tool::rect:
    state.tile_stroke = true;
    state.tile_rect_start = hovered;
    break;
  case tile_tool::brush:
  case tile_tool::erase:
    state.tile_stroke = true;
    state.tile_last = hovered;
    apply_wall_stroke(state, t, brush_writes(hovered));
    break;
  case tile_tool::none:
    break;
  }
}

void draw_and_handle_tile_tool(wish::imgui_renderer& r, const wish::ui_element& node, const wish::context& s,
    const view_2d& base, int32_t scene_view) {
  auto& gs = const_cast<context&>(static_cast<const context&>(s));
  if (!gs.editor_manager)
    return;
  gizmo_drag_state& state = gizmo_state_for(node);
  if (!ImGui::IsItemHovered())
    state.tile_fresh = false;
  auto target = selected_tilemap(gs);
  if (target)
    target->seed = static_cast<int32_t>(
        static_cast<uint32_t>(target->map->seed()) + gs.editor_manager->tile_roll() * 0x9E3779B9u);
  if (!target) {
    if (state.tile_stroke)
      commit_tile_stroke(state, gs);
    return;
  }
  if (ImGui::IsItemHovered()) {
    handle_tile_tool_keys(gs, *target);
    if (target->map->takes_structure(target->ts) && !state.tile_stroke) {
      auto& em = *gs.editor_manager;
      const bool next_surface = ImGui::IsKeyPressed(ImGuiKey_T, false);
      if (next_surface) // Floor, Wall, Sides, Top, Ramp
        em.set_tile_surface(static_cast<tile_surface>((static_cast<int>(em.current_tile_surface()) + 1) % 5));
      const bool highlight = ImGui::IsKeyPressed(ImGuiKey_H, false) && !ImGui::GetIO().KeyCtrl;
      if (highlight)
        em.set_highlight_tile_slice(!em.highlight_tile_slice());
      const int rise = (ImGui::IsKeyPressed(ImGuiKey_PageUp, false) ? 1 : 0) -
          (ImGui::IsKeyPressed(ImGuiKey_PageDown, false) ? 1 : 0);
      // The slice this view paints on.
      const tile_axis axis = slice_axis(base.pitch, base.heading);
      if (rise)
        em.set_tile_slice(axis, em.tile_slice(axis) + rise);
      if (next_surface || highlight || rise)
        em.notify_view_changed();
    }
  }
  tile_tool tool = gs.editor_manager->current_tile_tool();
  if (tool == tile_tool::none) {
    if (state.tile_stroke)
      commit_tile_stroke(state, gs);
    return;
  }
  ImGuiIO& io = ImGui::GetIO();
  if (io.KeyAlt && !state.tile_stroke)
    tool = tile_tool::pick;
  const bool exact = io.KeyShift;
  const tile_brush brush = gs.editor_manager->current_tile_brush();
  const int32_t size = gs.editor_manager->tile_brush_size();
  const view_2d view = object_view(base, *target->obj);
  const tile_grid grid = target->map->grid(target->ts);
  const transform2d world = target->map->world_transform();
  const tile_coord cell = level_cell(*target, view, to_vec(io.MousePos), 0);
  ImDrawList* dl = ImGui::GetWindowDrawList();
  if (!state.tile_stroke && !ImGui::IsItemHovered())
    draw_shared_ghosts(r, s, dl, gs, view, *target, scene_view);

  if (view.pitch == view_pitch::side) {
    // Only a map that takes walls has faces a side view can show.
    if (target->map->takes_structure(target->ts))
      handle_side_tool(r, s, state, gs, *target, view, tool, scene_view);
    return;
  }
  const int32_t level = target->map->takes_structure(target->ts) ? painted_level(*gs.editor_manager) : 0;
  // Under perspective the active plane's grid is already drawn.
  if (gs.editor_manager->show_tile_grid() && view.perspective == 0.0f) {
    // The grid of the active level lies that many cells up the screen.
    view_2d raised = view;
    raised.lift += level_height(*target, level);
    draw_tile_grid(dl, raised, *target);
  }
  // A block brush places and erases faces on every surface; the picker and
  // fill read the surface chosen.
  const bool block = block_brush(*target, brush) && tool != tile_tool::pick && tool != tile_tool::fill;
  if (target->map->takes_structure(target->ts) &&
      (gs.editor_manager->current_tile_surface() != tile_surface::floor || level != 0 || block)) {
    handle_wall_tool(r, s, state, gs, *target, view, tool, scene_view);
    return;
  }
  for (tile_coord c : state.tile_unresolved)
    draw_tile_outline(dl, view, world, grid.cell_polygon(c), IM_COL32(255, 40, 40, 255), 2.0f);

  auto brush_cells = [&](tile_coord c) {
    return brush.kind == tile_brush::kind_t::stamp && tool != tile_tool::erase ? std::vector<tile_coord>{c}
                                                                               : grid.brush(c, size);
  };
  auto stamp_overlaps_last = [&](const paint_result& p) {
    for (tile_coord c : p.cells)
      if (std::find(state.tile_last_stamp.begin(), state.tile_last_stamp.end(), c) != state.tile_last_stamp.end())
        return true;
    return false;
  };

  // Continue or finish a stroke.
  if (state.tile_stroke) {
    if (tool == tile_tool::rect) {
      std::vector<tile_coord> area = brush.kind == tile_brush::kind_t::stamp
          ? stamp_anchors(*target, brush, state.tile_rect_start, cell)
          : rect_cells(state.tile_rect_start, cell);
      paint_result preview = tile_brush_result(*target, tool, brush, area, exact);
      draw_tile_ghosts(r, s, dl, view, *target, preview);
      share_tile_preview(gs, *target, scene_view, {.cells = preview.cells, .tiles = preview});
      if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        apply_tile_stroke(state, gs, *target, preview);
        state.tile_last = cell;
        commit_tile_stroke(state, gs);
      }
      return;
    }
    if (!(cell == state.tile_last)) {
      auto path = grid.line(state.tile_last, cell);
      for (size_t i = 1; i < path.size(); ++i) {
        paint_result step = tile_brush_result(*target, tool, brush, brush_cells(path[i]), exact);
        if (brush.kind == tile_brush::kind_t::stamp && tool == tile_tool::brush) {
          if (stamp_overlaps_last(step))
            continue;
          state.tile_last_stamp = step.cells;
        }
        apply_tile_stroke(state, gs, *target, step);
      }
      state.tile_last = cell;
    }
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left) || !ImGui::IsMouseDown(ImGuiMouseButton_Left))
      commit_tile_stroke(state, gs);
    return;
  }

  if (!ImGui::IsItemHovered())
    return;

  // Hover: brush outline and a ghost of what a click would paint.
  tile_preview preview;
  preview.cells = brush_cells(cell);
  for (tile_coord c : preview.cells)
    draw_tile_outline(dl, view, world, grid.cell_polygon(c), IM_COL32(255, 220, 60, 200), 1.5f);
  if (tool == tile_tool::erase || (tool == tile_tool::brush && !just_painted(state, cell))) {
    preview.tiles = tile_brush_result(*target, tool, brush, preview.cells, exact);
    draw_tile_ghosts(r, s, dl, view, *target, preview.tiles);
  }
  share_tile_preview(gs, *target, scene_view, std::move(preview));

  if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    return;
  state.tile_target = target->ref;
  state.tile_old.clear();
  state.tile_last_stamp.clear();
  state.tile_last = cell;
  switch (tool) {
  case tile_tool::pick:
    pick_tile_brush(gs, *target, cell, exact);
    break;
  case tile_tool::fill: {
    std::vector<tile_coord> region = fill_region(*target->map, *target->ts, cell, brush.kind == tile_brush::kind_t::tile);
    if (brush.kind != tile_brush::kind_t::stamp) {
      apply_tile_stroke(state, gs, *target, tile_brush_result(*target, tile_tool::brush, brush, region, exact));
      commit_tile_stroke(state, gs);
    }
    break;
  }
  case tile_tool::rect:
    state.tile_stroke = true;
    state.tile_rect_start = cell;
    break;
  case tile_tool::brush:
  case tile_tool::erase: {
    state.tile_stroke = true;
    state.tile_last = cell;
    paint_result first = tile_brush_result(*target, tool, brush, brush_cells(cell), exact);
    if (brush.kind == tile_brush::kind_t::stamp && tool == tile_tool::brush)
      state.tile_last_stamp = first.cells;
    apply_tile_stroke(state, gs, *target, first);
    break;
  }
  case tile_tool::none:
    break;
  }
}

/// @brief The `TileStampPicker` drag in progress, in stamp cells.
class stamp_picker_state : public bison::userdata {
 public:
  bool dragging = false;
  tile_coord start{};
};

void draw_stamp_picker(wish::imgui_renderer& r, const wish::ui_element& node, const wish::context& s) {
  auto& gs = const_cast<context&>(static_cast<const context&>(s));
  if (!gs.editor_manager)
    return;
  tile_brush brush = gs.editor_manager->current_tile_brush();
  auto target = brush.kind == tile_brush::kind_t::stamp ? selected_tilemap(gs) : std::nullopt;
  const tile_group* g = target ? target->ts->group(brush.id) : nullptr;
  if (!g || g->variants.empty() || !target->atlas)
    return;
  auto state = std::dynamic_pointer_cast<stamp_picker_state>(node.getUserdata());
  if (!state) {
    state = std::make_shared<stamp_picker_state>();
    const_cast<wish::ui_element&>(node).setUserdata(state);
  }
  const auto& layout = g->variants[static_cast<size_t>(
      std::clamp<int32_t>(brush.variant, 0, static_cast<int32_t>(g->variants.size()) - 1))];
  const int32_t cols = g->size[0], rows = g->size[1];
  const float cell = static_cast<float>(std::max(node.get_as<int32_t>("cell"_key, 32), 8));
  const ImVec2 size{static_cast<float>(cols) * cell, static_cast<float>(rows) * cell};
  const float max_height = node.get_as<float>("max_height"_key, 480.0f);

  ImGui::TextUnformatted("Drag to paint part of the stamp");
  const float height = std::min(size.y, max_height) + ImGui::GetStyle().ScrollbarSize + 2.0f;
  if (ImGui::BeginChild("##stamp_picker", ImVec2(0.0f, height), ImGuiChildFlags_None,
          ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoMove)) {
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::InvisibleButton("##cells", size);
    const vec2 page = target->atlas->page_size();
    for (size_t i = 0; i < layout.size() && cols > 0; ++i) {
      const tile_def* def = layout[i] ? target->ts->tile(layout[i]) : nullptr;
      const int32_t tile_image = def ? target->ts->image_at(*def, *target->atlas, 0.0) : -1;
      if (tile_image < 0)
        continue;
      const atlas_image_entry* entry = &target->atlas->image(tile_image);
      ImTextureID tex = resolve_atlas_page_texture(
          r, *target->atlas, target->ts->definition().atlas, atlas_channel::Albedo, entry->page, s);
      if (!tex)
        continue;
      const ImVec2 at{origin.x + static_cast<float>(static_cast<int32_t>(i) % cols) * cell,
          origin.y + static_cast<float>(static_cast<int32_t>(i) / cols) * cell};
      // Images larger than a tile are fitted into their cell.
      const float w = (entry->uv.max.x - entry->uv.min.x) * page.x;
      const float h = (entry->uv.max.y - entry->uv.min.y) * page.y;
      const float scale = cell / std::max(std::max(w, h), 1.0f);
      dl->AddImage(tex, at, ImVec2(at.x + w * scale, at.y + h * scale), ImVec2(entry->uv.min.x, entry->uv.min.y),
          ImVec2(entry->uv.max.x, entry->uv.max.y));
    }

    auto cell_at = [&](ImVec2 p) {
      return tile_coord{std::clamp(static_cast<int32_t>(std::floor((p.x - origin.x) / cell)), 0, cols - 1),
          std::clamp(static_cast<int32_t>(std::floor((p.y - origin.y) / cell)), 0, rows - 1)};
    };
    const tile_coord now = cell_at(ImGui::GetIO().MousePos);
    if (ImGui::IsItemActivated()) {
      state->dragging = true;
      state->start = now;
    }
    stamp_region shown = brush.region[2] > 0 ? brush.region : stamp_region{0, 0, cols, rows};
    if (state->dragging) {
      shown = {std::min(state->start.x, now.x), std::min(state->start.y, now.y),
          std::abs(now.x - state->start.x) + 1, std::abs(now.y - state->start.y) + 1};
      if (!ImGui::IsItemActive()) {
        state->dragging = false;
        brush.region = shown == stamp_region{0, 0, cols, rows} ? stamp_region{} : shown;
        gs.editor_manager->set_tile_brush(brush);
        const tile_tool tool = gs.editor_manager->current_tile_tool();
        if (tool == tile_tool::none || tool == tile_tool::pick || tool == tile_tool::erase)
          gs.editor_manager->set_tile_tool(tile_tool::brush);
      }
    }
    const ImVec2 lo{origin.x + static_cast<float>(shown[0]) * cell, origin.y + static_cast<float>(shown[1]) * cell};
    const ImVec2 hi{lo.x + static_cast<float>(shown[2]) * cell, lo.y + static_cast<float>(shown[3]) * cell};
    // Nothing is highlighted while the whole stamp is the brush.
    if (state->dragging || brush.region[2] > 0) {
      dl->AddRectFilled(lo, hi, IM_COL32(80, 160, 255, 60));
      dl->AddRect(lo, hi, IM_COL32(120, 190, 255, 255), 0.0f, 0, 2.0f);
    }
  }
  ImGui::EndChild();
}

} // namespace bdg::genie::viewport

#endif // GENIE_PLAYER_ONLY

#endif // WISH_IMGUI_ENABLED
