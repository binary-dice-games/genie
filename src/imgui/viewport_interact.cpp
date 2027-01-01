// MIT License © 2026 Binary Dice Games
/**
 * @file viewport_interact.cpp
 * @brief Viewport icons, zoom and pan, prefab drops and the gizmo frame.
 */
#include "src/imgui/viewport_editor.hpp"
#include "src/animation/property_animation_manager.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/assets/texture_asset.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/game_ui/ui_components.hpp"
#include "src/game_ui/ui_layout.hpp"
#include "src/imgui/light_gizmo.hpp"
#include "src/logging/genie_log.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/math/view_2d.hpp"
#include "src/navigation/nav_manager.hpp"
#include "src/render/post_chain.hpp"
#include "src/scene/component.hpp"
#include "src/scene/cull_volumes.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/light_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/text_component.hpp"
#include "src/scene/vision_component.hpp"
#include "src/server/genie_context.hpp"
#include "src/vision/vision_manager.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/editor/object_templates.hpp"
#include "src/editor/prefab_commands.hpp"
#include "src/editor/scene_path.hpp"
#include "src/editor/sketch_tool.hpp"
#include "src/imgui/asset_preview.hpp"
#endif

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#ifdef WISH_IMGUI_ENABLED

#ifndef GENIE_PLAYER_ONLY

