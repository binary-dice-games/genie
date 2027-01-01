// MIT License © 2026 Binary Dice Games
/**
 * @file shape_gizmos.cpp
 * @brief Draws and drags the shapes of the selected object
 *        (spec/74_shapes/DESIGN.md section 5.1). The geometry is in
 *        `shape_gizmo.hpp`.
 */
#include "src/imgui/viewport_editor.hpp"

#include "src/editor/editor_icons.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/scene_path.hpp"
#include "src/editor/shape_commands.hpp"
#include "src/imgui/physics_plane_view.hpp"
#include "src/imgui/shape_gizmo.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/shape_fields.hpp"
#include "src/server/genie_context.hpp"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

#ifdef WISH_IMGUI_ENABLED
#ifndef GENIE_PLAYER_ONLY

namespace bdg::genie::viewport {

namespace {

constexpr float kHandleHitRadius = 9.0f;
constexpr float kHandleSize = 5.0f;
constexpr float kSectionHandleSize = 3.5f;
constexpr float kOutlineHitDistance = 6.0f;
/// Handles of a tiny box or circle stay this far from its centre (pixels).
constexpr float kMinExtent = 26.0f;
/// A section this short (pixels) has no handle of its own.
constexpr float kMinSection = 36.0f;
/// Within this distance the transform gizmo covers the centre handle.
constexpr float kHiddenCentre = 16.0f;
constexpr float kArrowSpacing = 60.0f;
constexpr ImU32 kCrossingColor = IM_COL32(255, 60, 60, 255);

/// @brief One shape of the selected object, and where it is on screen.
struct shown_shape {
  key_t klass{};
  shaped_component* comp = nullptr;
  const ShapeFields* fields = nullptr;
  physics_plane_view view;
  transform2d to_plane{};
  float across = 0.0f;

