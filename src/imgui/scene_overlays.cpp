// MIT License © 2026 Binary Dice Games
/**
 * @file scene_overlays.cpp
 * @brief Grid, wireframe, physics, navigation, selection and plane overlays.
 */
#include "src/imgui/viewport_editor.hpp"
#include "src/animation/property_animation_manager.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/config/config.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/logging/genie_log.hpp"
#include "src/math/facing.hpp"
#include "src/math/view_2d.hpp"
#include "src/navigation/nav_manager.hpp"
#include "src/physics/physics_manager.hpp"
#include "src/render/post_chain.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/light_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/occluder_component.hpp"
#include "src/scene/occluder_index.hpp"
#include "src/scene/rigidbody_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/shown_image.hpp"
#include "src/scene/sort_order.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/text_component.hpp"
#include "src/scene/tilemap_collision.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/tilemap_draw.hpp"
#include "src/scene/trigger_component.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/vision/vision_manager.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/editor/prefab_commands.hpp"
#include "src/editor/scene_path.hpp"
#include "src/editor/sketch_tool.hpp"
#include "src/imgui/asset_preview.hpp"
#endif

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <set>
#include <vector>

#ifdef WISH_IMGUI_ENABLED

#ifndef GENIE_PLAYER_ONLY

namespace bdg::genie::viewport {

using namespace bdg::bison;
namespace wish = bdg::wish;

// ── Grid + wireframe overlays (shared, mode-agnostic) ────────────────────
//
// Both driven by editor_manager (show_grid()/current_debug_view(), src/
// editor/DESIGN.md), and both, like render_text_overlay() below, called
// from render_viewport_deferred() right after its composite
// ImGui::ImageWithBg() call, drawn directly onto the window's real draw list
// rather than baked into the offscreen render target.
//
// Wireframe is deliberately an overlay, not a real GPU polygon-mode switch:
// a true wireframe fill mode would need a new field on the genie-owned
// deferred_capable_renderer/gpu_pipeline_desc interface, an
// SDL_GPU_FILLMODE_LINE-based implementation in sdl3_gpu_renderer, *and* a
// line-emulation path in sdl3_gl_renderer's GLES profile (WebGL2 has no
// polygon-mode primitive at all) -- real work, on both of genie's
// renderers (spec/01_core_architecture/DESIGN.md's
// "Architectural decisions" section), for a debug visualization this
// iteration's scope is a mesh-cell outline view, not a render-pipeline feature.
// Drawing outlines the same way the gizmo/grid already do gets a mode-agnostic
// wireframe view "for free": zero GPU-pipeline changes, independent of the
// G-buffer, and is exactly as useful for spotting a mesh cell's
// actual bounds. The composited image is dimmed first (a scrim rect) so the
// outlines read clearly against it, rather than competing with full-brightness
// shading underneath.

void render_grid_overlay(const view_2d& view, float cell) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  if (cell <= 0.0f)
    return;
  float step = cell;
  while (step * view.zoom < kMinGridPixels)
    step *= 2.0f;

  const rect visible = view.visible_rect();
  float min_x = std::floor(visible.min.x / step) * step;
  float min_y = std::floor(visible.min.y / step) * step;

  dl->PushClipRect(to_im(view.origin), to_im(view.origin + view.size), true);
  for (float x = min_x; x <= visible.max.x; x += step)
    dl->AddLine(to_im(view.to_screen({x, visible.min.y})), to_im(view.to_screen({x, visible.max.y})),
        kGridLineColor, 1.0f);
  for (float y = min_y; y <= visible.max.y; y += step)
    dl->AddLine(to_im(view.to_screen({visible.min.x, y})), to_im(view.to_screen({visible.max.x, y})),
        kGridLineColor, 1.0f);
  dl->PopClipRect();
}

/// @brief Screen corners of @p obj's local rect @p local as @p obj is drawn in
///        @p base: at its height, standing up or lying on the ground.
std::array<ImVec2, 4> drawn_corners(const view_2d& base, object& obj, const rect& local) {
  view_2d view = standing_view(object_view(base, obj), obj);
  transform2d world = obj.world_transform();
  if (!view.stand && view.heading != view_heading::north && drawn_upright(obj)) {
    // An upright sprite stays standing in a turned view.
    world = view.view_transform(world, true, object_floor_offset(obj));
    view = view.facing_north();
  }
  auto at = [&](float x, float y) { return to_im(view.to_screen(world.apply({x, y}))); };
  return {at(local.min.x, local.min.y), at(local.max.x, local.min.y), at(local.max.x, local.max.y),
      at(local.min.x, local.max.y)};
}

void render_wireframe_overlay(scene& sc, const view_2d& base) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(to_im(base.origin), to_im(base.origin + base.size), kWireframeScrimColor);

  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    if (!lyr.visible())
      return;
    const view_2d view = layer_view(base, lyr);
    for (const mesh_cell_ref& cell : lyr.query(view.visible_rect())) {
      object* obj = cell.obj;
      auto* mesh = obj->component_as<sprite_component>();
      if (!mesh)
        continue;
      const auto p = drawn_corners(
          base, *obj, shown_image(*obj, *mesh, nullptr, &view).place(mesh->local_cell_rect(cell.cell_index)));
      dl->AddQuad(p[0], p[1], p[2], p[3], kWireframeLineColor, 1.5f);
    }
  });
}

/// @brief Draws points of the physics plane where the simulation has them
///        (spec/55_side_view/DESIGN.md section 3.4), so every view shows the
///        same shapes: lying on the ground of a floor-plane scene, standing at
///        their depth in a vertical-plane one. A view along the plane sees it
///        edge on, as a line.
struct physics_plane_view {
  view_2d view;
  /// Points are (x, -height), else floor points.
  bool vertical = false;

