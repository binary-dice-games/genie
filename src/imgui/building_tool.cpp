// MIT License © 2026 Binary Dice Games
/**
 * @file building_tool.cpp
 * @brief The tile tools on buildings (spec/75_buildings/DESIGN.md section 6).
 */
#include "src/editor/building_tools.hpp"
#include "src/imgui/asset_preview.hpp"
#include "src/imgui/viewport_editor.hpp"
#include "src/scene/building_index.hpp"
#include "src/scene/shown_image.hpp"
#include "src/scene/tilemap_draw.hpp"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#ifdef WISH_IMGUI_ENABLED

#ifndef GENIE_PLAYER_ONLY

namespace bdg::genie::viewport {

using namespace bdg::bison;
namespace wish = bdg::wish;

namespace {

building_ghost ghost_of(const placed_building& b, building_ghost::kind_t kind) {
  return {b.at, b.level, b.tile, b.turns, kind};
}

/// The building the eraser and the picker act on: the one seen under the
/// pointer, else the one on the active level's cell there.
const placed_building* building_to_change(
    context& gs, const tile_target& t, const view_2d& view, vec2 screen, tile_coord cell, int32_t level) {
  const bool solid = gs.editor_manager->blocks_mode() && !gs.editor_manager->show_block_tiles();
  if (const placed_building* seen = building_under(gs, t, view, screen, solid))
    return seen;
  return t.map->buildings(t.ts).at(cell, level);
}

} // namespace

void draw_building_ghosts(wish::imgui_renderer& r, const wish::context& s, ImDrawList* dl, const view_2d& view,
    const tile_target& t, const std::vector<building_ghost>& ghosts) {
  for (const building_ghost& ghost : ghosts) {
    const tile_def* tile = t.ts ? t.ts->tile(ghost.tile) : nullptr;
    const tile_group* group = tile ? t.ts->group(tile->group) : nullptr;
    if (!group || group->kind != tile_group_kind::Building)
      continue;
    placed_building b = make_building(*group, ghost.at, ghost.level, ghost.turns);
    b.tile = ghost.tile;
    const auto wall = building_preview(*t.map, b, ImGui::GetTime());
    if (!wall)
      continue;
    const bool red = ghost.kind != building_ghost::kind_t::place;
    const ImU32 line = red ? IM_COL32(255, 80, 80, 230) : IM_COL32(255, 220, 60, 220);
    const float x0 = wall->origin.x, y0 = wall->origin.y;
    const float x1 = x0 + wall->size.x * static_cast<float>(b.size[0]);
    const float y1 = y0 + wall->size.y * static_cast<float>(b.size[1]);
    const float z = wall->bottom;
    const auto footprint = on_screen(view, {vec2{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}}, {z, z, z, z});

    const shown_building picture = building_image(*t.map, *wall, view);
    ImTextureID texture{};
    if (ghost.kind != building_ghost::kind_t::erase && picture.shows == shown_building::what::picture && t.atlas)
      texture = resolve_atlas_page_texture(
          r, *t.atlas, t.ts->definition().atlas, atlas_channel::Albedo, picture.entry->page, s);
    if (texture) {
      view_2d card = view.facing_north();
      card.lift += picture.height;
      const vec2 foot = view.turn(picture.foot);
      const auto at = [&](float x, float y) { return to_im(card.to_screen_upright(foot, foot + vec2{x, y})); };
      dl->AddImage(texture, at(picture.card.min.x, picture.card.min.y), at(picture.card.max.x, picture.card.max.y),
          to_im(picture.uv.min), to_im(picture.uv.max), red ? IM_COL32(255, 110, 110, 160) : IM_COL32(255, 255, 255, 180));
    } else {
      for (const block_quad& q : block_quads(*wall, view.heading)) {
        const auto p = on_screen(view, q.ground, q.heights);
        if (area_of(p) <= 1e-2f)
          continue;
        const vec2 across = view.turn_vector({q.normal.x, q.normal.y});
        const float shade = block_form_shade({across.x, across.y, q.normal.z});
        const auto part = [&](size_t i, bool full) {
          return static_cast<int>(std::clamp((full ? 1.0f : group->color[i]) * shade, 0.0f, 1.0f) * 255.0f);
        };
        if (ghost.kind != building_ghost::kind_t::erase)
          dl->AddConvexPolyFilled(p.data(), 4,
              red ? IM_COL32(part(0, true), part(1, false) / 3, part(2, false) / 3, 170)
                  : IM_COL32(part(0, false), part(1, false), part(2, false), 190));
        dl->AddPolyline(p.data(), 4, line, ImDrawFlags_Closed, ghost.kind == building_ghost::kind_t::erase ? 2.0f : 1.0f);
      }
    }
    dl->AddPolyline(footprint.data(), 4, line, ImDrawFlags_Closed, 2.0f);
  }
}

bool handle_building_tool(wish::imgui_renderer& r, const wish::context& s, gizmo_drag_state& state, context& gs,
    const tile_target& t, const view_2d& view, tile_tool tool, int32_t scene_view) {
  editor_manager& em = *gs.editor_manager;
  if (!t.ts || !t.map->takes_structure(t.ts) || (state.tile_stroke && !state.building_stroke))
    return false;
  if (!state.tile_stroke && !ImGui::IsItemHovered())
    return false;
  const tile_brush brush = em.current_tile_brush();
  const bool placing = building_brush(*t.ts, brush) && tool != tile_tool::erase && tool != tile_tool::pick;
  const bool from_side = view.pitch == view_pitch::side;
  const vec2 mouse = to_vec(ImGui::GetIO().MousePos);
  // A stroke keeps to the level it began on.
  const int32_t level = state.tile_stroke ? state.block_level : em.tile_level();
  const auto [cell, pointed_level] =
      from_side ? side_cell(gs, t, view, mouse) : std::pair{level_cell(t, view, mouse, level), level};
  ImDrawList* dl = ImGui::GetWindowDrawList();
  const auto show = [&](std::vector<building_ghost> ghosts) {
    draw_building_ghosts(r, s, dl, view, t, ghosts);
    tile_preview preview;
    preview.buildings = std::move(ghosts);
    share_tile_preview(gs, t, scene_view, std::move(preview));
  };
  const auto place = [&](const placed_building& b) {
    if (!building_blocked(t.map->buildings(t.ts), b))
      apply_wall_stroke(state, t, building_writes(*t.map, b));
  };
  const auto erase = [&](const placed_building* b) {
    if (b)
      apply_wall_stroke(state, t, {wall_write{b->at, b->face(), 0}});
  };
  const bool released = ImGui::IsMouseReleased(ImGuiMouseButton_Left) || !ImGui::IsMouseDown(ImGuiMouseButton_Left);

  if (state.tile_stroke) {
    if (tool == tile_tool::rect) {
      const auto area =
          buildings_in_area(t.map->buildings(t.ts), *t.ts, brush, state.tile_rect_start, cell, level, t.seed);
      std::vector<building_ghost> ghosts;
      for (const placed_building& b : area)
        ghosts.push_back(ghost_of(b, building_ghost::kind_t::place));
      show(std::move(ghosts));
      if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
        for (const placed_building& b : area)
          place(b);
    } else if (tool == tile_tool::erase) {
      erase(building_to_change(gs, t, view, mouse, cell, pointed_level));
    } else if (placing && !(cell == state.tile_last && pointed_level == level)) {
      // Wherever one fits between the last cell and this one.
      const tile_coord from = state.tile_last;
      const int32_t n = std::max({std::abs(cell.x - from.x), std::abs(cell.y - from.y), std::abs(pointed_level - level)});
      for (int32_t i = 1; i <= n; ++i)
        place(brushed_building(*t.ts, brush,
            {from.x + (cell.x - from.x) * i / n, from.y + (cell.y - from.y) * i / n},
            level + (pointed_level - level) * i / n, t.seed));
      state.tile_last = cell;
      state.block_level = pointed_level;
    }
    if (released)
      commit_tile_stroke(state, gs);
    return true;
  }

  const bool clicked = ImGui::IsMouseClicked(ImGuiMouseButton_Left);
  const auto begin = [&](int32_t on_level) {
    state.tile_target = t.ref;
    state.wall_old.clear();
    state.tile_last = state.tile_rect_start = cell;
    state.block_level = on_level;
    state.tile_stroke = state.building_stroke = true;
  };
  if (!placing) {
    if (tool != tile_tool::erase && tool != tile_tool::pick)
      return false;
    const placed_building* there = building_to_change(gs, t, view, mouse, cell, pointed_level);
    if (!there)
      return false;
    if (tool == tile_tool::erase) {
      show({ghost_of(*there, building_ghost::kind_t::erase)});
      if (clicked) {
        begin(pointed_level);
        erase(there);
      }
    } else if (clicked) {
      tile_brush picked{tile_brush::kind_t::building, there->group->id, there->variant()};
      picked.turns = there->turns;
      em.set_tile_brush(picked);
      em.notify_view_changed();
    }
    return true;
  }
  if (tool == tile_tool::fill)
    return true;
  if (tool == tile_tool::rect) {
    if (clicked)
      begin(pointed_level);
    return true;
  }

  // Over a block-out of its size it takes the blocks' place.
  std::optional<placed_building> next;
  if (const auto under = block_under(gs, t, view, mouse))
    next = building_for_blocks(*t.map, *t.ts, brush, under->first, under->second, t.seed);
  if (!next)
    next = brushed_building(*t.ts, brush, cell, pointed_level, t.seed);
  const bool blocked = building_blocked(t.map->buildings(t.ts), *next);
  state.tile_fresh = state.tile_fresh && cell == state.tile_last;
  if (!state.tile_fresh) // the one just placed is in its own way
    show({ghost_of(*next, blocked ? building_ghost::kind_t::blocked : building_ghost::kind_t::place)});
  if (clicked) {
    begin(pointed_level);
    place(*next);
  }
  return true;
}

} // namespace bdg::genie::viewport

#endif // GENIE_PLAYER_ONLY

#endif // WISH_IMGUI_ENABLED