  vec2 screen(vec2 local) const {
    return to_vec(view.at(to_plane.apply(local), across));
  }
  ImU32 color() const {
    const std::uint32_t rgb = fields->options().color;
    return IM_COL32((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255, 255);
  }
  std::vector<vec2> outline() const {
    std::vector<vec2> out = comp->shape().outline();
    for (vec2& p : out)
      p = screen(p);
    return out;
  }
};

/// @brief The shapes the gizmo shows, the active one last; none while
///        playing, on a locked layer or when their icons are hidden.
std::vector<shown_shape> shown_shapes(context& gs, const view_2d& base) {
  std::vector<shown_shape> out;
  if (!gs.editor_manager || gs.editor_manager->current_play_state(gs) == editor_manager::play_state::playing)
    return out;
  const auto selection = gs.editor_manager->current_selection();
  object* obj = selection ? resolve_object(gs, *selection) : nullptr;
  const layer* lyr = obj && !in_locked_layer(*obj) ? owning_layer_of(*obj) : nullptr;
  auto* comps = lyr ? obj->findField<dynamic_ptr>("components"_key) : nullptr;
  if (!comps || !*comps)
    return out;
  (*comps)->forEachChild<component>([&](key_t klass, component& c) {
    auto* comp = dynamic_cast<shaped_component*>(&c);
    const ShapeFields* fields = comp ? shape_fields_of(klass) : nullptr;
    if (!fields || comp->shape().kind() == shape_kind::none)
      return;
    const dynamic_ptr proto = find_class_prototype("genie"_key, klass);
    const auto* icon = (*proto)[dynamic::CLASS].findAttribute<ViewportIcon>();
    if (icon && !gs.editor_manager->gizmo_category_visible(icon->category()))
      return;
    shown_shape s{
        klass,
        comp,
        fields,
        physics_plane_view{base, *lyr, comp->shape_upright()},
        comp->shape_transform(),
        comp->shape_across()};
    if (s.view.vertical != comp->shape_upright()) { // a flat layer shows x and y
      s.to_plane = plane_transform(*obj, s.view.vertical);
      s.across = height_of(*obj);
    }
    out.push_back(std::move(s));
  });
  if (out.empty())
    return out;
  std::sort(out.begin(), out.end(), [](const shown_shape& a, const shown_shape& b) { return a.klass.id < b.klass.id; });
  const key_t wanted = gs.editor_manager->active_shape();
  const auto active = std::find_if(out.begin(), out.end(), [&](const auto& s) { return s.klass.id == wanted.id; });
  if (active != out.end())
    std::rotate(active, active + 1, out.end());
  return out;
}

/// @brief The handles of @p s that have room on screen.
/// @param gizmo  Where the transform gizmo is, if one shows.
std::vector<shape_handle> visible_handles(const shown_shape& s, std::optional<vec2> gizmo) {
  const shape2d& shape = s.comp->shape();
  const vec2 centre = shape.params().offset, o = s.screen(centre);
  const auto extent = [&](vec2 axis) {
    const float pixels = (s.screen(centre + axis) - o).length();
    return pixels > 1e-3f ? kMinExtent / pixels : 0.0f; // edge on: as it is
  };
  auto handles = shape_handles(shape, {extent({1.0f, 0.0f}), extent({0.0f, 1.0f})}, s.comp->shape_starts_at_object());
  std::erase_if(handles, [&](const shape_handle& h) {
    if (h.part == shape_part::centre)
      return gizmo && (s.screen(h.at) - *gizmo).length() < kHiddenCentre;
    if (h.part != shape_part::section)
      return false;
    const auto& points = shape.params().points;
    const vec2 a = s.screen(points[static_cast<size_t>(h.index)]);
    return (s.screen(points[(static_cast<size_t>(h.index) + 1) % points.size()]) - a).length() < kMinSection;
  });
  return handles;
}

void draw_outline(ImDrawList* dl, const shown_shape& s, bool active) {
  const shape2d& shape = s.comp->shape();
  const ImU32 opaque = shape.crosses_itself() ? kCrossingColor : s.color();
  const ImU32 color = active ? opaque : (opaque & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, 140);
  const std::vector<vec2> outline = s.outline();
  if (outline.size() == 1 || shape.length() <= 0.0f) {
    const ImVec2 c = to_im(outline.empty() ? s.screen({}) : outline[0]);
    dl->AddLine({c.x - 7.0f, c.y}, {c.x + 7.0f, c.y}, color, 2.0f);
    dl->AddLine({c.x, c.y - 7.0f}, {c.x, c.y + 7.0f}, color, 2.0f);
    return;
  }
  // Separate lines: seen edge on, a polyline folds back over itself.
  const size_t sides = shape.closed() ? outline.size() : outline.size() - 1;
  for (size_t i = 0; i < sides; ++i)
    dl->AddLine(to_im(outline[i]), to_im(outline[(i + 1) % outline.size()]), color, active ? 2.0f : 1.5f);
  if (shape.has_area() && !s.comp->shape_starts_at_object())
    return;
  // Which way a path goes.
  float since = kArrowSpacing * 0.5f;
  for (size_t i = 0; i < sides; ++i) {
    const vec2 a = outline[i], b = outline[(i + 1) % outline.size()];
    const float length = (b - a).length();
    const vec2 dir = length > 0.0f ? (b - a) * (1.0f / length) : vec2{};
    const vec2 side{-dir.y, dir.x};
    for (float d = kArrowSpacing - since; d < length; d += kArrowSpacing) {
      const vec2 tip = a + dir * d;
      dl->AddTriangleFilled(
          to_im(tip), to_im(tip - dir * 9.0f + side * 4.5f), to_im(tip - dir * 9.0f - side * 4.5f), color);
    }
    since = std::fmod(since + length, kArrowSpacing);
  }
}

float distance_to(const std::vector<vec2>& outline, bool closed, vec2 mouse) {
  float best = outline.size() == 1 ? (outline[0] - mouse).length() : 1e9f;
  for (size_t i = 0; i + (closed ? 0 : 1) < outline.size(); ++i)
    best = std::min(best, std::sqrt(segment_distance2(mouse, outline[i], outline[(i + 1) % outline.size()])));
  return best;
}

shaped_component* dragged_shape(context& gs, const gizmo_drag_state& state) {
  object* obj = resolve_object(gs, state.target);
  return obj ? dynamic_cast<shaped_component*>(obj->find_component(state.shape_class)) : nullptr;
}

} // namespace

void draw_shape_gizmos(
    ImDrawList* dl,
    context& gs,
    const gizmo_drag_state& state,
    const view_2d& base,
    std::optional<vec2> gizmo) {
  const auto shapes = shown_shapes(gs, base);
  if (shapes.empty())
    return;
  for (const shown_shape& s : shapes)
    draw_outline(dl, s, &s == &shapes.back());
  const shown_shape& active = shapes.back();
  const bool dragging = state.handle == gizmo_handle::shape_edit;
  for (const shape_handle& h : visible_handles(active, gizmo)) {
    const ImVec2 at = to_im(active.screen(h.at));
    const bool held = dragging && h.same(state.shape_grab);
    const ImU32 fill = held ? kGizmoActiveColor : IM_COL32(255, 255, 255, 255);
    if (h.part == shape_part::section) {
      dl->AddCircleFilled(at, kSectionHandleSize, held ? kGizmoActiveColor : active.color());
      dl->AddCircle(at, kSectionHandleSize, IM_COL32(20, 22, 28, 255), 0, 1.0f);
      continue;
    }
    dl->AddCircleFilled(at, kHandleSize, fill);
    dl->AddCircle(at, kHandleSize, active.color(), 0, 2.0f);
  }
}

bool try_begin_shape_drag(
    gizmo_drag_state& state,
    context& gs,
    const view_2d& base,
    std::optional<vec2> gizmo,
    ImVec2 mouse_at) {
  const auto shapes = shown_shapes(gs, base);
  if (shapes.empty())
    return false;
  const vec2 mouse = to_vec(mouse_at);
  const shown_shape& active = shapes.back();
  std::optional<shape_handle> picked;
  float nearest = kHandleHitRadius;
  for (const shape_handle& h : visible_handles(active, gizmo)) {
    const float d = (active.screen(h.at) - mouse).length();
    if (d < nearest) {
      nearest = d;
      picked = h;
    }
  }
  if (!picked)
    return false;
  const object_ref target = *gs.editor_manager->current_selection();
  const shape_params& start = active.comp->shape().params();
  if (ImGui::GetIO().KeyAlt && picked->part == shape_part::point) {
    if (const auto fewer = without_point(start, picked->index))
      edit_shape(gs, target, active.klass, start, *fewer, "Remove shape point");
    return true;
  }
  state.handle = gizmo_handle::shape_edit;
  state.target = target;
  state.shape_class = active.klass;
  state.shape_grab = *picked;
  state.shape_start = start;
  state.shape_mouse_offset = active.screen(picked->at) - mouse;
  state.start_mouse_screen = mouse;
  state.dragged = false;
  return true;
}

bool try_activate_shape(context& gs, const view_2d& base, ImVec2 mouse) {
  const auto shapes = shown_shapes(gs, base);
  const shown_shape* hit = nullptr;
  float nearest = kOutlineHitDistance;
  for (size_t i = 0; i + 1 < shapes.size(); ++i) { // the last one is active
    const float d = distance_to(shapes[i].outline(), shapes[i].comp->shape().closed(), to_vec(mouse));
    if (d < nearest) {
      nearest = d;
      hit = &shapes[i];
    }
  }
  if (hit)
    gs.editor_manager->set_active_shape(hit->klass);
  return hit != nullptr;
}

void update_shape_drag(gizmo_drag_state& state, context& gs, const view_2d& base) {
  shaped_component* comp = dragged_shape(gs, state);
  if (!comp) {
    state.handle = gizmo_handle::none;
    return;
  }
  if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) { // never mind
    write_shape(*comp, state.shape_start);
    state.handle = gizmo_handle::none;
    return;
  }
  const vec2 mouse = to_vec(ImGui::GetMousePos());
  // What was only clicked neither snaps nor adds a point.
  state.dragged = state.dragged || mouse.x != state.start_mouse_screen.x || mouse.y != state.start_mouse_screen.y;
  if (!state.dragged)
    return;
  const auto shapes = shown_shapes(gs, base);
  const auto it = std::find_if(
      shapes.begin(), shapes.end(), [&](const shown_shape& s) { return s.klass.id == state.shape_class.id; });
  if (it == shapes.end())
    return;
  const shape_handle& grab = state.shape_grab;
  const vec2 under =
      point_drawn_at([&](vec2 local) { return it->screen(local); }, grab.at, mouse + state.shape_mouse_offset);
  vec2 to = grab.on + (under - grab.at);
  const ImGuiIO& io = ImGui::GetIO();
  const bool snap = io.KeyCtrl || gs.editor_manager->snap_to_grid();
  const object* obj = resolve_object(gs, state.target);
  const float cell = grid_cell_of(*const_cast<object*>(obj));
  if (snap && grab.part != shape_part::radius &&
      std::abs(it->to_plane.m00 * it->to_plane.m11 - it->to_plane.m01 * it->to_plane.m10) > 1e-9f) {
    // Edges and centres of cells.
    const float step = cell * 0.5f;
    const vec2 p = it->to_plane.apply(to);
    to = it->to_plane.inverse().apply({std::round(p.x / step) * step, std::round(p.y / step) * step});
  }
  shape_params now = drag_shape(state.shape_start, grab, to, io.KeyAlt);
  if (snap && grab.part == shape_part::radius)
    now.radius = std::round(now.radius / (cell * 0.25f)) * (cell * 0.25f);
  write_shape(*comp, now);
}

void commit_shape_drag(gizmo_drag_state& state, context& gs) {
  state.handle = gizmo_handle::none;
  shaped_component* comp = dragged_shape(gs, state);
  if (!comp || !state.dragged)
    return;
  const shape_params now = comp->shape().params();
  edit_shape(
      gs,
      state.target,
      state.shape_class,
      state.shape_start,
      now,
      state.shape_grab.part == shape_part::section ? "Add shape point" : "Edit shape");
}

} // namespace bdg::genie::viewport

#endif // GENIE_PLAYER_ONLY
#endif // WISH_IMGUI_ENABLED