  /// @param lyr  The collider's layer.
  physics_plane_view(const view_2d& base, const layer& lyr, bool vertical_physics) : view(layer_view(base, lyr)) {
    // A planar layer (HUD, backdrop) has no heights: it shows (x, y).
    vertical = vertical_physics && !planar();
  }

  bool planar() const { return view.level_height <= 0.0f; }

  /// @brief Screen position of plane point @p p; @p across is its coordinate
  ///        across the plane: the height, or in a vertical scene the depth.
  ImVec2 at(vec2 p, float across) const {
    if (planar())
      return to_im(view.to_screen(p));
    if (vertical)
      return to_im(view.to_screen_upright({p.x, across}, {p.x, across + p.y}));
    return to_im(view.to_screen_upright(p, {p.x, p.y - across}));
  }
};

void render_physics_overlay(scene& sc, const view_2d& base, asset_manager* assets) {
  constexpr ImU32 kStaticColor = IM_COL32(80, 230, 110, 255);
  constexpr ImU32 kDynamicColor = IM_COL32(255, 150, 40, 255);
  constexpr ImU32 kKinematicColor = IM_COL32(90, 160, 255, 255);
  constexpr ImU32 kTriggerColor = IM_COL32(60, 230, 230, 255);
  constexpr int kCircleSegments = 24;
  const bool vertical = sc.vertical_physics();

  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(to_im(base.origin), to_im(base.origin + base.size), true);

  // One closed outline of local-space points; `world` maps them to the plane.
  auto draw_outline = [&](const physics_plane_view& view, const transform2d& world, const std::vector<vec2>& local,
                          float across, ImU32 color) {
    if (local.size() < 3)
      return;
    std::vector<ImVec2> points;
    points.reserve(local.size());
    ImVec2 lo{FLT_MAX, FLT_MAX}, hi{-FLT_MAX, -FLT_MAX};
    for (vec2 p : local) {
      points.push_back(view.at(world.apply(p), across));
      lo = {std::min(lo.x, points.back().x), std::min(lo.y, points.back().y)};
      hi = {std::max(hi.x, points.back().x), std::max(hi.y, points.back().y)};
    }
    // Edge on: a closed polyline would fold back over itself.
    if (hi.x - lo.x < 0.5f || hi.y - lo.y < 0.5f)
      dl->AddLine(lo, hi, color, 1.5f);
    else
      dl->AddPolyline(points.data(), static_cast<int>(points.size()), color, ImDrawFlags_Closed, 1.5f);
  };
  // Box or circle outline in local space around `center`.
  auto shape_points = [&](key_t shape, vec2 center, float width, float height, float radius) {
    std::vector<vec2> pts;
    if (shape.id == "Circle"_key.id) {
      for (int i = 0; i < kCircleSegments; ++i) {
        const float a = 6.2831853f * float(i) / float(kCircleSegments);
        pts.push_back({center.x + radius * std::cos(a), center.y + radius * std::sin(a)});
      }
    } else {
      const float hw = 0.5f * width;
      const float hh = 0.5f * height;
      pts = {{center.x - hw, center.y - hh}, {center.x + hw, center.y - hh}, {center.x + hw, center.y + hh},
          {center.x - hw, center.y + hh}};
    }
    return pts;
  };
  // An object's own shape, placed as `plane_transform()` in
  // physics_manager.cpp places it.
  auto draw_object_shape = [&](const physics_plane_view& view, object& obj, const std::vector<vec2>& local,
                               ImU32 color) {
    transform2d world = obj.world_transform();
    const float height = height_of(obj);
    const float across = view.vertical ? world.ty : height;
    if (view.vertical)
      world.ty = -height;
    draw_outline(view, world, local, across, color);
  };
  auto body_color = [&](const rigidbody_component& rb) {
    const key_t type = rb.get_as<key_t>("body_type"_key, "Static"_key);
    return type.id == "Dynamic"_key.id ? kDynamicColor
        : type.id == "Kinematic"_key.id ? kKinematicColor
                                        : kStaticColor;
  };

  sc.for_each_component<rigidbody_component>(
      "RigidbodyComponent"_key, [&](layer& lyr, object& obj, rigidbody_component& rb) {
        const body_collider c = rigidbody_collider(obj, rb, assets);
        if (c.pending)
          return;
        draw_object_shape({base, lyr, vertical}, obj,
            shape_points(c.circle ? "Circle"_key : "Box"_key, c.centre, 2.0f * c.half.x, 2.0f * c.half.y, c.radius),
            body_color(rb));
      });

  sc.for_each_component<trigger_component>(
      "TriggerComponent"_key, [&](layer& lyr, object& obj, trigger_component& tr) {
        draw_object_shape({base, lyr, vertical}, obj,
            shape_points(tr.get_as<key_t>("shape"_key, "Box"_key), {0.0f, 0.0f}, tr.get_as<float>("width"_key, 1.0f),
                tr.get_as<float>("height"_key, 1.0f), tr.get_as<float>("radius"_key, 0.5f)),
            kTriggerColor);
      });

  sc.for_each_component<tilemap_component>(
      "TilemapComponent"_key, [&](layer& lyr, object& obj, tilemap_component& map) {
        if (map.tile_sprite() || !map.collision_enabled())
          return;
        const tileset_asset* ts = collision_tileset(map, map.cached_tileset());
        if (!ts)
          return;
        const physics_plane_view view{base, lyr, vertical};
        const transform2d world = map.world_transform(ts);
        const float height = placed_height(obj);
        auto draw_all = [&](const transform2d& to_plane, const std::vector<collision_polygon>& polys, float across) {
          for (const collision_polygon& poly : polys)
            draw_outline(view, to_plane, poly, across, kStaticColor);
        };
        if (view.vertical) {
          const transform2d plane{world.m00, 0.0f, 0.0f, world.m11, world.tx, -height};
          // Facing the plane, only the focused depth row: rows do not touch,
          // and they would cover each other.
          const bool facing = view.view.pitch == view_pitch::side &&
              (view.view.heading == view_heading::north || view.view.heading == view_heading::south);
          for (const slice_collision& slice : tilemap_slice_collision(map, *ts)) {
            const float depth = map.grid(ts).cell_size().y;
            const vec2 far_edge = world.apply({0.0f, static_cast<float>(slice.row) * depth});
            const vec2 near_edge = world.apply({0.0f, static_cast<float>(slice.row + 1) * depth});
            const vec2 row = (far_edge + near_edge) * 0.5f;
            if (facing && !in_focus_row(view.view, row, view.view.level_height))
              continue;
            // The shapes fill the row's depth: drawn on its edge nearest the
            // viewer, where the faces it sees are painted.
            const float toward = view.view.turn(near_edge).y - view.view.turn(far_edge).y;
            const float across = std::abs(toward) < 1e-3f ? row.y : toward > 0.0f ? near_edge.y : far_edge.y;
            for (const auto* polys : {&slice.polygons, &slice.platforms, &slice.one_way, &slice.walls})
              draw_all(plane, *polys, across);
          }
          return;
        }
        // Each level's shapes on that level's floor. A ramp's belong to the
        // level above too; they are drawn once, where the ramp starts.
        std::set<int32_t> wall_levels, ramp_levels;
        for (const face_ref& at : map.faces())
          if (is_ramp(at.face))
            ramp_levels.insert(at.level);
          else if (at.face != tile_face::floor)
            wall_levels.insert(at.level);
        // As high as `make_wall()` draws the level.
        const float level_rise = map.grid(ts).cell_size().y * world.m11;
        auto level_height = [&](int32_t level) { return height + static_cast<float>(level) * level_rise; };
        for (tile_coord chunk : tilemap_level_collision_chunks(map)) {
          for (const face_ref& at : map.faces())
            if (at.face == tile_face::floor)
              draw_all(world, tilemap_chunk_collision(map, *ts, chunk, {}, at), level_height(at.level));
          for (int32_t level : wall_levels)
            draw_all(world, tilemap_chunk_wall_collision(map, *ts, chunk, 0.0f, level), level_height(level));
          for (int32_t level : ramp_levels) {
            draw_all(world, tilemap_chunk_ramp_guards(map, *ts, chunk, level), level_height(level));
            draw_all(world, tilemap_chunk_ramp_blocks(map, *ts, chunk, level), level_height(level));
          }
          for (int32_t level : map.block_levels())
            for (const block_footprint& f : tilemap_chunk_block_collision(map, *ts, chunk, level))
              draw_all(world, {f.polygon}, level_height(level));
        }
      });

  // A tile sprite's tiles collide on its object's body.
  sc.for_each_component<tilemap_component>(
      "TileSpriteComponent"_key, [&](layer& lyr, object& obj, tilemap_component& map) {
        tileset_asset* ts = map.cached_tileset();
        if (!map.collision_enabled() || !ts || ts->state() != "loaded"_key)
          return;
        const auto* rb = dynamic_cast<rigidbody_component*>(obj.find_component("RigidbodyComponent"_key));
        for (tile_coord chunk : tilemap_collision_chunks(map))
          for (const collision_polygon& poly : tilemap_chunk_collision(map, *ts, chunk))
            draw_object_shape({base, lyr, vertical}, obj, poly, rb ? body_color(*rb) : kStaticColor);
      });

  // Light occluders (spec/50_light_occlusion/DESIGN.md 5.3): the edges that
  // block light -- components and merged tile outlines -- in yellow, and a red
  // cross on every occluding light whose floor point lies inside one (such a
  // light ignores that occluder).
  constexpr ImU32 kOccluderColor = IM_COL32(250, 210, 60, 255);
  constexpr ImU32 kInsideColor = IM_COL32(255, 70, 60, 255);
  std::vector<layer*> occluder_layers;
  auto note_layer = [&](layer& lyr) {
    if (std::find(occluder_layers.begin(), occluder_layers.end(), &lyr) == occluder_layers.end())
      occluder_layers.push_back(&lyr);
  };
  sc.for_each_component<occluder_component>(
      "OccluderComponent"_key, [&](layer& lyr, object&, occluder_component&) { note_layer(lyr); });
  sc.for_each_component<tilemap_component>("TilemapComponent"_key, [&](layer& lyr, object&, tilemap_component& map) {
    if (map.occludes())
      note_layer(lyr);
  });
  std::vector<std::vector<occlusion::edge>> layer_edges(occluder_layers.size());
  for (size_t i = 0; i < occluder_layers.size(); ++i) {
    const view_2d view = layer_view(base, *occluder_layers[i]);
    // Occluders are floor shapes; a side view's are those of its collision.
    if (view.pitch == view_pitch::side)
      continue;
    gather_occluder_edges(*occluder_layers[i], view.visible_rect(), layer_edges[i]);
    for (const occlusion::edge& e : layer_edges[i])
      dl->AddLine(to_im(view.to_screen(e.a)), to_im(view.to_screen(e.b)), kOccluderColor, 2.0f);
  }
  sc.for_each_component<light_component>("LightComponent"_key, [&](layer& lyr, object& obj, light_component& light) {
    if (!light.occludes() || light.get_as<key_t>("light_type"_key, "Point"_key).id != "Point"_key.id)
      return;
    const auto it = std::find(occluder_layers.begin(), occluder_layers.end(), &lyr);
    if (it == occluder_layers.end())
      return;
    const vec2 floor = light.placement(obj.world_transform()).floor;
    const auto& edges = layer_edges[static_cast<size_t>(it - occluder_layers.begin())];
    if (occlusion::polygons_containing(edges, floor, 1.0f).empty())
      return;
    const ImVec2 c = to_im(object_view(base, obj).to_screen(floor));
    dl->AddLine({c.x - 6, c.y - 6}, {c.x + 6, c.y + 6}, kInsideColor, 2.5f);
    dl->AddLine({c.x - 6, c.y + 6}, {c.x + 6, c.y - 6}, kInsideColor, 2.5f);
  });

  dl->PopClipRect();
}

