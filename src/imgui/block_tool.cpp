// MIT License © 2026 Binary Dice Games
/**
 * @file block_tool.cpp
 * @brief The Blocks mode of the tile tools, painting the slots of shapes in
 *        the Tiles mode, and the shape palette (spec/71_block_shapes/DESIGN.md
 *        section 7).
 */
#include "src/editor/block_tools.hpp"
#include "src/editor/editor_command.hpp"
#include "src/imgui/asset_preview.hpp"
#include "src/imgui/viewport_editor.hpp"
#include "src/scene/building_index.hpp"
#include "src/scene/shown_image.hpp"
#include "src/scene/tile_autotile.hpp"
#include "src/scene/tilemap_draw.hpp"
#include "src/server/scene_manager.hpp"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#ifdef WISH_IMGUI_ENABLED

#ifndef GENIE_PLAYER_ONLY

namespace bdg::genie::viewport {

using namespace bdg::bison;
namespace wish = bdg::wish;

namespace {

/// Largest preview, in blocks.
constexpr size_t kMaxGhosts = 1024;

} // namespace

std::array<ImVec2, 4> on_screen(const view_2d& view, const std::array<vec2, 4>& ground, const std::array<float, 4>& z) {
  const view_2d north = view.facing_north();
  std::array<ImVec2, 4> out;
  for (size_t i = 0; i < 4; ++i) {
    const vec2 g = view.turn(ground[i]);
    out[i] = to_im(north.to_screen_raised(g, {g.x, g.y - z[i]}));
  }
  return out;
}

float area_of(const std::array<ImVec2, 4>& p) {
  float area = 0.0f;
  for (size_t i = 0; i < 4; ++i)
    area += p[i].x * p[(i + 1) % 4].y - p[(i + 1) % 4].x * p[i].y;
  return area;
}

bool inside(const std::array<ImVec2, 4>& p, vec2 at) {
  bool left = false, right = false;
  for (size_t i = 0; i < 4; ++i) {
    const ImVec2 a = p[i], b = p[(i + 1) % 4];
    const float cross = (b.x - a.x) * (at.y - a.y) - (b.y - a.y) * (at.x - a.x);
    left = left || cross < 0.0f;
    right = right || cross > 0.0f;
  }
  return !(left && right);
}

namespace {

/// The part of the map under a screen point.
struct map_hit {
  wall_draw wall;
  vec3 normal;                   ///< Outward: ground axes and up.
  tile_coord cell{};             ///< The hit cell of a building's box.
  int32_t level = 0;             ///< Its level.
  std::optional<tile_face> side; ///< The slot the shape shows there.
};

/// The cell and level of building @p b whose side facing @p normal, or top, is
/// at @p screen.
std::pair<tile_coord, int32_t> building_cell(const tile_target& t, const view_2d& view, vec2 screen,
    const wall_draw& w, const block_quad& q) {
  const placed_building& b = *w.building;
  const auto kept = [&](tile_coord c) {
    return tile_coord{std::clamp(c.x, b.at.x, b.at.x + b.size[0] - 1), std::clamp(c.y, b.at.y, b.at.y + b.size[1] - 1)};
  };
  if (std::abs(q.normal.z) > 0.5f)
    return {kept(level_cell(t, view, screen, b.level + b.size[2])), b.level + b.size[2] - 1};
  // The bands of its levels, each cut into cells along the side.
  const bool along_x = std::abs(q.normal.y) > std::abs(q.normal.x);
  const int32_t cells = along_x ? b.size[0] : b.size[1];
  const vec2 lo{std::min({q.ground[0].x, q.ground[1].x, q.ground[2].x}),
      std::min({q.ground[0].y, q.ground[1].y, q.ground[2].y})};
  const vec2 step = along_x ? vec2{std::abs(w.size.x), 0.0f} : vec2{0.0f, std::abs(w.size.y)};
  for (int32_t z = 0; z < b.size[2]; ++z)
    for (int32_t i = 0; i < cells; ++i) {
      const vec2 from = lo + step * static_cast<float>(i), to = from + step;
      const float bottom = w.bottom + static_cast<float>(z) * w.unit;
      if (!inside(on_screen(view, {from, to, to, from}, {bottom + w.unit, bottom + w.unit, bottom, bottom}), screen))
        continue;
      const vec2 behind = (from + to) * 0.5f - vec2{q.normal.x, q.normal.y} * (w.unit * 0.25f);
      return {kept(t.map->world_to_cell(t.ts, behind)), b.level + z};
    }
  return {b.at, b.level};
}

/// What of @p t is drawn at @p screen, tiles or solid blocks (@p solid). The
/// ground floor is left out: nothing is hit there.
std::optional<map_hit> hit_map(context& gs, const tile_target& t, const view_2d& view, vec2 screen, bool solid) {
  const std::vector<face_ref> filled = t.map->filled();
  // Under the point at some height: the cells between the planes of a level's
  // floor and top, and those around.
  std::vector<wall_ref> refs;
  constexpr int32_t kReach = 48;
  for (const face_ref& at : filled) {
    if (at.is_default() || is_building(at.face))
      continue;
    const tile_coord a = level_cell(t, view, screen, at.level), b = level_cell(t, view, screen, at.level + 1);
    const tile_coord lo{std::min(a.x, b.x) - 1, std::min(a.y, b.y) - 1};
    const tile_coord hi{std::max(a.x, b.x) + 1, std::max(a.y, b.y) + 1};
    for (int32_t y = lo.y; y <= std::min(hi.y, lo.y + kReach); ++y)
      for (int32_t x = lo.x; x <= std::min(hi.x, lo.x + kReach); ++x)
        if (t.map->get_tile({x, y}, std::nullopt, at))
          refs.push_back({{x, y}, at});
  }
  // A picture may leave its cells on any side.
  for (const placed_building& b : t.map->buildings(t.ts).all())
    refs.push_back({b.at, b.face()});
  std::optional<slice_cut> cut;
  if (const auto sc = gs.scene_manager ? gs.scene_manager->find(t.ref.scene_name) : nullptr)
    cut = make_slice_cut(gs, *sc);
  const auto faces = face_view_of(view).faces;
  std::vector<map_hit> hits;
  for (wall_draw& w : walls_at(*t.map, refs, 0.0, solid)) {
    if (cut && cut->hides() && face_sliced_out(*cut, *t.map, t.ts, w.judged(), w.at))
      continue;
    std::optional<map_hit> found;
    if (w.building) {
      const shown_building picture = solid ? shown_building{} : building_image(*t.map, w, view);
      if (picture.shows == shown_building::what::picture) {
        if (building_picture_hit(gs, *t.map, picture, view, screen))
          found = map_hit{w, {0.0f, 0.0f, 1.0f}, w.building->at, w.building->level, std::nullopt};
      } else {
        for (const block_quad& q : block_quads(w, view.heading))
          if (const auto p = on_screen(view, q.ground, q.heights); area_of(p) > 1e-2f && inside(p, screen)) {
            const auto [cell, level] = building_cell(t, view, screen, w, q);
            found = map_hit{w, q.normal, cell, level, std::nullopt};
          }
      }
    } else if (w.shape) {
      if (solid) {
        w.slots.fill(-1);
        w.color = std::max<uint8_t>(w.color, 1);
      }
      for (const block_quad& q : block_quads(w, view.heading))
        if (const auto p = on_screen(view, q.ground, q.heights); area_of(p) > 1e-2f && inside(p, screen))
          found = map_hit{w, q.normal, w.cell, w.at.level, q.side};
    } else if (w.flat()) {
      if (inside(on_screen(view, w.ground, w.heights), screen))
        found = map_hit{w, {0.0f, 0.0f, 1.0f}, w.cell, w.at.level, std::nullopt};
    } else if ((faces & face_bit(w.at.face)) && face_in_sight(view, view.turn(w.left), view.turn(w.right), w.bottom, w.top)) {
      if (inside(on_screen(view, {w.left, w.right, w.right, w.left}, {w.top, w.top, w.bottom, w.bottom}), screen)) {
        const tile_coord out = ramp_rise_step(ramp_toward(w.at.face));
        found = map_hit{
            w, {static_cast<float>(out.x), static_cast<float>(out.y), 0.0f}, w.cell, w.at.level, std::nullopt};
      }
    }
    if (found)
      hits.push_back(std::move(*found));
  }
  // The painted ground hides what is below it.
  if (t.map->get_tile(level_cell(t, view, screen, 0)))
    std::erase_if(hits, [](const map_hit& h) { return h.wall.at.level < 0; });
  if (hits.empty())
    return std::nullopt;
  std::vector<volume_item> items;
  for (const map_hit& h : hits)
    items.push_back(wall_volume_item(*t.map, h.wall.cell, h.wall.at, view.heading));
  const std::vector<size_t> order = volume_draw_order(items,
      volume_rows_of(*t.map, view.heading, view.camera, std::nullopt, {view.depth_slope(), view.pitch == view_pitch::side}));
  return hits[order.back()];
}

/// Where a block goes or is.
struct block_spot {
  tile_coord cell{};
  int32_t level = 0;
  tile_face side = tile_face::south; ///< Of a thin wall.
};

} // namespace

std::pair<tile_coord, int32_t> side_cell(context& gs, const tile_target& t, const view_2d& view, vec2 screen) {
  const int32_t slice = gs.editor_manager->tile_slice(slice_axis(view.pitch, view.heading));
  const transform2d world = t.map->world_transform();
  const vec2 size = t.map->grid(t.ts).cell_size();
  const vec2 cell{size.x * std::abs(world.m00), size.y * std::abs(world.m11)};
  const float row = facing_row(view, {world.tx, world.ty}, cell, slice);
  const vec2 on_plane = view.point_on_row(screen, row);
  tile_coord cell_there = t.map->world_to_cell(t.ts, view.unturn({on_plane.x, row}));
  if (wall_run_step(view.heading).x)
    cell_there.y = slice;
  else
    cell_there.x = slice;
  return {cell_there, static_cast<int32_t>(std::floor(on_plane.y / std::max(level_height(t, 1), 1e-3f)))};
}

std::optional<std::pair<tile_coord, int32_t>> block_under(
    context& gs, const tile_target& t, const view_2d& view, vec2 screen) {
  if (view.pitch == view_pitch::side) {
    const auto at = side_cell(gs, t, view, screen);
    return has_block(*t.map, at.first, at.second) ? std::optional(at) : std::nullopt;
  }
  const auto hit = hit_map(gs, t, view, screen, !gs.editor_manager->show_block_tiles());
  if (!hit || hit->wall.building)
    return std::nullopt;
  // A floor is the top of the block below it.
  const int32_t level = hit->level - (hit->wall.at.face == tile_face::floor && !has_block(*t.map, hit->cell, hit->level));
  return has_block(*t.map, hit->cell, level) ? std::optional(std::pair{hit->cell, level}) : std::nullopt;
}

const placed_building* building_under(
    context& gs, const tile_target& t, const view_2d& view, vec2 screen, bool solid) {
  if (t.map->buildings(t.ts).empty())
    return nullptr;
  const auto hit = hit_map(gs, t, view, screen, solid);
  return hit ? hit->wall.building : nullptr;
}

namespace {

/// The spot of side_cell().
block_spot side_spot(context& gs, const tile_target& t, const view_2d& view, vec2 screen) {
  const auto [cell, level] = side_cell(gs, t, view, screen);
  return {cell, level, wall_slot(cell, view.heading).face};
}

/// The spot under the pointer: where the next block goes, or with @p there the
/// block that is there already.
block_spot spot_under(context& gs, const tile_target& t, const view_2d& view, vec2 screen, bool there) {
  if (view.pitch == view_pitch::side)
    return side_spot(gs, t, view, screen);
  const editor_manager& em = *gs.editor_manager;
  block_spot out;
  out.level = em.tile_level();
  out.cell = level_cell(t, view, screen, out.level);
  if (em.current_block_brush().on_surface)
    if (const auto hit = hit_map(gs, t, view, screen, !em.show_block_tiles())) {
      const vec3 n = hit->normal;
      out.cell = hit->cell;
      out.level = hit->level;
      const float level = std::max(std::abs(n.x), std::abs(n.y));
      if (there) {
        // A floor is the top of the block below it.
        if (hit->wall.at.face == tile_face::floor && !has_block(*t.map, out.cell, out.level))
          --out.level;
      } else if (hit->wall.at.face == tile_face::floor) {
        // On a floor stands the block of its own level.
      } else if (std::abs(n.z) >= level - 1e-3f) {
        out.level += n.z > 0.0f ? 1 : -1;
      } else {
        // A thin wall seen from the inside is in the way of its own cell.
        const tile_coord step = std::abs(n.x) > std::abs(n.y) ? tile_coord{n.x > 0.0f ? 1 : -1, 0}
                                                              : tile_coord{0, n.y > 0.0f ? 1 : -1};
        const tile_coord facing = ramp_rise_step(ramp_toward(hit->wall.at.face));
        const bool wall = hit->wall.at.face != tile_face::block;
        if (!wall || (facing.x == step.x && facing.y == step.y))
          out.cell = {out.cell.x + step.x, out.cell.y + step.y};
      }
    }
  out.side = wall_slot(out.cell, wall_heading(t, view, screen, out.level, out.cell)).face;
  return out;
}

/// Remembers what the surfaces @p write changes held before the stroke.
void apply_block_stroke(gizmo_drag_state& state, const tile_target& t, const std::vector<block_write>& writes) {
  state.tile_page = t.map->active_page();
  for (const block_write& w : writes) {
    for (const face_ref& at : block_write_faces(w.level))
      state.wall_old.try_emplace(
          {at.level, static_cast<int32_t>(at.face), w.cell.x, w.cell.y}, t.map->get_tile(w.cell, std::nullopt, at));
    apply_block_write(*t.map, w);
  }
}

color3 shown_color(const std::vector<color3>& palette, uint8_t color) {
  return color && color <= palette.size() ? palette[color - 1u] : color3{0.62f, 0.52f, 0.45f};
}

ImU32 packed(const color3& c, float shade, float alpha) {
  const auto part = [&](float v) { return static_cast<int>(std::clamp(v * shade, 0.0f, 1.0f) * 255.0f); };
  return IM_COL32(part(c.r), part(c.g), part(c.b), static_cast<int>(alpha * 255.0f));
}

} // namespace

void draw_block_ghosts(
    ImDrawList* dl, const view_2d& view, const tile_target& t, const std::vector<block_write>& blocks) {
  if (blocks.empty() || blocks.size() > kMaxGhosts)
    return;
  const std::vector<color3> palette = t.map->block_colors();
  // Far to near, bottom to top.
  std::vector<const block_write*> sorted;
  for (const block_write& b : blocks)
    sorted.push_back(&b);
  const auto depth = [&](const block_write& b) {
    return view.turn_vector({static_cast<float>(b.cell.x), static_cast<float>(b.cell.y)}).y;
  };
  std::stable_sort(sorted.begin(), sorted.end(), [&](const block_write* a, const block_write* b) {
    const float da = depth(*a), db = depth(*b);
    return std::abs(da - db) > 1e-3f ? da < db : a->level < b->level;
  });
  for (const block_write* b : sorted) {
    block_ref shown = b->block;
    if (b->erase) {
      shown = t.map->block_at(b->cell, b->level);
      if (shown.thin())
        shown.shape = t.map->thin_wall_sides(b->cell, b->level);
      if (const tile_face ramp = t.map->ramp_at(b->cell, b->level); is_ramp(ramp))
        shown = {ramp_shape_id(), ramp_turns_of(ramp)};
    }
    shown.color = std::max<uint8_t>(shown.color, 1);
    for (const wall_draw& w : block_preview(*t.map, b->cell, b->level, shown))
      for (const block_quad& q : block_quads(w, view.heading, /*all=*/true)) {
        const auto p = on_screen(view, q.ground, q.heights);
        if (area_of(p) <= 1e-2f)
          continue;
        const vec2 across = view.turn_vector({q.normal.x, q.normal.y});
        const float shade = block_form_shade({across.x, across.y, q.normal.z});
        if (!b->erase)
          dl->AddConvexPolyFilled(p.data(), 4, packed(shown_color(palette, b->block.color), shade, 0.75f));
        dl->AddPolyline(p.data(), 4, b->erase ? IM_COL32(255, 80, 80, 230) : IM_COL32(255, 220, 60, 90),
            ImDrawFlags_Closed, b->erase ? 2.0f : 1.0f);
      }
  }
}

void handle_block_tool(
    gizmo_drag_state& state, context& gs, const tile_target& t, const view_2d& view, int32_t scene_view) {
  editor_manager& em = *gs.editor_manager;
  tile_tool tool = em.current_tile_tool();
  if (tool == tile_tool::none) {
    if (state.tile_stroke)
      commit_tile_stroke(state, gs);
    return;
  }
  ImGuiIO& io = ImGui::GetIO();
  if (io.KeyAlt && !state.tile_stroke)
    tool = tile_tool::pick;
  const block_brush brush = em.current_block_brush();
  block_ref block = oriented_block(brush, view.heading);
  const bool erase = tool == tile_tool::erase;
  // Recoloring, erasing and picking act on the block under the pointer.
  const bool there = erase || brush.recolor || tool == tile_tool::pick || tool == tile_tool::fill;
  const bool from_side = view.pitch == view_pitch::side;
  const vec2 mouse = to_vec(io.MousePos);
  ImDrawList* dl = ImGui::GetWindowDrawList();

  // A stroke keeps to its level: what it places moves the surface under it.
  block_spot spot;
  if (!state.tile_stroke) {
    spot = spot_under(gs, t, view, mouse, there);
    state.block_turns.reset();
    // Painting the shape that is there again turns it, as with ramps.
    if (tool == tile_tool::brush && !brush.recolor && !io.KeyShift) {
      block_spot under = spot_under(gs, t, view, mouse, /*there=*/true);
      state.block_turns = repainted_turns(*t.map, under.cell, under.level, block);
      if (state.block_turns) {
        // The whole column a tall brush placed.
        for (int32_t h = 1; h < brush.height && repainted_turns(*t.map, under.cell, under.level - 1, block); ++h)
          --under.level;
        spot = under;
      }
    }
  } else if (from_side) {
    spot = side_spot(gs, t, view, mouse);
  } else {
    const tile_coord c = level_cell(t, view, mouse, state.block_level);
    spot = {{c.x + state.block_offset.x, c.y + state.block_offset.y}, state.block_level, state.block_side};
  }

  if (state.block_turns) // the rest of the stroke lines up with it
    block.turns = *state.block_turns;

  // Blocks of @p at's row of cells: a square brush, or from the side cells
  // along the screen by levels.
  const tile_coord along = wall_run_step(quarter_heading(view.heading));
  std::vector<block_write> writes;
  std::set<std::tuple<int32_t, int32_t, int32_t>> seen;
  const building_index& buildings = t.map->buildings(t.ts);
  const auto add = [&](tile_coord c, int32_t level, tile_face side) {
    for (int32_t h = 0; h < (there ? 1 : brush.height); ++h) {
      if (!seen.insert({c.x, c.y, level + h}).second)
        continue;
      if (!there && buildings.at(c, level + h)) // it owns its cells
        continue;
      block_write w{c, level + h, {}, erase};
      if (erase || brush.recolor) {
        if (!has_block(*t.map, c, w.level))
          continue;
        if (!erase) {
          w.block = shown_block(*t.map, c, w.level);
          w.block.color = block.color;
        }
      } else {
        w.block = placed_block(*t.map, c, w.level, block, side);
      }
      writes.push_back(w);
    }
  };
  const auto add_brush = [&](const block_spot& at) {
    const int32_t n = em.tile_brush_size();
    for (int32_t j = 0; j < n; ++j)
      for (int32_t i = 0; i < n; ++i) {
        const int32_t a = i - n / 2, b = j - n / 2;
        if (from_side)
          add({at.cell.x + a * along.x, at.cell.y + a * along.y}, at.level - b, at.side);
        else
          add({at.cell.x + a, at.cell.y + b}, at.level, at.side);
      }
  };
  const auto add_rect = [&](const block_spot& to) {
    const tile_coord from = state.tile_rect_start;
    for (int32_t z = std::min(state.block_level, to.level); z <= std::max(state.block_level, to.level); ++z)
      for (int32_t y = std::min(from.y, to.cell.y); y <= std::max(from.y, to.cell.y); ++y)
        for (int32_t x = std::min(from.x, to.cell.x); x <= std::max(from.x, to.cell.x); ++x)
          if (writes.size() < 65536)
            add({x, y}, z, to.side);
  };
  const auto ghost = [&] {
    draw_block_ghosts(dl, view, t, writes);
    tile_preview preview;
    preview.blocks = writes;
    share_tile_preview(gs, t, scene_view, std::move(preview));
  };

  if (state.tile_stroke) {
    if (tool == tile_tool::rect) {
      add_rect(spot);
      ghost();
      if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        apply_block_stroke(state, t, writes);
        commit_tile_stroke(state, gs);
      }
      return;
    }
    if (!(spot.cell == state.tile_last) || (from_side && spot.level != state.block_level)) {
      // Every cell between the last and this one.
      const tile_coord from = state.tile_last;
      const int32_t from_level = state.block_level;
      const int32_t n =
          std::max({std::abs(spot.cell.x - from.x), std::abs(spot.cell.y - from.y), std::abs(spot.level - from_level)});
      for (int32_t i = 1; i <= n; ++i)
        add_brush({{from.x + (spot.cell.x - from.x) * i / n, from.y + (spot.cell.y - from.y) * i / n},
            from_level + (spot.level - from_level) * i / n, spot.side});
      apply_block_stroke(state, t, writes);
      state.tile_last = spot.cell;
      state.block_level = spot.level;
    }
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left) || !ImGui::IsMouseDown(ImGuiMouseButton_Left))
      commit_tile_stroke(state, gs);
    return;
  }
  if (!ImGui::IsItemHovered())
    return;
  if (tool == tile_tool::rect)
    add(spot.cell, spot.level, spot.side);
  else if (tool != tile_tool::pick && tool != tile_tool::fill)
    add_brush(spot);
  if (!state.block_turns) // the ghost of the next turn would hide the block
    ghost();
  if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    return;
  state.tile_target = t.ref;
  state.wall_old.clear();
  state.tile_last = spot.cell;
  switch (tool) {
  case tile_tool::pick: {
    if (!has_block(*t.map, spot.cell, spot.level))
      break;
    block_brush picked = brush;
    const uint8_t color = brush.block.color;
    picked.block = shown_block(*t.map, spot.cell, spot.level);
    if (picked.block.thin())
      picked.block.shape = 0; // the brush chooses the side
    if (!picked.block.color)
      picked.block.color = color;
    picked.turned = true;
    em.set_block_brush(picked);
    em.notify_view_changed();
    break;
  }
  case tile_tool::fill:
    for (const tile_coord c : connected_blocks(*t.map, spot.cell, spot.level))
      add(c, spot.level, spot.side);
    apply_block_stroke(state, t, writes);
    commit_tile_stroke(state, gs);
    break;
  case tile_tool::rect:
  case tile_tool::brush:
  case tile_tool::erase: {
    state.tile_stroke = true;
    state.tile_rect_start = spot.cell;
    state.block_level = spot.level;
    state.block_side = spot.side;
    const tile_coord c = level_cell(t, view, mouse, spot.level);
    state.block_offset = {spot.cell.x - c.x, spot.cell.y - c.y};
    if (tool != tile_tool::rect)
      apply_block_stroke(state, t, writes);
    break;
  }
  case tile_tool::none:
    break;
  }
}

