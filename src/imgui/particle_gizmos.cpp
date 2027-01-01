// MIT License © 2026 Binary Dice Games
/**
 * @file particle_gizmos.cpp
 * @brief What the Scene view adds to the shapes of the particle components
 *        (spec/73_particle_shapes/DESIGN.md section 3): where an emitter's
 *        particles fly, where wind blows and how far an attractor reaches,
 *        with a handle each.
 */
#include "src/imgui/viewport_editor.hpp"

#include "src/editor/editor_command.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/scene_path.hpp"
#include "src/imgui/physics_plane_view.hpp"
#include "src/imgui/shape_gizmo.hpp"
#include "src/math/polygon.hpp"
#include "src/particle/particle_attractor_component.hpp"
#include "src/particle/particle_emitter_component.hpp"
#include "src/particle/particle_force_field_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/shape_fields.hpp"
#include "src/server/genie_context.hpp"

#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#ifdef WISH_IMGUI_ENABLED
#ifndef GENIE_PLAYER_ONLY

namespace bdg::genie::viewport {

namespace {

constexpr float kPi = 3.14159265358979323846f;
/// On screen, whatever the zoom; past the arms of the move gizmo.
constexpr float kArrowLength = 84.0f;
constexpr float kShortArrow = 26.0f;
constexpr int kOutwardArrows = 12;
constexpr float kKnobSize = 5.0f;
constexpr float kKnobHitRadius = 9.0f;
constexpr float kSnapDegrees = 15.0f;
/// How much closer than asked an offset outline may come before it is cut.
constexpr float kOffsetSlack = 0.985f;

using lines = std::vector<std::pair<vec2, vec2>>;

vec2 turned(vec2 v, float radians) {
  const float c = std::cos(radians), s = std::sin(radians);
  return {v.x * c - v.y * s, v.x * s + v.y * c};
}

vec2 unit(vec2 v, vec2 otherwise) {
  const float length = v.length();
  return length > 1e-6f ? v * (1.0f / length) : otherwise;
}

/// @brief One handle, what it turns or measures from, and its drawing. All
///        in the plane the component's shape is in.
struct particle_knob {
  key_t klass{};
  key_t field{}; ///< What the handle changes.
  const shaped_component* comp = nullptr;
  physics_plane_view view;
  float across = 0.0f;
  transform2d to_plane{};
  vec2 from; ///< Turned around, or measured from.
  vec2 axis; ///< The direction a spread is centred on.
  vec2 at;
  std::vector<std::pair<vec2, vec2>> arrows;
  lines thin; ///< The arms of a spread, or a limit.
  ImU32 color = 0;