void render_nav_overlay(const context& gs, scene& sc, const view_2d& view) {
  if (!gs.nav_manager)
    return;
  ImDrawList* dl = ImGui::GetWindowDrawList();
  auto to_screen = [&](vec2 world) { return to_im(view.to_screen(world)); };
  // A vertical-plane row's points are (x, -height) at its depth.
  auto in_row = [&](vec2 p, std::optional<float> depth) {
    return depth ? to_im(view.to_screen_upright({p.x, *depth}, {p.x, *depth + p.y})) : to_screen(p);
  };

  dl->PushClipRect(to_im(view.origin), to_im(view.origin + view.size), true);
  // The floor plane shows the editor's active level, raised to its height
  // (spec/54_tilemap_levels DESIGN 3.5).
  const int32_t shown_level = gs.editor_manager && !sc.vertical_physics() ? gs.editor_manager->tile_level() : 0;
  const float lift = static_cast<float>(shown_level) * sc.cell_size();
  gs.nav_manager->for_each_cell_in_view(sc, view.visible_rect(), [&](const nav_overlay_cell& cell) {
    if (!cell.depth && cell.level != shown_level)
      return;
    // From the side, only the focused depth row: rows cover each other. A
    // vertical-plane row seen along itself does not.
    const vec2 mid = (cell.world_rect.min + cell.world_rect.max) * 0.5f;
    if (view.pitch == view_pitch::side &&
        (!cell.depth || view.heading == view_heading::north || view.heading == view_heading::south) &&
        !in_focus_row(view, cell.depth ? vec2{mid.x, *cell.depth} : mid, sc.cell_size()))
      return;
    auto at = [&](vec2 p) {
      return cell.depth || lift == 0.0f ? in_row(p, cell.depth) : to_im(view.to_screen_upright(p, {p.x, p.y - lift}));
    };
    ImU32 color;
    if (cell.dynamically_blocked)
      color = kNavDynamicBlockedColor;
    else if (!cell.walkable)
      color = kNavBlockedColor;
    else if (cell.terrain_cost != 1.0f)
      color = kNavCostColor;
    else
      color = kNavWalkableColor;
    const rect& r = cell.world_rect;
    const ImVec2 q[4] = {at(r.min), at({r.max.x, r.min.y}), at(r.max), at({r.min.x, r.max.y})};
    ImVec2 lo = q[0], hi = q[0];
    for (const ImVec2& p : q) {
      lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
      hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
    }
    if (hi.x - lo.x < 0.5f || hi.y - lo.y < 0.5f)
      dl->AddLine(lo, hi, color, 3.0f); // edge on
    else
      dl->AddQuadFilled(q[0], q[1], q[2], q[3], color);
    if (cell.ramp_dx || cell.ramp_dy) {
      // A ramp cell: a tick from its centre uphill.
      const vec2 c = (r.min + r.max) * 0.5f;
      const vec2 up{static_cast<float>(cell.ramp_dx), static_cast<float>(cell.ramp_dy)};
      dl->AddLine(at(c - up * ((r.max.x - r.min.x) * 0.3f)), at(c + up * ((r.max.x - r.min.x) * 0.3f)),
          kNavPathColor, 2.0f);
    }
  });
  gs.nav_manager->for_each_wall(sc, [&](const std::vector<vec2>& polygon, std::optional<float> depth) {
    std::vector<ImVec2> points;
    for (vec2 p : polygon)
      points.push_back(in_row(p, depth));
    dl->AddPolyline(points.data(), static_cast<int>(points.size()), kNavBlockedColor, ImDrawFlags_Closed, 2.0f);
  });

  if (gs.editor_manager) {
    std::vector<vec2> path = gs.editor_manager->nav_test_path();
    // The navmesh window queries the row at depth 0.
    const std::optional<float> depth =
        sc.vertical_physics() ? std::optional<float>(sc.cell_size() * 0.5f) : std::nullopt;
    for (std::size_t i = 1; i < path.size(); ++i)
      dl->AddLine(in_row(path[i - 1], depth), in_row(path[i], depth), kNavPathColor, 2.5f);
    for (const vec2& p : path)
      dl->AddCircleFilled(in_row(p, depth), 4.0f, kNavPathColor);
  }
  dl->PopClipRect();
}