// ── Slots of shapes in the Tiles mode ────────────────────────────────────────

namespace {

/// Where the tile a shape shows at @p hit is stored. A ramp's slope is the
/// ramp's own tile.
face_ref slot_of(const tile_target& t, const map_hit& hit) {
  const int32_t level = hit.wall.at.level;
  if (*hit.side != tile_face::floor)
    return {*hit.side, level};
  if (const tile_face ramp = t.map->ramp_at(hit.wall.cell, level); is_ramp(ramp))
    return {ramp, level};
  return {tile_face::floor, level + 1};
}

} // namespace

bool handle_slot_tool(gizmo_drag_state& state, context& gs, const tile_target& t, const view_2d& view, tile_tool tool) {
  editor_manager& em = *gs.editor_manager;
  if (state.tile_stroke && !state.slot_stroke)
    return false;
  const tile_brush brush = em.current_tile_brush();
  if (!state.slot_stroke &&
      (!ImGui::IsItemHovered() || view.pitch == view_pitch::side || t.map->block_levels().empty() ||
          !t.map->takes_structure(t.ts)))
    return false;
  if (brush.kind == tile_brush::kind_t::building && tool != tile_tool::erase && tool != tile_tool::pick)
    return false;
  // Stamps and rectangles cover areas: they paint surfaces.
  if (tool == tile_tool::rect || (brush.kind == tile_brush::kind_t::stamp && tool == tile_tool::brush))
    return false;
  const vec2 mouse = to_vec(ImGui::GetIO().MousePos);
  const auto shape_at = [&](vec2 at) {
    auto hit = hit_map(gs, t, view, at, /*solid=*/false);
    return hit && hit->wall.shape && hit->side ? hit : std::nullopt;
  };
  const auto hit = shape_at(mouse);
  if (!hit && !state.slot_stroke)
    return false;

  const auto id_at = [&](tile_coord c) {
    if (brush.kind != tile_brush::kind_t::terrain)
      return brush.id;
    return pick_weighted(t.ts->candidates(std::vector<int32_t>(kTileVertices, brush.id)), c, t.seed);
  };
  const auto write_of = [&](tile_coord cell, face_ref at) {
    wall_write w{cell, at, tool == tile_tool::erase ? 0 : id_at(cell)};
    // A ramp without a tile keeps its slope, and so its block.
    if (!w.value && is_ramp(at.face))
      w.value = kSolidRampTile;
    return w;
  };
  // The hit slot, and those of the blocks around it for a larger brush.
  const auto writes_at = [&](const map_hit& h) {
    std::vector<wall_write> out;
    if (tool != tile_tool::erase && !id_at(h.wall.cell))
      return out;
    const face_ref at = slot_of(t, h);
    out.push_back(write_of(h.wall.cell, at));
    const int32_t n = em.tile_brush_size(), level = h.wall.at.level;
    const bool top = is_floor_like(at.face);
    const bool runs_x = at.face == tile_face::south || at.face == tile_face::north;
    for (int32_t j = -(n / 2); j < n - n / 2; ++j)
      for (int32_t i = -(n / 2); i < n - n / 2; ++i) {
        const tile_coord c{h.wall.cell.x + (top || runs_x ? i : 0), h.wall.cell.y + (top ? j : runs_x ? 0 : i)};
        const int32_t z = level + (top ? 0 : j);
        const block_ref b = t.map->block_at(c, z);
        if ((i || j) && !b.thin() && !is_ramp(at.face))
          out.push_back(write_of(c, {at.face, z + (top ? 1 : 0)}));
      }
    return out;
  };

  if (hit) {
    const block_ref block = hit->wall.at.face == tile_face::block
        ? t.map->block_at(hit->wall.cell, hit->wall.at.level)
        : block_ref{block_side_bit(hit->wall.at.face)};
    em.set_block_slot_hover(block_slot_hover{block, *hit->side});
    // Every face that shows this slot.
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImU32 color = tool == tile_tool::erase ? IM_COL32(255, 80, 80, 70) : IM_COL32(255, 220, 60, 70);
    for (const block_quad& q : block_quads(hit->wall, view.heading))
      if (q.side == hit->side)
        if (const auto p = on_screen(view, q.ground, q.heights); area_of(p) > 1e-2f)
          dl->AddConvexPolyFilled(p.data(), 4, color);
  }

  if (state.slot_stroke) {
    // The slots the pointer crossed, a few pixels at a time.
    const vec2 way = mouse - state.slot_last;
    const int steps = std::clamp(static_cast<int>(way.length() / 4.0f), 0, 256);
    for (int i = 1; i <= steps; ++i)
      if (const auto h = shape_at(state.slot_last + way * (static_cast<float>(i) / static_cast<float>(steps)));
          h && *h->side == state.block_side)
        apply_wall_stroke(state, t, writes_at(*h));
    if (steps)
      state.slot_last = mouse;
    if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      state.slot_stroke = false;
      commit_tile_stroke(state, gs);
    }
    return true;
  }
  if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    return true;
  state.tile_target = t.ref;
  state.wall_old.clear();
  const face_ref at = slot_of(t, *hit);
  const int32_t there = t.map->get_tile(hit->wall.cell, std::nullopt, at);
  if (tool == tile_tool::pick) {
    if (const tile_def* def = t.ts->tile(there & kTileIdMask)) {
      const tile_group* g = t.ts->group(def->group);
      const bool terrain = g && g->kind == tile_group_kind::Terrain && !ImGui::GetIO().KeyShift;
      em.set_tile_brush(terrain ? tile_brush{tile_brush::kind_t::terrain, g->id, -1}
                                : tile_brush{tile_brush::kind_t::tile, def->id, -1});
    }
  } else if (tool == tile_tool::fill) {
    // The same slot of the connected equal blocks with the same tile.
    std::vector<wall_write> writes;
    for (const tile_coord c : connected_blocks(*t.map, hit->wall.cell, hit->wall.at.level))
      if (t.map->get_tile(c, std::nullopt, at) == there && brush.kind != tile_brush::kind_t::stamp)
        writes.push_back(write_of(c, at));
    apply_wall_stroke(state, t, writes);
    commit_tile_stroke(state, gs);
  } else {
    state.tile_stroke = state.slot_stroke = true;
    state.slot_last = mouse;
    state.block_side = *hit->side;
    apply_wall_stroke(state, t, writes_at(*hit));
  }
  return true;
}