  vec2 screen(vec2 p) const { return to_vec(view.at(p, across)); }
};

/// @brief The parts of the curves at distance @p d of the outline @p path
///        that are not nearer to another part of it.
lines around(const std::vector<vec2>& path, bool closed, float d, bool inner_only, const shape2d* inside,
    const transform2d& back) {
  lines out;
  const size_t sides = closed ? path.size() : path.size() - 1;
  const auto clear = [&](vec2 p) {
    if (inside && inside->contains(back.apply(p)) != inner_only)
      return false;
    float nearest = (path[0] - p).length();
    for (size_t i = 0; i < sides; ++i)
      nearest = std::min(nearest, (closest_point_on_segment(p, path[i], path[(i + 1) % path.size()]) - p).length());
    return nearest >= d * kOffsetSlack;
  };
  const auto line = [&](vec2 a, vec2 b) {
    if (clear(a) && clear(b))
      out.emplace_back(a, b);
  };
  for (size_t i = 0; i < sides; ++i) {
    const vec2 a = path[i], b = path[(i + 1) % path.size()];
    const vec2 along = unit(b - a, {1.0f, 0.0f}), side{-along.y, along.x};
    constexpr int kParts = 6; // cut where another side comes near
    for (int k = 0; k < kParts; ++k)
      for (const float s : {d, -d})
        line(a + (b - a) * (float(k) / kParts) + side * s, a + (b - a) * (float(k + 1) / kParts) + side * s);
  }
  constexpr int kArc = 24;
  for (const vec2 corner : path)
    for (int k = 0; k < kArc; ++k)
      line(corner + turned({d, 0.0f}, 2.0f * kPi * float(k) / kArc),
          corner + turned({d, 0.0f}, 2.0f * kPi * float(k + 1) / kArc));
  return out;
}

void describe_emitter(particle_knob& k, const particle_emitter_component& emitter, float pixel) {
  k.field = "initial_direction_spread_degrees"_key;
  const shape2d& shape = emitter.shape();
  k.from = k.to_plane.apply(shape.params().offset);
  k.axis = unit(k.to_plane.apply_vector({1.0f, 0.0f}), {1.0f, 0.0f});
  if (emitter.outward() && shape.length() > 0.0f)
    for (int i = 0; i < kOutwardArrows; ++i) {
      const outline_point p = shape.sample_edge(float(i) / kOutwardArrows);
      const vec2 on = k.to_plane.apply(p.point), t = k.to_plane.apply_vector(p.direction);
      const vec2 n = k.to_plane.apply_vector(p.normal);
      vec2 out = unit({-t.y, t.x}, k.axis);
      if (out.dot(n) < 0.0f)
        out = out * -1.0f;
      if (i == 0) {
        k.from = on;
        k.axis = out;
      }
      k.arrows.emplace_back(on, on + out * (kShortArrow * pixel));
    }
  const float length = kArrowLength * pixel;
  const float half = std::clamp(emitter.initial_direction_spread_degrees(), 0.0f, 360.0f) * 0.5f * kPi / 180.0f;
  if (k.arrows.empty())
    k.arrows.emplace_back(k.from, k.from + k.axis * length);
  k.at = k.from + turned(k.axis, half) * length;
  k.thin.emplace_back(k.from, k.at);
  k.thin.emplace_back(k.from, k.from + turned(k.axis, -half) * length);
  constexpr int kArc = 16;
  for (int i = 0; i < kArc && half > 0.0f; ++i)
    k.thin.emplace_back(k.from + turned(k.axis, -half + 2.0f * half * float(i) / kArc) * length,
        k.from + turned(k.axis, -half + 2.0f * half * float(i + 1) / kArc) * length);
}

void describe_wind(particle_knob& k, const particle_force_field_component& wind, float pixel) {
  k.field = "direction"_key;
  const shape2d& shape = wind.shape();
  const rect box = shape.bounds();
  if (shape.kind() != shape_kind::none)
    k.from = k.to_plane.apply({(box.min.x + box.max.x) * 0.5f, (box.min.y + box.max.y) * 0.5f});
  else
    k.from = k.to_plane.apply({0.0f, 0.0f});
  vec2 way = wind.direction();
  if (wind.local_direction())
    way = k.to_plane.apply_vector(way);
  k.at = k.from + unit(way, {1.0f, 0.0f}) * (kArrowLength * pixel);
  k.arrows.emplace_back(k.from, k.at);
  // Full strength starts here. In the shape's space, as the falloff is.
  if (shape.kind() != shape_kind::none && wind.falloff() > 0.0f) {
    k.thin = around(shape.outline(), true, wind.falloff(), true, &shape, {});
    for (auto& [a, b] : k.thin) {
      a = k.to_plane.apply(a);
      b = k.to_plane.apply(b);
    }
  }
}

bool describe_attractor(particle_knob& k, const particle_attractor_component& attractor) {
  k.field = "falloff_radius"_key;
  std::vector<vec2> path = attractor.shape().outline();
  if (path.empty())
    return false;
  for (vec2& p : path)
    p = k.to_plane.apply(p);
  k.from = *std::max_element(path.begin(), path.end(), [](vec2 a, vec2 b) { return a.x < b.x; });
  const float reach = std::max(attractor.falloff_radius(), 0.0f);
  k.at = k.from + vec2{reach, 0.0f};
  k.thin = around(path, attractor.shape().closed(), reach, false, nullptr, {});
  return true;
}

/// @brief The knobs of the selected object; none while playing, on a locked
///        layer or when the particle icons are hidden.
std::vector<particle_knob> shown_knobs(context& gs, const view_2d& base) {
  std::vector<particle_knob> out;
  if (!gs.editor_manager || gs.editor_manager->current_play_state(gs) == editor_manager::play_state::playing)
    return out;
  const auto selection = gs.editor_manager->current_selection();
  object* obj = selection ? resolve_object(gs, *selection) : nullptr;
  const layer* lyr = obj && !in_locked_layer(*obj) ? owning_layer_of(*obj) : nullptr;
  if (!lyr)
    return out;
  for (const key_t klass :
      {"ParticleForceFieldComponent"_key, "ParticleAttractorComponent"_key, "ParticleEmitterComponent"_key}) {
    const auto* comp = dynamic_cast<const shaped_component*>(obj->find_component(klass));
    const ShapeFields* fields = comp ? shape_fields_of(klass) : nullptr;
    if (!fields)
      continue;
    const dynamic_ptr proto = find_class_prototype("genie"_key, klass);
    const auto* icon = (*proto)[dynamic::CLASS].findAttribute<ViewportIcon>();
    if (icon && !gs.editor_manager->gizmo_category_visible(icon->category()))
      continue;
    particle_knob k{.klass = klass, .comp = comp, .view = physics_plane_view{base, *lyr, comp->shape_upright()}};
    k.to_plane = comp->shape_transform();
    k.across = comp->shape_across();
    if (k.view.vertical != comp->shape_upright()) { // a flat layer shows x and y
      k.to_plane = plane_transform(*obj, k.view.vertical);
      k.across = height_of(*obj);
    }
    const std::uint32_t rgb = fields->options().color;
    k.color = IM_COL32((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255, 255);
    const float pixel = k.view.view.zoom > 0.0f ? 1.0f / k.view.view.zoom : 1.0f;
    if (const auto* emitter = dynamic_cast<const particle_emitter_component*>(comp))
      describe_emitter(k, *emitter, pixel);
    else if (const auto* wind = dynamic_cast<const particle_force_field_component*>(comp))
      describe_wind(k, *wind, pixel);
    else if (const auto* attractor = dynamic_cast<const particle_attractor_component*>(comp);
             !attractor || !describe_attractor(k, *attractor))
      continue;
    out.push_back(std::move(k));
  }
  return out;
}

component* dragged_component(context& gs, const gizmo_drag_state& state) {
  object* obj = resolve_object(gs, state.target);
  return obj ? obj->find_component(state.shape_class) : nullptr;
}

} // namespace

void draw_particle_gizmos(ImDrawList* dl, context& gs, const gizmo_drag_state& state, const view_2d& base) {
  for (const particle_knob& k : shown_knobs(gs, base)) {
    const ImU32 thin = (k.color & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, 150);
    for (const auto& [a, b] : k.thin)
      dl->AddLine(to_im(k.screen(a)), to_im(k.screen(b)), thin, 1.5f);
    for (const auto& [a, b] : k.arrows) {
      const vec2 tail = k.screen(a), tip = k.screen(b);
      dl->AddLine(to_im(tail), to_im(tip), k.color, 2.0f);
      const vec2 dir = unit(tip - tail, {}), side{-dir.y, dir.x};
      dl->AddTriangleFilled(to_im(tip + dir * 5.0f), to_im(tip - dir * 5.0f + side * 5.0f),
          to_im(tip - dir * 5.0f - side * 5.0f), k.color);
    }
    const bool held = state.handle == gizmo_handle::particle_edit && state.shape_class.id == k.klass.id;
    const ImVec2 at = to_im(k.screen(k.at));
    dl->AddCircleFilled(at, kKnobSize, held ? kGizmoActiveColor : IM_COL32(255, 255, 255, 255));
    dl->AddCircle(at, kKnobSize, k.color, 0, 2.0f);
  }
}

bool try_begin_particle_drag(gizmo_drag_state& state, context& gs, const view_2d& base, ImVec2 mouse_at) {
  const vec2 mouse = to_vec(mouse_at);
  const auto knobs = shown_knobs(gs, base);
  for (auto k = knobs.rbegin(); k != knobs.rend(); ++k) {
    const vec2 at = k->screen(k->at);
    if ((at - mouse).length() >= kKnobHitRadius)
      continue;
    state.handle = gizmo_handle::particle_edit;
    state.target = *gs.editor_manager->current_selection();
    state.shape_class = k->klass;
    state.particle_start = (*k->comp)[k->field];
    state.shape_mouse_offset = at - mouse;
    state.start_mouse_screen = mouse;
    state.dragged = false;
    return true;
  }
  return false;
}

void update_particle_drag(gizmo_drag_state& state, context& gs, const view_2d& base) {
  component* comp = dragged_component(gs, state);
  const auto knobs = shown_knobs(gs, base);
  const auto k = std::find_if(
      knobs.begin(), knobs.end(), [&](const particle_knob& knob) { return knob.klass.id == state.shape_class.id; });
  if (!comp || k == knobs.end()) {
    state.handle = gizmo_handle::none;
    return;
  }
  if (ImGui::IsKeyPressed(ImGuiKey_Escape, false)) { // never mind
    assign_field_value((*comp)[k->field], state.particle_start);
    state.handle = gizmo_handle::none;
    return;
  }
  const vec2 mouse = to_vec(ImGui::GetMousePos());
  state.dragged = state.dragged || mouse.x != state.start_mouse_screen.x || mouse.y != state.start_mouse_screen.y;
  if (!state.dragged)
    return;
  const vec2 to = point_drawn_at([&](vec2 p) { return k->screen(p); }, k->at, mouse + state.shape_mouse_offset);
  const bool snap = ImGui::GetIO().KeyCtrl || gs.editor_manager->snap_to_grid();
  const vec2 way = to - k->from;
  if (k->field.id == "falloff_radius"_key.id) {
    float reach = std::max(way.x, 0.0f);
    if (const object* obj = resolve_object(gs, state.target); snap && obj) {
      const float step = grid_cell_of(*const_cast<object*>(obj)) * 0.25f;
      reach = std::round(reach / step) * step;
    }
    (*comp)[k->field] = reach;
    return;
  }
  if (way.length() < 1e-4f)
    return;
  const auto snapped = [&](float degrees) {
    return snap ? std::round(degrees / kSnapDegrees) * kSnapDegrees : degrees;
  };
  if (k->field.id == "direction"_key.id) {
    vec2 dir = turned({1.0f, 0.0f}, snapped(std::atan2(way.y, way.x) * 180.0f / kPi) * kPi / 180.0f);
    if (static_cast<const particle_force_field_component*>(k->comp)->local_direction())
      dir = unit(k->to_plane.inverse().apply_vector(dir), {1.0f, 0.0f});
    (*comp)[k->field] = std::vector<float>{dir.x, dir.y};
    return;
  }
  const float cosine = std::clamp(unit(way, k->axis).dot(k->axis), -1.0f, 1.0f);
  (*comp)[k->field] = std::clamp(snapped(2.0f * std::acos(cosine) * 180.0f / kPi), 0.0f, 360.0f);
}

void commit_particle_drag(gizmo_drag_state& state, context& gs, const view_2d& base) {
  state.handle = gizmo_handle::none;
  component* comp = dragged_component(gs, state);
  if (!comp || !state.dragged)
    return;
  for (const particle_knob& k : shown_knobs(gs, base)) {
    if (k.klass.id != state.shape_class.id)
      continue;
    dynamic value;
    value[k.field] = field{(*comp)[k.field]};
    // The command records what it finds as its undo state.
    assign_field_value((*comp)[k.field], state.particle_start);
    gs.editor_manager->execute(
        gs, std::make_unique<set_field_command>(state.target, k.field, std::move(value), state.shape_class));
    return;
  }
}

} // namespace bdg::genie::viewport

#endif // GENIE_PLAYER_ONLY
#endif // WISH_IMGUI_ENABLED