// ── Selection outline ────────────────────────────────────────────────────────
//
// Draws the oriented bounds (mesh footprint and/or text box, rotated and
// scaled with the object) of every selected object, in edit mode, on top of
// the scene. Shared by both render modes.

/// @brief Local-space bounds of @p obj's drawable components; `nullopt` if it
///        has none (lights etc. get their icon ring instead). @p view is its
///        layer's view.
std::optional<rect> object_local_bounds(object& obj, const view_2d& view) {
  std::optional<rect> out;
  auto grow = [&](const rect& r) {
    if (!out) {
      out = r;
      return;
    }
    out->min = {std::min(out->min.x, r.min.x), std::min(out->min.y, r.min.y)};
    out->max = {std::max(out->max.x, r.max.x), std::max(out->max.y, r.max.y)};
  };
  if (auto* mesh = obj.component_as<sprite_component>()) {
    // Same placement as sprite_component::local_cell_rect(): the pivot (0..1 of
    // the mesh size) sits at the object's origin, not the mesh center.
    float w = mesh->width();
    float h = mesh->height();
    vec2 p = mesh->pivot();
    if (w > 0.0f && h > 0.0f)
      grow(shown_image(obj, *mesh, nullptr, &view).place(rect{{-w * p.x, -h * p.y}, {w * (1.0f - p.x), h * (1.0f - p.y)}}));
  }
  if (auto* text = obj.component_as<text_component>()) {
    rect r = text->local_rect();
    if (r.max.x > r.min.x && r.max.y > r.min.y)
      grow(r);
  }
  return out;
}