// ── Palette ──────────────────────────────────────────────────────────────────

namespace {

/// One item for the layout around it, which measures an element by its last.
struct item_group {
  item_group() { ImGui::BeginGroup(); }
  ~item_group() { ImGui::EndGroup(); }
  item_group(const item_group&) = delete;
  item_group& operator=(const item_group&) = delete;
};

/// Draws @p block alone in the square at @p corner, from the south-east above.
void draw_shape_icon(ImDrawList* dl, ImVec2 corner, float size, const block_ref& block, const color3& color) {
  struct piece {
    std::array<ImVec2, 4> p;
    float depth, shade;
  };
  std::vector<piece> pieces;
  const float unit = size * 0.40f;
  const auto add = [&](const block_shape& shape) {
    for (const auto& part : shape.parts)
      for (const block_face& f : part) {
        piece out{};
        for (size_t i = 0; i < 4; ++i) {
          const vec3 c = f.p[i];
          const float x = c.x - c.y, y = c.x + c.y - 1.0f;
          out.p[i] = {corner.x + size * 0.5f + x * unit, corner.y + size * 0.72f + (y * 0.5f - c.z * 0.85f) * unit};
          out.depth += c.x + c.y + c.z;
        }
        if (area_of(out.p) <= 1e-2f)
          continue;
        const float diagonal = view_2d::kDiagonal;
        out.shade = block_form_shade(
            {(f.normal.x - f.normal.y) * diagonal, (f.normal.x + f.normal.y) * diagonal, f.normal.z});
        pieces.push_back(out);
      }
  };
  if (block.thin())
    add(thin_wall_panel(block_side_bit(tile_face::north), tile_face::north));
  else
    add(shape_seen(shape_of(block), diagonal_heading(view_heading::north)));
  std::stable_sort(pieces.begin(), pieces.end(), [](const piece& a, const piece& b) { return a.depth < b.depth; });
  // Softened edges would leave a line between the faces of round shapes.
  const ImDrawListFlags flags = std::exchange(dl->Flags, dl->Flags & ~ImDrawListFlags_AntiAliasedFill);
  for (const piece& q : pieces)
    dl->AddConvexPolyFilled(q.p.data(), 4, packed(color, q.shade, 1.0f));
  dl->Flags = flags;
}

/// The palette's state between frames: the colors when an edit began.
class block_palette_state : public bison::userdata {
 public:
  std::optional<std::vector<color3>> before;
  int editing = 0;
};

dynamic colors_value(const std::vector<color3>& colors) {
  std::vector<float> v;
  for (const color3& c : colors)
    v.insert(v.end(), {c.r, c.g, c.b});
  dynamic out;
  out["block_colors"_key] = std::move(v);
  return out;
}

} // namespace