namespace bdg::genie::viewport {

using namespace bdg::bison;
namespace wish = bdg::wish;

// ── Component icons (lights, audio sources, triggers...) ─────────────────────
//
// Components with no mesh of their own declare a `ViewportIcon`
// (src/editor/editor_icons.hpp); in edit mode the Viewport draws that class's
// `EditorIcon` at the owning object's position, tinted by the component's
// color field when it names one, so the object can be found and clicked. The
// Scene bar's "Icons" menu filters them by category
// (`editor_manager::gizmo_category_visible()`). Shared by both render modes
// and by click-to-select, so what is drawn is exactly what can be picked.

constexpr float kViewportIconSize = 28.0f;

/// One drawable/pickable component icon.
struct viewport_icon_item {
  object* obj = nullptr;
  ImVec2 center{};
  std::string icon;
  ImU32 tint = IM_COL32_WHITE;
  /// Point lights: where their floor point is on screen.
  std::optional<ImVec2> floor;
};

/// A registered component class that has a `ViewportIcon`.
struct viewport_icon_class {
  key_t klass;
  std::string category;
  std::string icon;
  std::string tint_field;
};

const std::vector<viewport_icon_class>& viewport_icon_classes() {
  static const std::vector<viewport_icon_class> classes = [] {
    std::vector<viewport_icon_class> out;
    for (auto& [category, list] : classes_by_category("genie"_key, "Component"_key, false))
      for (auto& choice : list)
        if (auto proto = find_class_prototype("genie"_key, choice.klass))
          if (const auto* vi = (*proto)[dynamic::CLASS].findAttribute<ViewportIcon>(); vi && vi->drawn())
            out.push_back({choice.klass, vi->category(), choice.icon, vi->tint_field()});
    return out;
  }();
  return classes;
}

/// @brief Every visible component icon of @p sc, in draw order (later = on
///        top). Empty while playing or when no editor is attached.
std::vector<viewport_icon_item> collect_viewport_icons(context& gs, scene& sc, const view_2d& base) {
  std::vector<viewport_icon_item> items;
  if (!gs.editor_manager || gs.editor_manager->current_play_state(gs) == editor_manager::play_state::playing)
    return items;
  const std::optional<slice_cut> cut = make_slice_cut(gs, sc);
  for (const auto& cls : viewport_icon_classes()) {
    if (!gs.editor_manager->gizmo_category_visible(cls.category))
      continue;
    sc.for_each_component<component>(cls.klass, [&](layer& lyr, object& obj, component& comp) {
      if (!lyr.visible()) // a hidden layer hides its icons too
        return;
      if (cut && cut->hides() && sliced_out(*cut, obj))
        return;
      viewport_icon_item item;
      item.obj = &obj;
      const view_2d view = object_view(base, obj);
      const vec2 origin = obj.world_transform().apply({0.0f, 0.0f});
      item.center = make_gizmo_frame(base, obj, origin, true).screen(origin);
      item.icon = cls.icon;
      if (auto* light = dynamic_cast<light_component*>(&comp)) {
        if (light->light_type() == "Point"_key) {
          // The light hangs straight above its floor point in every view.
          view_2d stem = view;
          stem.stand = light->placement(obj.world_transform()).floor;
          item.center = to_im(stem.to_screen(origin));
          item.floor = to_im(stem.to_screen(*stem.stand));
        }
      }
      if (!cls.tint_field.empty()) {
        const auto* rgb = comp.findField<std::vector<float>>(key_t{cls.tint_field});
        if (rgb && rgb->size() >= 3)
          item.tint = ImGui::ColorConvertFloat4ToU32(ImVec4((*rgb)[0], (*rgb)[1], (*rgb)[2], 1.0f));
      }
      items.push_back(std::move(item));
    });
  }
  return items;
}

void render_viewport_icons(wish::imgui_renderer& r, const wish::context& s, const view_2d& view, scene& sc) {
  auto& gs = const_cast<context&>(static_cast<const context&>(s));
  if (!gs.asset_manager || !gs.editor_manager)
    return;
  auto items = collect_viewport_icons(gs, sc, view);
  if (items.empty())
    return;
  const auto selected = gs.editor_manager->selected_objects();

  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(to_im(view.origin), to_im(view.origin + view.size), true);
  const float half = kViewportIconSize * 0.5f;
  for (const auto& item : items) {
    // A light's height: a stem from the icon down to a marker on its floor.
    if (item.floor) {
      const ImVec2 f = *item.floor;
      const ImU32 outline = IM_COL32(20, 22, 28, 200);
      dl->AddLine(item.center, f, outline, 3.0f);
      dl->AddLine(item.center, f, item.tint, 1.0f);
      dl->AddEllipseFilled(f, ImVec2(8.0f, 4.0f), outline);
      dl->AddEllipse(f, ImVec2(8.0f, 4.0f), item.tint, 0.0f, 0, 1.5f);
    }
    ImTextureID tex_id{};
    try {
      auto asset = gs.asset_manager->load(item.icon, "TextureAsset"_key);
      if (auto* tex = dynamic_cast<texture_asset*>(asset.get()))
        tex_id = resolve_texture(r, *tex, s);
    } catch (const std::runtime_error&) {
    }
    dl->AddCircleFilled(item.center, half + 3.0f, IM_COL32(20, 22, 28, 150));
    if (tex_id)
      dl->AddImage(tex_id, ImVec2(item.center.x - half, item.center.y - half),
          ImVec2(item.center.x + half, item.center.y + half), ImVec2(0, 0), ImVec2(1, 1), item.tint);
    if (std::any_of(selected.begin(), selected.end(),
            [&](const object_ref& ref) { return ref.object_id == item.obj->id(); }))
      dl->AddCircle(item.center, half + 3.0f, IM_COL32(255, 200, 60, 255), 0, 2.0f);
  }
  dl->PopClipRect();
}

/// @brief Selects the object whose component icon is under @p mouse (the
///        topmost one); @return `true` if an icon was hit.
bool try_select_viewport_icon_at(context& gs, scene& sc, key_t scene_name, const view_2d& view, ImVec2 mouse) {
  if (!gs.editor_manager)
    return false;
  const float radius = kViewportIconSize * 0.5f + 3.0f;
  auto items = collect_viewport_icons(gs, sc, view);
  for (auto it = items.rbegin(); it != items.rend(); ++it) {
    const float dx = mouse.x - it->center.x;
    const float dy = mouse.y - it->center.y;
    if (dx * dx + dy * dy > radius * radius || in_locked_layer(*it->obj))
      continue;
    click_select(gs, object_ref{scene_name, it->obj->id()});
    return true;
  }
  return false;
}

/// @brief Selects the object at @p screen_point (see `find_object_at_point()`)
///        through the same `editor_manager::select()` path the Hierarchy
///        window's own row click uses -- so `hierarchy_window`'s existing
///        `"on_editor_select_object"_key` subscription
///        (spec/09_editor/DESIGN.md's "Hierarchy window" section) picks up a
///        Viewport click exactly like it does a Hierarchy row click, with no
///        new subscription needed anywhere (see spec/09_editor/DESIGN.md's
///        "Event delivery is enqueue-only" section for the
///        enqueue-only-dispatch-elsewhere caveat this still inherits). A miss
///        (nothing under the cursor) is a no-op -- it does not clear the
///        current selection, since a plain click is also how the "Pan" tool
///        starts a drag (`draw_and_handle_gizmo()`) and an accidental deselect
///        mid-pan-attempt would be surprising.
void try_select_object_at(context& gs, scene& sc, key_t scene_name, const view_2d& base, vec2 screen_point) {
  if (!gs.editor_manager)
    return;
  // A locked layer's objects are not pickable: the click falls through to
  // whatever unlocked object is behind them.
  const std::optional<slice_cut> cut = make_slice_cut(gs, sc);
  // Nor is what the cull volume preview hides.
  const cull_volume_set volumes =
      gs.editor_manager->cull_preview() ? gather_cull_volumes(sc, /*settled=*/true) : cull_volume_set{};
  object* obj = find_object_at_point(
      gs, sc, base, screen_point, [](object& o) { return !in_locked_layer(o); }, nullptr, nullptr,
      cut ? &*cut : nullptr, &volumes);
  if (!obj)
    return;
  click_select(gs, object_ref{scene_name, obj->id()});
}

/// @brief The editor's active layer of scene @p scene_name
///        (`editor_manager::active_layer()`, spec/25_camera_parallax/DESIGN.md
///        section 3.3), or null without an editor or a layer.
layer* active_layer_of(context& gs, key_t scene_name) {
  if (!gs.editor_manager)
    return nullptr;
  auto key = gs.editor_manager->active_layer(gs, scene_name);
  return key ? resolve_layer(gs, scene_name, *key) : nullptr;
}

view_2d grid_view(context& gs, key_t scene_name, const view_2d& base) {
  layer* active = active_layer_of(gs, scene_name);
  return active ? layer_view(base, *active) : base;
}

// ── Tile tool (spec/30_tilemaps/DESIGN.md sections 4.5, 6.1) ────────────────

void handle_asset_drop(const wish::context& s, const view_2d& base, key_t scene_name) {
  if (!ImGui::BeginDragDropTarget())
    return;
  // Peek first so asset kinds that create nothing show no drop highlight.
  const auto& gs = static_cast<const context&>(s);
  const ImGuiPayload* peek = ImGui::GetDragDropPayload();
  std::optional<dropped_asset> asset;
  if (peek && peek->IsDataType("GenieAsset") && peek->Data)
    asset = parse_asset_payload({static_cast<const char*>(peek->Data), static_cast<size_t>(peek->DataSize)});
  if (asset && accepts_asset_drop(gs.project_dir, asset->asset_class) &&
      ImGui::AcceptDragDropPayload("GenieAsset")) {
    // Same in-process mutation of the wlock'd session as
    // draw_and_handle_gizmo() below.
    drop_asset_at(const_cast<context&>(gs), scene_name, *asset, base, to_vec(ImGui::GetMousePos()));
  }
  ImGui::EndDragDropTarget();
}

void zoom_view_at(wish::ui_element& node, const view_2d& base, float anchor_scale, float new_zoom, vec2 mouse) {
  const float new_layer_zoom = new_zoom * anchor_scale;
  node["camera_zoom"_key] = new_zoom;
  vec2_field_view camera_position_view(node["camera_position"_key]);
  if (base.pitch == view_pitch::side) {
    const vec2 screen_rel = mouse - base.origin - base.size * 0.5f;
    const float k = 1.0f / (base.zoom * anchor_scale) - 1.0f / new_layer_zoom;
    camera_position_view = base.camera + base.unturn_vector({screen_rel.x * k, 0.0f});
    node["camera_height"_key] = -base.lift - screen_rel.y * k;
    return;
  }
  // Ground positions move with the camera, so the difference is the shift
  // that keeps the point under the cursor (with perspective too).
  const view_2d anchor = base.for_scale(anchor_scale);
  view_2d zoomed = anchor;
  zoomed.zoom = new_layer_zoom;
  camera_position_view = base.camera + (anchor.to_world(mouse) - zoomed.to_world(mouse));
}

void pan_view(wish::ui_element& node, const view_2d& base, float anchor_scale, vec2 mouse, vec2 moved) {
  vec2_field_view camera_position_view(node["camera_position"_key]);
  if (base.pitch == view_pitch::side) {
    const float zoom = base.zoom * anchor_scale;
    node["camera_height"_key] = -base.lift + moved.y / zoom;
    camera_position_view = base.camera - base.unturn_vector({moved.x / zoom, 0.0f});
    return;
  }
  const view_2d anchor = base.for_scale(anchor_scale);
  camera_position_view = base.camera - (anchor.to_world(mouse) - anchor.to_world(mouse - moved));
}

/// @brief Draws the current tool's gizmo for the current selection (if any)
///        and drives its click-and-drag interaction, plus the "Pan" tool's
///        click-and-drag camera control and viewport click-to-select --
///        called once per `Viewport` render, right after its
///        `ImageWithBg()` composite so `ImGui::IsItemHovered()`/
///        `GetItemRectMin()` refer to that image. See
///        `spec/09_editor/DESIGN.md` for the full design.
/// @param sc          The rendered scene, for click-to-select's object
///                     lookup (the same one the caller already resolved).
/// @param base        The Viewport's on-screen base view (`on_item()`).
/// @param scene_name  @p sc's own lookup key, forwarded so a click-selected
///                     object's `object_ref` doesn't need to re-resolve it.
///
/// Pan and wheel zoom are anchored to the editor's active layer
/// (spec/25_camera_parallax/DESIGN.md section 5): its content stays under the
/// cursor. The gizmo uses the selected object's own layer view.
/// @brief The Scene view's right-click menu: create an object under the
///        selection (else in the active layer). A right drag still zooms.
void viewport_create_menu(context& gs, key_t scene_name) {
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
      ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
    const ImVec2 drag = ImGui::GetMouseDragDelta(ImGuiMouseButton_Right); // zero below the drag threshold
    if (drag.x == 0.0f && drag.y == 0.0f)
      ImGui::OpenPopup("##viewport_create");
  }
  if (!ImGui::BeginPopup("##viewport_create"))
    return;
  ImGui::TextDisabled("Create");
  ImGui::Separator();
  for (const auto& [category, choices] : object_create_choices(gs.project_dir, gs.resource_dir))
    if (ImGui::BeginMenu(category.c_str())) {
      for (const create_choice& choice : choices) {
        ImGui::PushID(&choice);
        if (ImGui::MenuItem(choice.label.c_str()))
          create_under_selection(gs, scene_name, choice.tmpl);
        ImGui::PopID();
      }
      ImGui::EndMenu();
    }
  ImGui::EndPopup();
}