/// @brief Size, in screen pixels, of each arm of the sort-point marker.
constexpr float kSortPointMarkerArm = 5.0f;
/// @brief Draws the selection's sort-point marker: a small cyan cross at
///        @p center (screen space).
void draw_sort_point_marker(ImDrawList& dl, ImVec2 center) {
  const ImU32 col = IM_COL32(60, 220, 255, 255);
  const float k = kSortPointMarkerArm;
  dl.AddLine(ImVec2(center.x - k, center.y), ImVec2(center.x + k, center.y), col, 2.0f);
  dl.AddLine(ImVec2(center.x, center.y - k), ImVec2(center.x, center.y + k), col, 2.0f);
}

void render_ramp_arrows(scene& sc, const view_2d& base, const slice_cut* cut) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(to_im(base.origin), to_im(base.origin + base.size), true);
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    if (!lyr.visible())
      return;
    const view_2d view = layer_view(base, lyr);
    const rect seen = view.visible_rect();
    lyr.for_each_component<tilemap_component>("TilemapComponent"_key, [&](object& obj, tilemap_component& map) {
      if (!map.has_structure() || !visible_in_tree(obj))
        return;
      std::vector<tile_coord> chunks;
      for (const face_ref& at : map.faces())
        if (is_ramp(at.face))
          for (tile_coord c : map.chunk_coords(std::nullopt, at))
            if (std::find(chunks.begin(), chunks.end(), c) == chunks.end() &&
                tilemap_chunk_world_rect(map, c).intersects(seen))
              chunks.push_back(c);
      if (chunks.empty())
        return;
      view_2d north = view.facing_north();
      north.lift += placed_height(obj);
      face_view ramps;
      ramps.faces = kRampFaces;
      for (const wall_draw& w : visible_walls(map, chunks, 0.0, ramps)) {
        if (w.shape)
          continue;
        if (cut && cut->hides() && map.cached_tileset() &&
            face_sliced_out(*cut, map, map.cached_tileset(), w.cell, w.at))
          continue;
        vec2 corner[4];
        for (int i = 0; i < 4; ++i) {
          const vec2 g = view.turn(w.ground[i]);
          corner[i] = north.to_screen_raised(g, {g.x, g.y - w.heights[i]});
        }
        // ground[0..1] is the uphill edge, ground[2..3] the downhill one.
        const vec2 high = (corner[0] + corner[1]) * 0.5f, low = (corner[2] + corner[3]) * 0.5f;
        const vec2 centre = (high + low) * 0.5f, span = high - low;
        const float length = span.length();
        const float width = (corner[1] - corner[0]).length();
        if (length < 6.0f || width < 6.0f)
          continue;
        const vec2 dir = span * (1.0f / length), side{-dir.y, dir.x};
        const float reach = std::min(length, width) * 0.35f;
        const vec2 tip = centre + dir * reach, tail = centre - dir * reach;
        const vec2 head = tip - dir * (reach * 0.8f);
        const ImVec2 arrow[3] = {to_im(tip), to_im(head + side * (reach * 0.6f)), to_im(head - side * (reach * 0.6f))};
        const float thick = std::clamp(reach * 0.18f, 1.5f, 4.0f);
        dl->AddLine(to_im(tail), to_im(head), IM_COL32(20, 20, 30, 200), thick + 2.0f);
        dl->AddLine(to_im(tail), to_im(head), IM_COL32(255, 255, 255, 230), thick);
        dl->AddTriangleFilled(arrow[0], arrow[1], arrow[2], IM_COL32(255, 255, 255, 230));
        dl->AddPolyline(arrow, 3, IM_COL32(20, 20, 30, 200), ImDrawFlags_Closed, 1.5f);
      }
    });
  });
  dl->PopClipRect();
}

void render_side_walls(scene& sc, const view_2d& base, const slice_cut* cut) {
  if (base.pitch == view_pitch::isometric)
    return;
  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(to_im(base.origin), to_im(base.origin + base.size), true);
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    if (!lyr.visible())
      return;
    lyr.for_each_component<tilemap_component>("TilemapComponent"_key, [&](object& obj, tilemap_component& map) {
      if (!map.has_structure() || !visible_in_tree(obj))
        return;
      const view_2d view = object_view(base, obj);
      const bool side = view.pitch == view_pitch::side;
      std::vector<tile_coord> chunks;
      for (const face_ref& at : map.filled())
        for (tile_coord c : map.chunk_coords(std::nullopt, at))
          if (std::find(chunks.begin(), chunks.end(), c) == chunks.end())
            chunks.push_back(c);
      for (const wall_draw& w : visible_walls(map, chunks, 0.0)) {
        if (cut && cut->hides() && map.cached_tileset() &&
            face_sliced_out(*cut, map, map.cached_tileset(), w.cell, w.at))
          continue;
        const vec2 a = view.turn(w.left), b = view.turn(w.right);
        if (w.shape) // seen as what it is
          continue;
        if (w.flat() || std::abs(a.y - b.y) <= std::abs(a.x - b.x))
          continue;
        auto at = [&](vec2 ground, float height) {
          return to_im(view.to_screen_raised(ground, {ground.x, ground.y - height}));
        };
        // Down on it a wall is its foot, from the side an upright line.
        const vec2 nearer = a.y > b.y ? w.left : w.right;
        dl->AddLine(side ? at(nearer, w.bottom) : at(w.left, w.bottom),
            side ? at(nearer, w.top) : at(w.right, w.bottom), IM_COL32(170, 200, 255, 220), 2.0f);
      }
    });
  });
  dl->PopClipRect();
}