void draw_block_palette(wish::imgui_renderer&, const wish::ui_element& node, const wish::context& s) {
  auto& gs = const_cast<context&>(static_cast<const context&>(s));
  const auto target = gs.editor_manager ? selected_tilemap(gs, /*blocks=*/true) : std::nullopt;
  if (!target)
    return;
  auto state = std::dynamic_pointer_cast<block_palette_state>(node.getUserdata());
  if (!state) {
    state = std::make_shared<block_palette_state>();
    const_cast<wish::ui_element&>(node).setUserdata(state);
  }
  editor_manager& em = *gs.editor_manager;
  block_brush brush = em.current_block_brush();
  const std::vector<color3> palette = target->map->block_colors();
  const auto choose = [&] {
    em.set_block_brush(brush);
    const tile_tool tool = em.current_tile_tool();
    if (tool == tile_tool::none || tool == tile_tool::pick || tool == tile_tool::erase)
      em.set_tile_tool(tile_tool::brush);
    em.notify_view_changed();
  };
  ImDrawList* dl = ImGui::GetWindowDrawList();
  const ImGuiStyle& style = ImGui::GetStyle();
  const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
  const item_group whole;
  const auto next = [&](float width) {
    if (ImGui::GetItemRectMax().x + style.ItemSpacing.x + width <= right)
      ImGui::SameLine();
  };

  // ── Shapes ──
  const float size = static_cast<float>(std::clamp(node.get_as<int32_t>("cell"_key, 64), 24, 128));
  const block_ref held = oriented_block(brush, em.view_direction());
  std::vector<block_shape_info> shapes{{0, "thin_wall", "Thin wall", "Full"}};
  shapes.insert(shapes.end(), block_shape_catalogue().begin(), block_shape_catalogue().end());
  for (size_t i = 0; i < shapes.size(); ++i) {
    const block_shape_info& info = shapes[i];
    if (i)
      next(size);
    ImGui::PushID(info.name);
    const bool chosen = info.id ? brush.block.shape == info.id : brush.block.thin();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    if (ImGui::InvisibleButton("##shape", {size, size})) {
      brush.block.shape = info.id;
      choose();
    }
    dl->AddRectFilled(at, {at.x + size, at.y + size},
        ImGui::GetColorU32(chosen          ? ImGuiCol_ButtonActive
                : ImGui::IsItemHovered() ? ImGuiCol_ButtonHovered
                                         : ImGuiCol_Button),
        style.FrameRounding);
    block_ref shown = chosen ? held : block_ref{info.id};
    draw_shape_icon(dl, at, size, shown, shown_color(palette, brush.block.color));
    if (ImGui::IsItemHovered())
      ImGui::SetTooltip("%s", info.title);
    ImGui::PopID();
  }

  // ── Colors ──
  ImGui::TextUnformatted("Colors (right click to edit)");
  const float swatch = ImGui::GetFrameHeight() * 1.2f;
  const auto commit = [&](const std::vector<color3>& now) {
    if (!state->before)
      return;
    // The command reads the old value from the map: put it back first.
    const std::vector<color3> after = now;
    target->map->set_block_colors(*state->before);
    state->before.reset();
    em.execute(gs, std::make_unique<set_field_command>(
                       target->ref, "block_colors"_key, colors_value(after), "TilemapComponent"_key));
  };
  for (size_t i = 0; i <= palette.size(); ++i) {
    if (i)
      next(swatch);
    ImGui::PushID(static_cast<int>(i));
    if (i == palette.size()) {
      if (palette.size() + 1 < static_cast<size_t>(kBlockColors) && ImGui::Button("+", {swatch, swatch})) {
        std::vector<color3> more = palette;
        more.push_back({0.8f, 0.8f, 0.8f});
        state->before = palette;
        commit(more);
        brush.block.color = static_cast<uint8_t>(more.size());
        choose();
      }
      ImGui::PopID();
      break;
    }
    const color3 c = palette[i];
    const ImVec2 at = ImGui::GetCursorScreenPos();
    if (ImGui::ColorButton("##color", {c.r, c.g, c.b, 1.0f}, ImGuiColorEditFlags_NoTooltip, {swatch, swatch})) {
      brush.block.color = static_cast<uint8_t>(i + 1);
      choose();
    }
    if (brush.block.color == i + 1)
      dl->AddRect({at.x - 1, at.y - 1}, {at.x + swatch + 1, at.y + swatch + 1}, IM_COL32(255, 255, 255, 255), 2.0f, 0, 2.0f);
    if (ImGui::BeginPopupContextItem("##edit")) {
      float rgb[3]{c.r, c.g, c.b};
      if (ImGui::ColorPicker3("##picker", rgb, ImGuiColorEditFlags_NoSidePreview)) {
        // Shown while it is dragged; one undo step at the end.
        if (!state->before)
          state->before = palette;
        std::vector<color3> edited = palette;
        edited[i] = {rgb[0], rgb[1], rgb[2]};
        target->map->set_block_colors(edited);
      }
      state->editing = ImGui::GetFrameCount();
      ImGui::EndPopup();
    }
    ImGui::PopID();
  }
  if (state->before && (!ImGui::IsAnyItemActive() || state->editing != ImGui::GetFrameCount()))
    commit(target->map->block_colors());
}