void draw_and_handle_gizmo(
    const wish::ui_element& node, const wish::context& s, const view_2d& base, scene& sc, key_t scene_name) {
  const auto& gs = static_cast<const context&>(s);
  if (!gs.editor_manager)
    return;
  // render_viewport() is handed a `const wish::context&` by render_fn's
  // uniform signature, but the underlying session object is the very same
  // one the render loop already holds wlock'd for the whole render pass
  // (spec/09_editor/DESIGN.md) -- mutating it here (editor_manager::execute(),
  // resolve_object()) is exactly as safe as this file's existing
  // `const_cast<ui_element&>(node)[...] = ...` field writes (see
  // DragFloat's identical pattern in wish's own imgui_ui_renderer.cpp).
  auto& mut_gs = const_cast<context&>(gs);

  gizmo_drag_state& state = gizmo_state_for(node);
  if (!state.grid_hovered)
    viewport_create_menu(mut_gs, scene_name);

  transform_tool tool = gs.editor_manager->current_tool();
  auto selection = gs.editor_manager->current_selection();
  const float camera_zoom = base.zoom;
  // Scale of the active layer: pan/zoom keep its content under the cursor
  // (1 for a screen-space layer, which cannot be panned).
  layer* active = active_layer_of(mut_gs, scene_name);
  const float anchor_scale = active ? active->parallax_scale() : 1.0f;

  // 0. Mouse-wheel zoom, any tool: keeps the active layer's point under the
  //    cursor fixed (zooms toward the pointer), clamped like the drag zoom.
  if (state.handle == gizmo_handle::none && !state.grid_hovered && ImGui::IsItemHovered() &&
      ImGui::GetIO().MouseWheel != 0.0f) {
    const float wheel = ImGui::GetIO().MouseWheel;
    const float new_zoom = std::clamp(camera_zoom * std::pow(1.15f, wheel), kMinCameraZoom, kMaxCameraZoom);
    const vec2 mouse = to_vec(ImGui::GetMousePos());
    const view_2d anchor = base.for_scale(anchor_scale);
    zoom_view_at(const_cast<wish::ui_element&>(node), base, anchor_scale, new_zoom, mouse);
  }

  // 1. Continue or end whatever drag (if any) is already in progress. This
  //    runs before hit-testing a *new* interaction so a drag started last
  //    frame keeps tracking the mouse even if it has since left the
  //    viewport's bounds (ImGui::IsItemHovered() would go false) -- the
  //    same "capture until release" feel every real click-drag UI has.
  if (state.handle == gizmo_handle::camera_pan) {
    ImGuiIO& io = ImGui::GetIO();
    pan_view(const_cast<wish::ui_element&>(node), base, anchor_scale, to_vec(io.MousePos), to_vec(io.MouseDelta));
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
      state.handle = gizmo_handle::none;
    return;
  }
  if (state.handle == gizmo_handle::camera_zoom) {
    ImGuiIO& io = ImGui::GetIO();
    float factor = std::exp(-io.MouseDelta.y * kCameraZoomDragSpeed);
    float new_zoom = std::clamp(camera_zoom * factor, kMinCameraZoom, kMaxCameraZoom);
    const_cast<wish::ui_element&>(node)["camera_zoom"_key] = new_zoom;
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Right))
      state.handle = gizmo_handle::none;
    return;
  }
  if (state.handle == gizmo_handle::rect_edit) {
    update_rect_drag(state, mut_gs, base);
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
      commit_rect_drag(state, mut_gs);
  } else if (state.handle == gizmo_handle::light_edit) {
    update_light_drag(state, mut_gs, base);
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
      commit_light_drag(state, mut_gs);
  } else if (state.handle == gizmo_handle::cull_volume_edit) {
    update_cull_volume_drag(state, mut_gs);
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
      commit_cull_volume_drag(state, mut_gs);
  } else if (state.handle == gizmo_handle::shape_edit) {
    update_shape_drag(state, mut_gs, base);
    if (state.handle == gizmo_handle::shape_edit && ImGui::IsMouseReleased(ImGuiMouseButton_Left))
      commit_shape_drag(state, mut_gs);
  } else if (state.handle == gizmo_handle::particle_edit) {
    update_particle_drag(state, mut_gs, base);
    if (state.handle == gizmo_handle::particle_edit && ImGui::IsMouseReleased(ImGuiMouseButton_Left))
      commit_particle_drag(state, mut_gs, base);
  } else if (state.handle != gizmo_handle::none) {
    update_gizmo_drag(state, mut_gs, base);
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
      commit_gizmo_drag(state, mut_gs);
    // Fall through to redraw below at the position/rotation/scale just
    // applied above -- no one-frame lag between dragging and redrawing.
  }

  // 2. Draw the gizmo for the current tool/selection, if any.
  std::optional<shown_gizmo> gizmo;

  std::vector<std::pair<object_ref, object*>> targets;
  bool orbit = false;
  if (tool != transform_tool::none && tool != transform_tool::bone && tool != transform_tool::rect && selection)
    targets = transform_targets(mut_gs);
  if (tool == transform_tool::rect && selection) {
    ui_rect_component* rc = nullptr;
    if (object* obj = rect_tool_target(mut_gs, &rc))
      draw_rect_tool(ImGui::GetWindowDrawList(), object_view(base, *obj), *obj, *rc,
          state.handle == gizmo_handle::rect_edit ? state.rect_part : ui::rect_handle::none);
  }
  {
    light_component* light = nullptr;
    if (object* obj = light_gizmo_target(mut_gs, &light)) {
      const view_2d light_view = light_gizmo_view(base, *obj, *light);
      const light_part active = state.handle == gizmo_handle::light_edit ? state.light_handle : light_part::none;
      // Clipped to the Viewport image so the gizmo never spills over the
      // toolbars around it.
      ImDrawList* dl = ImGui::GetWindowDrawList();
      dl->PushClipRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), true);
      if (light->light_type() == "Directional"_key)
        draw_sun_gizmo(dl, light_view, sun_shape_of(light_view, *obj, *light), active);
      else
        draw_spot_gizmo(dl, light_view, spot_shape_of(light_view, *obj, *light), active);
      dl->PopClipRect();
    }
  }
  {
    cull_volume_component* volume = nullptr;
    if (object* obj = cull_volume_gizmo_target(mut_gs, &volume)) {
      ImDrawList* dl = ImGui::GetWindowDrawList();
      dl->PushClipRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), true);
      draw_cull_volume_gizmo(dl, base, sc, *obj, *volume,
          state.handle == gizmo_handle::cull_volume_edit ? state.box_part : box_face::none);
      dl->PopClipRect();
    }
  }
  if (selection) {
    if (object* obj = resolve_object(mut_gs, *selection)) {
      auto* viewer = dynamic_cast<vision_component*>(obj->find_component("VisionComponent"_key));
      if (viewer && viewer->enabled()) {
        sc.for_each_component<vision_component>("VisionComponent"_key, [&](layer& lyr, object& o, vision_component&) {
          if (&o != obj)
            return;
          ImDrawList* dl = ImGui::GetWindowDrawList();
          dl->PushClipRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), true);
          draw_viewer_gizmo(dl, object_view(base, *obj), lyr, *obj, *viewer);
          dl->PopClipRect();
        });
      }
    }
  }
  std::vector<bone_joint> bones;
  if (tool == transform_tool::bone && selection) {
    bones = collect_bones(mut_gs, *selection, base);
    draw_bones(ImGui::GetWindowDrawList(), bones, resolve_object(mut_gs, *selection));
  }
  {
    if (!targets.empty()) {
      // The gizmo sits on the primary object, or on the center of the
      // selection; with several objects, the pivot mode decides how rotate
      // and scale treat their positions.
      object* obj = targets.front().second;
      const pivot_mode mode = gs.editor_manager->current_pivot_mode();
      const bool side = object_view(base, *obj).pitch == view_pitch::side;
      transform2d world = obj->world_transform();
      vec2 pivot_world = world.apply({0.0f, 0.0f});
      vec2 axis_x = safe_normalized(world.apply_vector({1.0f, 0.0f}), {1.0f, 0.0f});
      vec2 axis_y = safe_normalized(world.apply_vector({0.0f, 1.0f}), {0.0f, 1.0f});
      if (targets.size() > 1) {
        // From the side, turning a group would move objects in depth.
        orbit = mode != pivot_mode::individual && !side;
        if (mode == pivot_mode::center) {
          vec2 lo = pivot_world, hi = pivot_world;
          for (const auto& target : targets) {
            const vec2 p = target.second->world_transform().apply({0.0f, 0.0f});
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
          }
          // Mid-drag the gizmo stays where the drag began (plus a move's
          // delta, which shifts the center itself).
          pivot_world = (lo + hi) * 0.5f;
          if (state.handle == gizmo_handle::rotate || state.handle == gizmo_handle::scale_x ||
              state.handle == gizmo_handle::scale_y || state.handle == gizmo_handle::scale_free)
            pivot_world = state.pivot_world;
        }
      }
      if (gs.editor_manager->current_gizmo_space() == gizmo_space::world) {
        axis_x = {1.0f, 0.0f};
        axis_y = {0.0f, 1.0f};
      }
      // Rotation and scale act on what is drawn: on a billboard in its own
      // plane, which faces the viewer, else (and to move a group's objects
      // about its pivot) on the ground.
      const bool moves = tool == transform_tool::move;
      const bool standing = side || (!moves && !orbit && drawn_upright(*obj));
      gizmo = shown_gizmo{make_gizmo_frame(base, *obj, pivot_world, standing),
          make_gizmo_frame(base, *obj, pivot_world, true), pivot_world, {}};
      const float arm = kGizmoArmLength / gizmo->plane.view.zoom;
      if (moves)
        gizmo->axes = move_axes(gizmo->plane, gizmo->standing, pivot_world, axis_x, axis_y);
      else if (tool == transform_tool::scale)
        gizmo->axes = {
            {gizmo_handle::scale_x, axis_x, gizmo->plane.screen(pivot_world + axis_x * arm), kGizmoAxisXColor},
            {gizmo_handle::scale_y, axis_y, gizmo->plane.screen(pivot_world + axis_y * arm), kGizmoAxisYColor}};

      ImDrawList* dl = ImGui::GetWindowDrawList();
      dl->PushClipRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), true);
      if (tool == transform_tool::rotate)
        draw_rotate_gizmo(dl, gizmo->plane, pivot_world, axis_x, state.handle == gizmo_handle::rotate);
      else
        draw_move_or_scale_gizmo(dl, tool, gizmo->plane.screen(pivot_world), gizmo->axes, state.handle);
      dl->PopClipRect();
    }
  }

  // Shapes come after the transform gizmo, which wins where they overlap.
  std::optional<vec2> gizmo_at;
  if (gizmo)
    gizmo_at = to_vec(gizmo->plane.screen(gizmo->pivot));
  if (selection) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), true);
    draw_particle_gizmos(dl, mut_gs, state, base);
    draw_shape_gizmos(dl, mut_gs, state, base, gizmo_at);
    dl->PopClipRect();
  }

  // 3. Try to start a new interaction this frame -- only once nothing else
  //    is being dragged, and only while hovering the viewport image itself
  //    (see IsItemHovered()'s doc comment on why step 1 above doesn't need
  //    this same check for an *ongoing* drag).
  if (state.handle == gizmo_handle::none && !state.grid_hovered && ImGui::IsItemHovered()) {
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && tile_tool_owns_clicks(mut_gs)) {
      // The tile tool paints instead (draw_and_handle_tile_tool()).
    } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
        try_begin_light_drag(state, mut_gs, base, ImGui::GetMousePos())) {
      // Grabbed a handle of the selected light's gizmo; no click-to-select.
    } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
        try_begin_cull_volume_drag(state, mut_gs, base, ImGui::GetMousePos())) {
      // Grabbed a face of the selected cull volume; no click-to-select.
    } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && tool == transform_tool::rect &&
        try_begin_rect_drag(state, mut_gs, base, ImGui::GetMousePos())) {
      // Grabbed the selected UI element's rect; no click-to-select.
    } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
      if (gizmo) {
        try_begin_gizmo_drag(state, tool, targets, orbit, base, *gizmo, ImGui::GetMousePos(),
            gs.editor_manager->current_gizmo_space() == gizmo_space::world);
      }
      // A handle, or another outline, of the selected object's shapes.
      const ImVec2 mouse = ImGui::GetMousePos();
      if (state.handle == gizmo_handle::none && tool != transform_tool::bone && tool != transform_tool::rect &&
          (try_begin_shape_drag(state, mut_gs, base, gizmo_at, mouse) ||
              try_begin_particle_drag(state, mut_gs, base, mouse) || try_activate_shape(mut_gs, base, mouse)))
        return;
      // Click-to-select: whenever the click didn't grab a gizmo handle --
      // either because there was no gizmo to grab (no selection, or the
      // "Pan" tool), or because it missed every handle -- try selecting
      // whatever object is under the cursor instead. Runs regardless of
      // which tool is active, matching Unity's own "click a different
      // object while a transform tool is active re-selects it" behavior.
      // A component icon (light, audio source...) wins over what is drawn
      // under it: it is small and exists to be clicked.
      if (const bone_joint* joint = hit_bone(bones, ImGui::GetMousePos())) {
        mut_gs.editor_manager->select(object_ref{scene_name, joint->obj->id()});
        begin_bone_drag(state, mut_gs, scene_name, *joint, base);
      } else if (state.handle == gizmo_handle::none &&
          !try_select_viewport_icon_at(mut_gs, sc, scene_name, base, ImGui::GetMousePos()))
        try_select_object_at(mut_gs, sc, scene_name, base, to_vec(ImGui::GetMousePos()));
      if (tool == transform_tool::none) {
        // "Pan" tool (spec/09_editor/DESIGN.md's "Camera pan/zoom" section):
        // click-drag with no transform tool selected moves/scales the camera
        // instead of any object. Still armed after a click-to-select above -- a
        // plain click (no subsequent movement) only selects, since a zero-delta
        // "drag" never actually moves the camera.
        state.handle = gizmo_handle::camera_pan;
      }
    } else if (tool == transform_tool::none && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
      state.handle = gizmo_handle::camera_zoom;
    }
  }
}

// ── Curve editor (Inspector's ParticleCurve-tagged field widget, milestone

} // namespace bdg::genie::viewport

#endif // GENIE_PLAYER_ONLY

#endif // WISH_IMGUI_ENABLED