void handle_view_direction_keys(const context& gs, int32_t view) {
  if (!gs.editor_manager || !ImGui::IsItemHovered() || ImGui::GetIO().WantTextInput)
    return;
  const int turn = (ImGui::IsKeyPressed(ImGuiKey_Period, false) ? 1 : 0) -
      (ImGui::IsKeyPressed(ImGuiKey_Comma, false) ? 1 : 0);
  if (turn != 0) {
    gs.editor_manager->set_view_direction(turned_heading(gs.editor_manager->view_direction(view), turn), view);
    gs.editor_manager->notify_view_changed();
  }
}

// ── Active plane (spec/55_side_view section 4) ──────────────────────────────

edit_plane make_edit_plane(context& gs, scene& sc, key_t scene_name, const view_2d& base) {
  edit_plane p;
  const editor_manager& em = *gs.editor_manager;
  auto target = selected_tilemap(gs);
  p.vertical = base.pitch == view_pitch::side;
  // The grid gizmo's floor or slice. A tile tool on a map without levels
  // paints the ground.
  const bool ground = !p.vertical && target && !target->map->takes_structure(target->ts) &&
      em.current_tile_tool() != tile_tool::none;
  p.level = ground ? 0 : em.tile_slice(slice_axis(base.pitch, base.heading));
  p.level_height = sc.cell_size();
  if (target) {
    p.view = object_view(base, *target->obj);
    const transform2d world = target->map->world_transform();
    const vec2 cell = target->map->grid(target->ts).cell_size();
    p.origin = {world.tx, world.ty};
    p.cell = {cell.x * std::abs(world.m00), cell.y * std::abs(world.m11)};
    if (!p.vertical && target->map->takes_structure(target->ts) && em.current_tile_tool() != tile_tool::none)
      p.level = painted_level(em);
    // A map's levels are whole scene cells, subdivided or not
    // (spec/56_scene_grid/DESIGN.md 3.4); a tile sprite is edited in its own
    // local grid (3.5).
    if (target->map->tile_sprite())
      p.level_height = p.cell.y;
  } else {
    p.view = grid_view(gs, scene_name, base);
    p.cell = {p.level_height, p.level_height};
  }
  if (p.vertical)
    p.row = facing_row(p.view, p.origin, p.cell, p.level);
  else
    p.z = static_cast<float>(p.level) * p.level_height;
  return p;
}

/// @brief The plane coordinates the view shows, (min, max).
std::optional<rect> plane_bounds(const edit_plane& p) {
  if (!p.vertical) {
    // The visible ground, shifted to the plane's height.
    const rect seen = p.view.visible_rect();
    const vec2 rise = p.view.ground_vector({0.0f, p.z + p.view.lift});
    return rect{{seen.min.x + rise.x, seen.min.y + rise.y}, {seen.max.x + rise.x, seen.max.y + rise.y}};
  }
  const vec2 lo = p.view.point_on_row(p.view.origin, p.row);
  const vec2 hi = p.view.point_on_row(p.view.origin + p.view.size, p.row);
  return rect{{std::min(lo.x, hi.x), std::min(lo.y, hi.y)}, {std::max(lo.x, hi.x), std::max(lo.y, hi.y)}};
}

void draw_plane_grid(ImDrawList* dl, const edit_plane& p) {
  const auto bounds = plane_bounds(p);
  if (!bounds || p.step().x <= 0.0f || p.step().y <= 0.0f)
    return;
  vec2 step = p.step();
  // Zoomed far out, only every 2^k-th line is drawn.
  while (step.x * p.view.zoom < kMinGridPixels)
    step.x *= 2.0f;
  while (step.y * p.view.zoom < kMinGridPixels)
    step.y *= 2.0f;
  const vec2 start = p.start();
  const float u0 = start.x + std::floor((bounds->min.x - start.x) / step.x) * step.x;
  const float v0 = start.y + std::floor((bounds->min.y - start.y) / step.y) * step.y;
  if ((bounds->max.x - u0) / step.x > 500.0f || (bounds->max.y - v0) / step.y > 500.0f)
    return;
  constexpr ImU32 kPlaneColor = IM_COL32(150, 200, 255, 70);
  constexpr ImU32 kAxisColor = IM_COL32(150, 200, 255, 160);
  for (float u = u0; u <= bounds->max.x + step.x; u += step.x)
    dl->AddLine(p.at(u, v0), p.at(u, bounds->max.y), std::abs(u - start.x) < 0.5f ? kAxisColor : kPlaneColor, 1.0f);
  for (float v = v0; v <= bounds->max.y + step.y; v += step.y)
    dl->AddLine(p.at(u0, v), p.at(bounds->max.x, v), std::abs(v - start.y) < 0.5f ? kAxisColor : kPlaneColor, 1.0f);
}