void draw_block_guide(wish::imgui_renderer& r, const wish::ui_element& node, const wish::context& s) {
  auto& gs = const_cast<context&>(static_cast<const context&>(s));
  const auto target = gs.editor_manager ? selected_tilemap(gs) : std::nullopt;
  if (!target || gs.editor_manager->blocks_mode() || !gs.editor_manager->show_block_guides())
    return;
  const item_group whole;
  const auto slot = gs.editor_manager->current_block_slot_hover();
  if (!slot) {
    ImGui::TextUnformatted("Point at a block to see its reference tile.");
    return;
  }
  const block_ref& b = slot->block;
  ImGui::Text("%s, %s%s", block_shape_name(b.shape), slot->side == tile_face::floor ? "top" : tile_face_name(slot->side),
      b.flipped ? ", upside down" : "");
  const float size = static_cast<float>(std::max(node.get_as<int32_t>("size"_key, 160), 32));
  const ImVec2 at = ImGui::GetCursorScreenPos();
  ImGui::Dummy({size, size});
  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(at, {at.x + size, at.y + size}, IM_COL32(40, 40, 46, 255));
  const tile_brush brush = gs.editor_manager->current_tile_brush();
  int32_t id = brush.kind == tile_brush::kind_t::tile ? brush.id : 0;
  if (brush.kind == tile_brush::kind_t::terrain)
    id = pick_weighted(target->ts->candidates(std::vector<int32_t>(kTileVertices, brush.id)), {}, 0);
  const tile_def* def = id && target->atlas ? target->ts->tile(id & kTileIdMask) : nullptr;
  if (const int32_t image = def ? target->ts->image_at(*def, *target->atlas, 0.0) : -1; image >= 0) {
    const atlas_image_entry& entry = target->atlas->image(image);
    if (const ImTextureID tex = resolve_atlas_page_texture(
            r, *target->atlas, target->ts->definition().atlas, atlas_channel::Albedo, entry.page, s))
      dl->AddImage(tex, at, {at.x + size, at.y + size}, to_im(entry.uv.min), to_im(entry.uv.max));
  }
  for (const auto& line : block_guide_lines(b, slot->side)) {
    const auto p = [&](vec2 v) { return ImVec2{at.x + v.x * size, at.y + v.y * size}; };
    dl->AddLine(p(line[0]), p(line[1]), IM_COL32(0, 0, 0, 160), 4.0f);
    dl->AddLine(p(line[0]), p(line[1]), IM_COL32(255, 220, 60, 255), 2.0f);
  }
}

} // namespace bdg::genie::viewport

#endif // GENIE_PLAYER_ONLY

#endif // WISH_IMGUI_ENABLED