void draw_plane_cursor(ImDrawList* dl, const edit_plane& p) {
  if (!ImGui::IsItemHovered())
    return;
  const vec2 mouse = to_vec(ImGui::GetIO().MousePos);
  const auto point = p.point(mouse);
  const auto bounds = plane_bounds(p);
  if (!point || !bounds)
    return;
  const vec2 step = p.step(), start = p.start();
  if (step.x <= 0.0f || step.y <= 0.0f)
    return;
  const int32_t cu = static_cast<int32_t>(std::floor((point->x - start.x) / step.x));
  const int32_t cv = static_cast<int32_t>(std::floor((point->y - start.y) / step.y));
  const float u = start.x + static_cast<float>(cu) * step.x, v = start.y + static_cast<float>(cv) * step.y;
  constexpr ImU32 kCursorColor = IM_COL32(120, 220, 255, 255);
  dl->AddQuadFilled(p.at(u, v), p.at(u + step.x, v), p.at(u + step.x, v + step.y), p.at(u, v + step.y),
      IM_COL32(120, 220, 255, 45));
  dl->AddQuad(p.at(u, v), p.at(u + step.x, v), p.at(u + step.x, v + step.y), p.at(u, v + step.y), kCursorColor, 1.5f);
  dl->AddLine(p.at(bounds->min.x, point->y), p.at(bounds->max.x, point->y), IM_COL32(120, 220, 255, 110), 1.0f);
  dl->AddLine(p.at(point->x, bounds->min.y), p.at(point->x, bounds->max.y), IM_COL32(120, 220, 255, 110), 1.0f);
  const ImVec2 hit = p.at(point->x, point->y);
  // A raised point drops to the floor below, so its height reads.
  const float height = p.vertical ? point->y : p.z;
  if (std::abs(height) > 0.5f) {
    ImVec2 floor;
    if (p.vertical) {
      floor = p.at(point->x, 0.0f);
    } else {
      floor = to_im(p.view.to_screen_upright(*point, *point));
    }
    dl->AddLine(hit, floor, IM_COL32(255, 220, 90, 220), 1.5f);
    dl->AddEllipse(floor, ImVec2(6.0f, 3.0f), IM_COL32(255, 220, 90, 220), 0.0f, 0, 1.5f);
  }
  dl->AddCircleFilled(hit, 4.0f, IM_COL32(20, 22, 28, 220));
  dl->AddCircleFilled(hit, 2.5f, kCursorColor);
  char label[64];
  if (p.vertical)
    std::snprintf(label, sizeof(label), "column %d  level %d  depth %d", cu, cv, p.level);
  else
    std::snprintf(label, sizeof(label), "x %d  y %d  level %d", cu, cv, p.level);
  const ImVec2 extent = ImGui::CalcTextSize(label);
  ImVec2 at(mouse.x + 16.0f, mouse.y + 14.0f);
  // Kept inside the view.
  if (at.x + extent.x + 3.0f > p.view.origin.x + p.view.size.x)
    at.x = mouse.x - extent.x - 12.0f;
  if (at.y + extent.y + 1.0f > p.view.origin.y + p.view.size.y)
    at.y = mouse.y - extent.y - 10.0f;
  dl->AddRectFilled(ImVec2(at.x - 3.0f, at.y - 1.0f), ImVec2(at.x + extent.x + 3.0f, at.y + extent.y + 1.0f),
      IM_COL32(20, 22, 28, 200));
  dl->AddText(at, IM_COL32_WHITE, label);
}

void share_tile_guides(ImDrawList* dl, context& gs, const edit_plane& p, int32_t view, bool hovered) {
  editor_manager& em = *gs.editor_manager;
  const auto target = selected_tilemap(gs);
  if (em.current_tile_tool() == tile_tool::none || !target || !target->map->takes_structure(target->ts) ||
      p.cell.x <= 0.0f || p.cell.y <= 0.0f || p.level_height <= 0.0f)
    return;
  const int32_t frame = ImGui::GetFrameCount();
  const tile_axis own = slice_axis(p.view.pitch, p.view.heading);
  tile_guides guides = em.current_tile_guides();
  guides.shown_frame[static_cast<size_t>(view)] = frame;
  if (hovered)
    if (const auto point = p.point(to_vec(ImGui::GetIO().MousePos))) {
      const vec2 ground = p.vertical ? p.view.unturn({point->x, p.row}) : *point;
      const vec2 at = ground - p.origin;
      guides.cell = {static_cast<int32_t>(std::floor(at.x / p.cell.x)), static_cast<int32_t>(std::floor(at.y / p.cell.y))};
      guides.level = p.vertical ? static_cast<int32_t>(std::floor(point->y / p.level_height)) : em.tile_level();
      // A side view's plane is a face of its blocks, on the edge of two rows.
      if (own == tile_axis::row)
        guides.cell.y = p.level;
      else if (own == tile_axis::column)
        guides.cell.x = p.level;
      guides.map = target->ref;
      guides.cursor_view = view;
      guides.cursor_frame = frame;
    }
  em.set_tile_guides(guides);
  if (!em.show_tile_grid())
    return;

  // A view drawn later in the frame than this one was last seen in the previous.
  auto recent = [&](int32_t then) { return frame - then <= 1; };
  const auto bounds = plane_bounds(p);
  std::array<bool, 3> cut{}; // the axes the other views cut
  for (int32_t v = 0; v < kMaxSceneViews; ++v)
    if (v != view && recent(guides.shown_frame[static_cast<size_t>(v)]))
      cut[static_cast<size_t>(slice_axis(em.scene_view_pitch(v), em.view_direction(v)))] = true;
  cut[static_cast<size_t>(own)] = false;
  const std::pair<tile_axis, ImU32> axes[] = {{tile_axis::level, IM_COL32(90, 150, 255, 0)},
      {tile_axis::row, IM_COL32(110, 220, 100, 0)}, {tile_axis::column, IM_COL32(255, 100, 90, 0)}};
  for (const auto& [axis, color] : axes) {
    if (!bounds || !cut[static_cast<size_t>(axis)])
      continue;
    const float slice = static_cast<float>(em.tile_slice(axis));
    bool across = axis != tile_axis::column; // the strip runs along u
    float from = 0.0f, to = 0.0f;
    if (axis == tile_axis::level) {
      from = slice * p.level_height;
      to = from + p.level_height;
    } else {
      const vec2 lo = p.origin + vec2{slice * p.cell.x, slice * p.cell.y}, hi = lo + p.cell;
      if (p.vertical) {
        across = false;
        from = p.view.turn(lo).x;
        to = p.view.turn(hi).x;
      } else {
        from = across ? lo.y : lo.x;
        to = across ? hi.y : hi.x;
      }
    }
    auto at = [&](float side, bool end) {
      return across ? p.at(end ? bounds->max.x : bounds->min.x, side) : p.at(side, end ? bounds->max.y : bounds->min.y);
    };
    dl->AddQuadFilled(at(from, false), at(from, true), at(to, true), at(to, false), color | IM_COL32(0, 0, 0, 28));
    for (const float side : {from, to})
      dl->AddLine(at(side, false), at(side, true), color | IM_COL32(0, 0, 0, 150), 1.0f);
  }

  if (guides.cursor_view == view || !recent(guides.cursor_frame) || guides.map.object_id != target->ref.object_id ||
      guides.map.scene_name != target->ref.scene_name)
    return;
  const vec2 lo = p.origin + vec2{static_cast<float>(guides.cell.x) * p.cell.x, static_cast<float>(guides.cell.y) * p.cell.y};
  const float z = static_cast<float>(guides.level) * p.level_height;
  // Corners of the block's bottom (0-3) and top (4-7).
  ImVec2 corners[8];
  for (int i = 0; i < 8; ++i) {
    const vec2 g{lo.x + (i % 4 == 1 || i % 4 == 2 ? p.cell.x : 0.0f), lo.y + (i % 4 >= 2 ? p.cell.y : 0.0f)};
    corners[i] = to_im(p.view.to_screen_raised(g, {g.x, g.y - z - (i >= 4 ? p.level_height : 0.0f)}));
  }
  constexpr ImU32 kCursor = IM_COL32(255, 220, 60, 230);
  dl->AddConvexPolyFilled(corners, 4, IM_COL32(255, 220, 60, 60));
  dl->AddPolyline(corners, 4, kCursor, ImDrawFlags_Closed, 2.0f);
  dl->AddPolyline(corners + 4, 4, kCursor, ImDrawFlags_Closed, 1.0f);
  for (int i = 0; i < 4; ++i)
    dl->AddLine(corners[i], corners[i + 4], kCursor, 1.0f);
}

void draw_view_compass(const view_2d& view) {
  if (view.heading == view_heading::north)
    return;
  constexpr float kRadius = 16.0f;
  ImDrawList* dl = ImGui::GetWindowDrawList();
  const ImVec2 c(view.origin.x + view.size.x - kRadius - 8.0f, view.origin.y + kRadius + 8.0f);
  // Along the ground as drawn, which an isometric view foreshortens.
  vec2 north = view.turn_vector({0.0f, -1.0f});
  north.y *= view.ground_squash();
  north = safe_normalized(north, {0.0f, -1.0f});
  const ImVec2 tip(c.x + north.x * (kRadius - 3.0f), c.y + north.y * (kRadius - 3.0f));
  dl->AddCircleFilled(c, kRadius, IM_COL32(20, 20, 20, 170));
  dl->AddCircle(c, kRadius, IM_COL32(200, 200, 200, 200));
  dl->AddLine(c, tip, IM_COL32(255, 90, 80, 255), 2.5f);
  dl->AddText(ImVec2(tip.x - 3.5f, tip.y - 6.5f), IM_COL32(255, 255, 255, 255), "N");
}

/// @brief Whether @p obj, or a child that follows its facing, shows another
///        image per direction (spec/64_directional_sprites).
bool shows_directions(const object& obj) {
  if (auto* sprite = obj.component_as<sprite_component>();
      sprite && sprite->last_source().handle().set >= 0)
    return true;
  if (auto* map = dynamic_cast<tilemap_component*>(obj.find_component("TileSpriteComponent"_key));
      map && map->directional())
    return true;
  bool any = false;
  if (const auto* children = obj.findField<dynamic_ptr>("children"_key); children && *children)
    (*children)->forEachChild<object>([&](key_t, object& child) { any = any || shows_directions(child); });
  return any;
}

/// @brief An arrow on the ground from @p obj's origin the way it faces.
void draw_facing_arrow(ImDrawList& dl, const view_2d& view, const object& obj) {
  constexpr float kLength = 36.0f, kHead = 9.0f;
  constexpr ImU32 kColor = IM_COL32(255, 210, 60, 255);
  const vec2 at = obj.draw_transform().apply({0.0f, 0.0f});
  const vec2 along = safe_normalized(facing_vector(obj.world_facing()), {0.0f, 1.0f}) * (kLength / view.zoom);
  const vec2 from = view.to_screen(at), tip = view.to_screen(at + along);
  const vec2 back = safe_normalized(from - tip, {0.0f, -1.0f}) * kHead;
  const vec2 side{-back.y * 0.6f, back.x * 0.6f};
  dl.AddLine(to_im(from), to_im(tip + back), kColor, 2.5f);
  dl.AddTriangleFilled(to_im(tip), to_im(tip + back + side), to_im(tip + back - side), kColor);
}

void render_selection_outline(const wish::context& s, const view_2d& base, scene& sc) {
  auto& gs = const_cast<context&>(static_cast<const context&>(s));
  if (!gs.editor_manager || gs.editor_manager->current_play_state(gs) == editor_manager::play_state::playing)
    return;
  auto selected = gs.editor_manager->selected_objects();
  if (selected.empty())
    return;
  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(to_im(base.origin), to_im(base.origin + base.size), true);
  for (const auto& ref : selected) {
    object* obj = resolve_object(gs, ref);
    if (!obj)
      continue;
    // On a sorted layer, a cross marks the point the object is sorted by:
    // its group root's sort point (spec/27_sprite_sorting/DESIGN.md
    // section 9), drawn even for objects without visible bounds.
    layer* lyr = owning_layer_of(*obj);
    if (lyr) {
      const view_2d view = standing_view(object_view(base, *obj), *obj);
      draw_sort_point_marker(*dl, to_im(view.to_screen(sort_point(group_root(*obj), view.heading))));
      if (shows_directions(*obj))
        draw_facing_arrow(*dl, view, *obj);
    }
    auto bounds = object_local_bounds(*obj, lyr ? layer_view(base, *lyr) : base);
    if (!bounds)
      continue;
    const auto pts = drawn_corners(base, *obj, *bounds);
    dl->AddPolyline(pts.data(), 4, IM_COL32(255, 160, 40, 255), ImDrawFlags_Closed, 2.0f);
  }
  dl->PopClipRect();
}

} // namespace bdg::genie::viewport

#endif // GENIE_PLAYER_ONLY

#endif // WISH_IMGUI_ENABLED
