// MIT License © 2026 Binary Dice Games
/**
 * @file scene_gizmos.cpp
 * @brief The transform, bone, rect and light gizmos of a Scene view.
 */
#include "src/imgui/viewport_editor.hpp"
#include "src/animation/property_animation_manager.hpp"
#include "src/config/config.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/game_ui/ui_components.hpp"
#include "src/game_ui/ui_layout.hpp"
#include "src/imgui/cull_volume_gizmo.hpp"
#include "src/imgui/light_gizmo.hpp"
#include "src/loading/scene_loader.hpp"
#include "src/logging/genie_log.hpp"
#include "src/math/bone_ik.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/math/view_2d.hpp"
#include "src/navigation/nav_manager.hpp"
#include "src/persistence/save_manager.hpp"
#include "src/render/post_chain.hpp"
#include "src/scene/cull_volumes.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/light_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/occluder_index.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/text_component.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/vision_component.hpp"
#include "src/server/genie_context.hpp"
#include "src/vision/vision_manager.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/editor/editor_command.hpp"
#include "src/editor/prefab_commands.hpp"
#include "src/editor/scene_path.hpp"
#include "src/editor/sketch_tool.hpp"
#include "src/imgui/asset_preview.hpp"
#include "src/imgui/thumbnail_generator.hpp"
#include "src/imgui/ui_scale.hpp"
#endif

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#ifdef WISH_IMGUI_ENABLED

#ifndef GENIE_PLAYER_ONLY

namespace bdg::genie::viewport {

using namespace bdg::bison;
namespace wish = bdg::wish;

// ── Transform gizmo (iteration 3, spec/09_editor/DESIGN.md) ─────────────────
constexpr float kGizmoHandleHitRadius = 10.0f;
constexpr float kGizmoTipSize = 6.0f;
constexpr float kGizmoCenterSize = 6.0f;
constexpr float kGizmoRotateRadius = 46.0f;
constexpr float kGizmoRotateHitBand = 8.0f;
constexpr float kMinAbsScale = 0.02f;
constexpr float kPi = 3.14159265358979323846f;

constexpr float kRotationSnapDegrees = 15.0f;
constexpr float kScaleSnapStep = 0.1f;

constexpr ImU32 kGizmoAxisZColor = IM_COL32(70, 130, 250, 255);
constexpr ImU32 kGizmoFreeColor = IM_COL32(235, 215, 70, 255);
constexpr ImU32 kGizmoRotateColor = IM_COL32(90, 170, 240, 255);

gizmo_drag_state& gizmo_state_for(const wish::ui_element& node) {
  auto state = std::dynamic_pointer_cast<gizmo_drag_state>(node.getUserdata());
  if (!state) {
    state = std::make_shared<gizmo_drag_state>();
    const_cast<wish::ui_element&>(node).setUserdata(state);
  }
  return *state;
}

bool drawn_upright(object& obj) {
  if (const auto* mesh = obj.component_as<sprite_component>())
    return !mesh->flat_on_ground();
  if (const auto* text = obj.component_as<text_component>())
    return !text->flat_on_ground();
  return obj.find_component("TileSpriteComponent"_key) != nullptr;
}

/// @brief The ground point below @p obj's origin as it is drawn: what an
///        upright object stands on, or a Point light's floor point.
vec2 ground_point_of(object& obj) {
  const transform2d world = obj.world_transform();
  if (drawn_upright(obj))
    return world.apply(object_floor_offset(obj));
  const auto* light = obj.component_as<light_component>();
  if (light && light->light_type() == "Point"_key)
    return light->placement(world).floor;
  return world.apply({0.0f, 0.0f});
}

vec2 pointer_on(const view_2d& view, vec2 screen) {
  if (view.stand || view.pitch == view_pitch::side)
    return view.to_world(screen);
  return view.point_on_floor(screen, 0.0f).value_or(view.to_world(screen));
}

/// @brief The view of @p obj's layer, without @p obj's own height.
view_2d object_layer_view(const view_2d& base, object& obj) {
  layer* lyr = owning_layer_of(obj);
  return lyr ? layer_view(base, *lyr) : base;
}

gizmo_frame make_gizmo_frame(const view_2d& base, object& obj, vec2 pivot, bool standing) {
  gizmo_frame out{object_view(base, obj)};
  const vec2 origin = obj.world_transform().apply({0.0f, 0.0f});
  const vec2 ground = ground_point_of(obj);
  if (standing) {
    out.view.stand = ground + (pivot - origin);
    return out;
  }
  // A billboard point beside its ground point is beside it on screen.
  out.shift = ground + out.view.unturn_vector({origin.x - ground.x, 0.0f}) - origin;
  out.view.lift += ground.y - origin.y;
  return out;
}

vec2 safe_normalized(vec2 v, vec2 fallback) {
  float len = v.length();
  return len > 1e-6f ? v * (1.0f / len) : fallback;
}

/// @brief Keeps a scale ratio's magnitude away from zero (which would
///        collapse the object to a point and make future drags unable to
///        recover a sensible ratio basis) while preserving its sign (so
///        dragging a scale handle back past the pivot can still flip it
///        negative, matching Unity's own scale-handle behavior).
float clamp_scale(float v) {
  if (std::abs(v) < kMinAbsScale)
    return std::copysign(kMinAbsScale, v == 0.0f ? 1.0f : v);
  return v;
}

bool changed(float a, float b) {
  return std::abs(a - b) > 1e-5f;
}

/// @brief Rounds @p v to the nearest multiple of @p step (`step <= 0` is a
///        no-op, guarding against a degenerate/zero grid size).
float snap_to_step(float v, float step) {
  if (step <= 0.0f)
    return v;
  return std::round(v / step) * step;
}

/// @brief `snap_to_step()` for a scale value, going back through
///        `clamp_scale()` afterward -- rounding a small scale down to
///        exactly `0.0` would collapse the object (see `clamp_scale()`'s own
///        doc comment), so the snap result gets the same zero-avoiding,
///        sign-preserving floor `update_gizmo_drag()`'s un-snapped path
///        already applies.
float snap_scale(float v) {
  return clamp_scale(snap_to_step(v, kScaleSnapStep));
}

// ── Drawing ────────────────────────────────────────────────────────────────

void draw_axis_handle(ImDrawList* dl, ImVec2 pivot, ImVec2 tip, ImU32 axis_color, bool is_scale, bool active) {
  ImU32 col = active ? kGizmoActiveColor : axis_color;
  dl->AddLine(pivot, tip, col, 3.0f);
  if (is_scale)
    dl->AddRectFilled(ImVec2(tip.x - kGizmoTipSize, tip.y - kGizmoTipSize),
        ImVec2(tip.x + kGizmoTipSize, tip.y + kGizmoTipSize), col);
  else
    dl->AddCircleFilled(tip, kGizmoTipSize, col);
}

std::vector<gizmo_axis> move_axes(const gizmo_frame& ground, const gizmo_frame& standing, vec2 pivot, vec2 axis_x,
    vec2 axis_y) {
  std::vector<gizmo_axis> out;
  const view_2d& view = ground.view;
  const float arm = kGizmoArmLength / view.zoom;
  if (view.pitch == view_pitch::side) {
    for (const gizmo_axis& axis : {gizmo_axis{gizmo_handle::move_x, {1.0f, 0.0f}, {}, kGizmoAxisXColor},
             gizmo_axis{gizmo_handle::move_y, {0.0f, 1.0f}, {}, kGizmoAxisYColor}}) {
      const float across = view.turn_vector(axis.dir).x;
      if (std::abs(across) < 0.5f)
        continue;
      out.push_back(axis);
      out.back().tip = standing.screen(pivot + vec2{across * arm, 0.0f});
    }
  } else {
    out.push_back({gizmo_handle::move_x, axis_x, ground.screen(pivot + axis_x * arm), kGizmoAxisXColor});
    out.push_back({gizmo_handle::move_y, axis_y, ground.screen(pivot + axis_y * arm), kGizmoAxisYColor});
  }
  if (view.level_height <= 0.0f)
    return out;
  gizmo_axis z{gizmo_handle::move_z, {0.0f, 0.0f}, standing.screen(pivot - vec2{0.0f, arm}), kGizmoAxisZColor};
  // A top view can turn a ground axis straight up too: reach past its handle.
  for (const gizmo_axis& other : out)
    if ((to_vec(z.tip) - to_vec(other.tip)).length() < 2.0f * kGizmoHandleHitRadius) {
      z.tip = standing.screen(pivot - vec2{0.0f, arm * 1.5f});
      break;
    }
  out.insert(out.begin(), z); // drawn first: below an arm it overlaps
  return out;
}

void draw_move_or_scale_gizmo(
    ImDrawList* dl, transform_tool tool, ImVec2 pivot, const std::vector<gizmo_axis>& axes, gizmo_handle active) {
  bool is_scale = tool == transform_tool::scale;
  for (const gizmo_axis& axis : axes)
    draw_axis_handle(dl, pivot, axis.tip, axis.color, is_scale, active == axis.handle);

  bool free_active = active == gizmo_handle::move_free || active == gizmo_handle::scale_free;
  ImU32 free_col = free_active ? kGizmoActiveColor : kGizmoFreeColor;
  if (is_scale)
    dl->AddRectFilled(ImVec2(pivot.x - kGizmoCenterSize, pivot.y - kGizmoCenterSize),
        ImVec2(pivot.x + kGizmoCenterSize, pivot.y + kGizmoCenterSize), free_col);
  else
    dl->AddCircleFilled(pivot, kGizmoCenterSize, free_col);
}

/// @brief The rotate ring in @p frame's plane, so it is an ellipse on a
///        foreshortened ground.
std::vector<ImVec2> rotate_ring(const gizmo_frame& frame, vec2 pivot) {
  constexpr int kSegments = 48;
  const float radius = kGizmoRotateRadius / frame.view.zoom;
  std::vector<ImVec2> ring;
  ring.reserve(kSegments);
  for (int i = 0; i < kSegments; ++i) {
    const float a = 2.0f * kPi * static_cast<float>(i) / kSegments;
    ring.push_back(frame.screen(pivot + vec2{std::cos(a), std::sin(a)} * radius));
  }
  return ring;
}

void draw_rotate_gizmo(ImDrawList* dl, const gizmo_frame& frame, vec2 pivot, vec2 axis_x, bool active) {
  ImU32 col = active ? kGizmoActiveColor : kGizmoRotateColor;
  const std::vector<ImVec2> ring = rotate_ring(frame, pivot);
  dl->AddPolyline(ring.data(), static_cast<int>(ring.size()), col, ImDrawFlags_Closed, 2.5f);
  dl->AddLine(frame.screen(pivot), frame.screen(pivot + axis_x * (kGizmoRotateRadius / frame.view.zoom)), col, 2.0f);
}

// ── Hit-testing / drag lifecycle ─────────────────────────────────────────

std::vector<std::pair<object_ref, object*>> transform_targets(context& gs) {
  std::vector<std::pair<object_ref, object*>> candidates;
  for (const object_ref& ref : gs.editor_manager->selected_objects()) {
    object* obj = resolve_object(gs, ref);
    if (obj && !in_locked_layer(*obj) && obj->component_as<pose_component>())
      candidates.emplace_back(ref, obj);
  }
  std::vector<std::pair<object_ref, object*>> out;
  for (const auto& candidate : candidates) {
    bool inside = false;
    for (auto ud = std::dynamic_pointer_cast<object_parent>(candidate.second->getUserdata());
         ud && ud->parent && !inside; ud = std::dynamic_pointer_cast<object_parent>(ud->parent->getUserdata()))
      for (const auto& other : candidates)
        inside = inside || other.second == ud->parent;
    if (!inside)
      out.push_back(candidate);
  }
  std::reverse(out.begin(), out.end()); // selection order: primary is last
  return out;
}

/// @brief Keeps @p frame of @p obj for the drag that begins (`held_frame()`).
void hold_frame(gizmo_drag_state& state, const view_2d& base, object& obj, const gizmo_frame& frame) {
  state.frame_stand = frame.view.stand;
  state.frame_lift = frame.view.lift - object_layer_view(base, obj).lift;
  state.frame_shift = frame.shift;
}

/// @brief The frame the drag on @p obj began in, in the current view.
gizmo_frame held_frame(const gizmo_drag_state& state, const view_2d& base, object& obj) {
  gizmo_frame out{object_layer_view(base, obj), state.frame_shift};
  out.view.lift += state.frame_lift;
  out.view.stand = state.frame_stand;
  return out;
}

/// @brief What snapping needs of @p obj, the dragged object of @p t.
void set_snap_anchor(gizmo_target& t, object& obj) {
  t.pivot_offset = obj.world_transform().apply(object_floor_offset(obj)) - t.start_world;
  t.start_height = height_of(obj);
  const auto* map = obj.component_as<tilemap_component>();
  t.corners_only = map && !map->tile_sprite();
}

/// @brief The edge of the scene grid's cell around @p obj.
float grid_cell_of(object& obj) {
  const layer* lyr = owning_layer_of(obj);
  const scene* sc = lyr ? lyr->owning_scene() : nullptr;
  return sc ? sc->cell_size() : 32.0f;
}

/// @brief A move begins at @p mouse: it snaps only once the mouse has left.
void start_move(gizmo_drag_state& state, ImVec2 mouse) {
  state.start_mouse_screen = to_vec(mouse);
  state.dragged = false;
}

void try_begin_gizmo_drag(gizmo_drag_state& state, transform_tool tool,
    const std::vector<std::pair<object_ref, object*>>& targets, bool orbit, const view_2d& base,
    const shown_gizmo& shown, ImVec2 mouse, bool world_axes) {
  auto dist = [](ImVec2 a, ImVec2 b) {
    float dx = a.x - b.x, dy = a.y - b.y;
    return std::sqrt(dx * dx + dy * dy);
  };

  const vec2 pivot_world = shown.pivot;
  gizmo_handle picked = gizmo_handle::none;
  vec2 picked_axis{1.0f, 0.0f};
  if (tool == transform_tool::rotate) {
    const std::vector<ImVec2> ring = rotate_ring(shown.plane, pivot_world);
    for (size_t i = 0; i < ring.size(); ++i) {
      const vec2 a = to_vec(ring[i]), ab = to_vec(ring[(i + 1) % ring.size()]) - a, ap = to_vec(mouse) - a;
      const float t = std::clamp(ap.dot(ab) / std::max(ab.dot(ab), 1e-3f), 0.0f, 1.0f);
      if ((ap - ab * t).length() <= kGizmoRotateHitBand)
        picked = gizmo_handle::rotate;
    }
  } else if (dist(mouse, shown.plane.screen(pivot_world)) <= kGizmoHandleHitRadius) {
    picked = tool == transform_tool::scale ? gizmo_handle::scale_free : gizmo_handle::move_free;
  } else {
    float nearest = kGizmoHandleHitRadius;
    for (const gizmo_axis& axis : shown.axes)
      if (const float d = dist(mouse, axis.tip); d <= nearest) {
        nearest = d;
        picked = axis.handle;
        picked_axis = axis.dir;
      }
  }
  if (picked == gizmo_handle::none)
    return;

  state.targets.clear();
  for (const auto& [ref, obj] : targets) {
    auto* pose = obj->component_as<pose_component>();
    if (!pose)
      continue;
    gizmo_target t;
    t.ref = ref;
    if (auto parent_ud = std::dynamic_pointer_cast<object_parent>(obj->getUserdata()); parent_ud && parent_ud->parent)
      t.parent_world = parent_ud->parent->world_transform();
    t.start_world = obj->world_transform().apply({0.0f, 0.0f});
    t.start_position = static_cast<vec2>(vec2_field_view((*pose)["position"_key]));
    t.start_rotation = pose->get_as<float>("rotation"_key, 0.0f);
    t.start_scale = static_cast<vec2>(vec2_field_view((*pose)["scale"_key]));
    t.start_z = pose->z();
    set_snap_anchor(t, *obj);
    if (world_axes) {
      const vec2 own_x = obj->world_transform().apply_vector({1.0f, 0.0f});
      t.swap_scale_axes = std::abs(own_x.x) < std::abs(own_x.y);
    }
    state.targets.push_back(t);
  }
  if (state.targets.empty())
    return;

  const gizmo_frame& frame = picked == gizmo_handle::move_z ? shown.standing : shown.plane;
  vec2 mouse_world = frame.world(mouse);
  vec2 d = mouse_world - pivot_world;

  state.handle = picked;
  start_move(state, mouse);
  state.target = state.targets.front().ref;
  hold_frame(state, base, *targets.front().second, frame);
  state.orbit = orbit;
  state.pivot_world = pivot_world;
  state.axis_dir_world = picked_axis;
  state.start_mouse_world = mouse_world;
  state.start_mouse_angle = std::atan2(d.y, d.x);
  state.start_axis_dist = d.dot(picked_axis);
  state.start_radial_dist = d.length();
}

// ── Bone tool (spec/37_animation_system section 8) ──────────────────────

constexpr float kBoneJointRadius = 7.0f;
constexpr float kBoneHitBand = 6.0f;

pose_component* pose_of_object(object* obj) {
  return obj ? obj->component_as<pose_component>() : nullptr;
}

object* parent_of(object& obj) {
  auto ud = std::dynamic_pointer_cast<object_parent>(obj.getUserdata());
  return ud ? ud->parent : nullptr;
}

std::vector<bone_joint> collect_bones(context& gs, const object_ref& selection, const view_2d& base) {
  std::vector<bone_joint> out;
  object* selected = resolve_object(gs, selection);
  if (!selected)
    return out;
  object* root = selected;
  while (!root->find_component("AnimationComponent"_key) && parent_of(*root))
    root = parent_of(*root);

  std::function<void(object&, std::optional<ImVec2>)> walk = [&](object& obj, std::optional<ImVec2> from) {
    std::optional<ImVec2> here;
    if (pose_of_object(&obj)) {
      const view_2d view = standing_view(object_view(base, obj), obj);
      here = to_im(view.to_screen(obj.world_transform().apply({0.0f, 0.0f})));
      out.push_back({&obj, *here, from});
    }
    if (auto* children = obj.findField<dynamic_ptr>("children"_key); children && *children)
      (*children)->forEachChild<object>([&](key_t, object& child) { walk(child, here); });
  };
  walk(*root, std::nullopt);
  return out;
}

void draw_bones(ImDrawList* dl, const std::vector<bone_joint>& bones, const object* selected) {
  for (const bone_joint& joint : bones) {
    const ImU32 color = joint.obj == selected ? IM_COL32(255, 200, 60, 255) : IM_COL32(220, 220, 220, 200);
    if (joint.parent_screen) {
      // A tapered bone, wide at the parent.
      const ImVec2 from = *joint.parent_screen;
      const ImVec2 d{joint.screen.x - from.x, joint.screen.y - from.y};
      const float length = std::max(std::sqrt(d.x * d.x + d.y * d.y), 1.0f);
      const ImVec2 n{-d.y / length * 5.0f, d.x / length * 5.0f};
      dl->AddTriangle({from.x + n.x, from.y + n.y}, {from.x - n.x, from.y - n.y}, joint.screen, color, 1.5f);
    }
    dl->AddCircle(joint.screen, kBoneJointRadius * 0.7f, color, 0, 2.0f);
  }
}

const bone_joint* hit_bone(const std::vector<bone_joint>& bones, ImVec2 mouse) {
  const vec2 p = to_vec(mouse);
  for (const bone_joint& joint : bones)
    if ((p - to_vec(joint.screen)).length() <= kBoneJointRadius)
      return &joint;
  for (const bone_joint& joint : bones) {
    if (!joint.parent_screen)
      continue;
    const vec2 a = to_vec(*joint.parent_screen);
    const vec2 ab = to_vec(joint.screen) - a;
    const float t = std::clamp((p - a).dot(ab) / std::max(ab.dot(ab), 1e-3f), 0.0f, 1.0f);
    if ((p - (a + ab * t)).length() <= kBoneHitBand)
      return &joint;
  }
  return nullptr;
}

void begin_bone_drag(gizmo_drag_state& state, context& gs, key_t scene_name, const bone_joint& joint,
    const view_2d& base) {
  object& child = *joint.obj;
  const bool root_joint = !joint.parent_screen.has_value();
  object* parent = root_joint ? nullptr : parent_of(child);
  object* grandparent = parent ? parent_of(*parent) : nullptr;

  gizmo_handle handle = gizmo_handle::bone_fk;
  if (root_joint && base.pitch == view_pitch::side)
    handle = gizmo_handle::move_free; // across the screen and in height
  else if (root_joint || ImGui::GetIO().KeyAlt)
    handle = gizmo_handle::bone_move;
  else if (ImGui::GetIO().KeyShift && pose_of_object(grandparent))
    handle = gizmo_handle::bone_ik;

  std::vector<object*> moved;
  if (handle == gizmo_handle::bone_move || handle == gizmo_handle::move_free)
    moved = {&child};
  else if (handle == gizmo_handle::bone_fk)
    moved = {parent};
  else
    moved = {grandparent, parent};

  state.targets.clear();
  for (object* obj : moved) {
    pose_component* pose = pose_of_object(obj);
    if (!pose || in_locked_layer(*obj))
      return;
    gizmo_target t;
    t.ref = object_ref{scene_name, obj->id()};
    if (object* above = parent_of(*obj))
      t.parent_world = above->world_transform();
    t.start_world = obj->world_transform().apply({0.0f, 0.0f});
    t.start_position = static_cast<vec2>(vec2_field_view((*pose)["position"_key]));
    t.start_rotation = pose->get_as<float>("rotation"_key, 0.0f);
    t.start_scale = static_cast<vec2>(vec2_field_view((*pose)["scale"_key]));
    t.start_z = pose->z();
    set_snap_anchor(t, *obj);
    state.targets.push_back(t);
  }
  state.handle = handle;
  start_move(state, ImGui::GetMousePos());
  state.target = state.targets.front().ref;
  state.bone_child = object_ref{scene_name, child.id()};
  // The plane the joint is drawn in (`collect_bones()`).
  gizmo_frame frame{standing_view(object_view(base, child), child)};
  if (handle == gizmo_handle::move_free && !frame.view.stand)
    frame.view.stand = child.world_transform().apply({0.0f, 0.0f});
  hold_frame(state, base, child, frame);
  state.start_mouse_world = frame.world(ImGui::GetMousePos());
}

void update_bone_drag(gizmo_drag_state& state, context& gs, vec2 mouse_world, bool snap, bool snap_move) {
  object* child = resolve_object(gs, state.bone_child);
  pose_component* child_pose = pose_of_object(child);
  object* first = resolve_object(gs, state.targets.front().ref);
  pose_component* first_pose = pose_of_object(first);
  if (!child_pose || !first_pose) {
    state.handle = gizmo_handle::none;
    return;
  }
  const gizmo_target& t = state.targets.front();
  const float step = kRotationSnapDegrees * (kPi / 180.0f);
  auto turned = [&](std::optional<float> angle, float fallback) {
    const float value = angle.value_or(fallback);
    return snap ? snap_to_step(value, step) : value;
  };
  auto position_of = [](pose_component& pose) {
    return static_cast<vec2>(vec2_field_view(pose["position"_key]));
  };

  if (state.handle == gizmo_handle::bone_move) {
    vec2 world = t.start_world + (mouse_world - state.start_mouse_world);
    if (snap_move) {
      vec2 anchor = world + t.pivot_offset;
      snap_center_or_corner(anchor.x, anchor.y, grid_cell_of(*first));
      world = anchor - t.pivot_offset;
    }
    const vec2 local = t.parent_world.inverse().apply(world);
    first_pose->set_position(local.x, local.y);
    return;
  }

  const vec2 target = t.parent_world.inverse().apply(mouse_world);
  if (state.handle == gizmo_handle::bone_fk) {
    const float current = first_pose->get_as<float>("rotation"_key, 0.0f);
    first_pose->set_rotation(turned(
        bone_aim(t.start_position, t.start_scale, position_of(*child_pose), target, current), current));
    return;
  }

  // IK: t is the grandparent, the second target the parent.
  const gizmo_target& mid = state.targets[1];
  pose_component* mid_pose = pose_of_object(resolve_object(gs, mid.ref));
  if (!mid_pose)
    return;
  const vec2 tip_local = position_of(*child_pose);
  const transform2d upper = transform2d::from_trs(t.start_position, t.start_rotation, t.start_scale);
  const transform2d lower =
      transform2d::compose(upper, transform2d::from_trs(mid.start_position, mid.start_rotation, mid.start_scale));
  const auto joint = ik_joint(t.start_position, upper.apply(mid.start_position), lower.apply(tip_local), target);
  if (!joint)
    return;
  const float upper_angle = turned(
      bone_aim(t.start_position, t.start_scale, mid.start_position, *joint, t.start_rotation), t.start_rotation);
  first_pose->set_rotation(upper_angle);
  const transform2d aimed = transform2d::from_trs(t.start_position, upper_angle, t.start_scale);
  mid_pose->set_rotation(turned(bone_aim(mid.start_position, mid.start_scale, tip_local,
                                    aimed.inverse().apply(target), mid.start_rotation),
      mid.start_rotation));
}

void update_gizmo_drag(gizmo_drag_state& state, context& gs, const view_2d& base) {
  object* obj = resolve_object(gs, state.target);
  if (!obj || !obj->component_as<pose_component>()) {
    // The dragged object vanished mid-drag (e.g. removed via the Hierarchy
    // window in the same session) -- abort cleanly rather than dereference
    // a dangling target.
    state.handle = gizmo_handle::none;
    return;
  }

  // The primary object's own layer view: mouse motion converts into that
  // layer's units, so snapping lands on the grid of the object's layer
  // (spec/25_camera_parallax/DESIGN.md section 5).
  const gizmo_frame frame = held_frame(state, base, *obj);
  const view_2d& view = frame.view;
  vec2 mouse_world = frame.world(ImGui::GetMousePos());
  const bool snap = ImGui::GetIO().KeyCtrl;
  // Moves also snap with the toolbar's "Snap to Grid".
  state.dragged = state.dragged || (to_vec(ImGui::GetMousePos()) - state.start_mouse_screen).length() > ui_px(3.0f);
  const bool snap_move = state.dragged && (snap || (gs.editor_manager && gs.editor_manager->snap_to_grid()));
  const float cell = grid_cell_of(*obj);
  const gizmo_target& primary = state.targets.front();
  const bool single = state.targets.size() == 1;
  auto pose_of = [&](const gizmo_target& t) {
    object* o = resolve_object(gs, t.ref);
    return o ? o->component_as<pose_component>() : nullptr;
  };
  auto move_to = [](pose_component& pose, const gizmo_target& t, vec2 world) {
    vec2 local = t.parent_world.inverse().apply(world);
    pose.set_position(local.x, local.y);
  };

  switch (state.handle) {
    case gizmo_handle::bone_fk:
    case gizmo_handle::bone_ik:
    case gizmo_handle::bone_move:
      update_bone_drag(state, gs, mouse_world, snap, snap_move);
      break;
    case gizmo_handle::move_x:
    case gizmo_handle::move_y:
    case gizmo_handle::move_z:
    case gizmo_handle::move_free: {
      vec2 total = mouse_world - state.start_mouse_world;
      if (state.handle == gizmo_handle::move_z || view.pitch == view_pitch::side) {
        // Screen up is height, screen x a floor direction; depth stays.
        const bool rises = state.handle == gizmo_handle::move_z || state.handle == gizmo_handle::move_free;
        float rise = rises ? -total.y : 0.0f;
        vec2 across =
            state.handle == gizmo_handle::move_z ? vec2{0.0f, 0.0f} : view.unturn_vector({total.x, 0.0f});
        if (snap_move) {
          // Each dragged coordinate on its own, so half cells.
          auto snapped = [&](float value) {
            return primary.corners_only ? snap_to_step(value, cell) : snap_half_cell(value, cell);
          };
          if (rises)
            rise = snapped(primary.start_height + rise) - primary.start_height;
          if (state.handle != gizmo_handle::move_z) {
            const vec2 anchor = primary.start_world + primary.pivot_offset;
            if (std::abs(view.unturn_vector({1.0f, 0.0f}).x) > 0.5f)
              across.x = snapped(anchor.x + across.x) - anchor.x;
            else
              across.y = snapped(anchor.y + across.y) - anchor.y;
          }
        }
        for (const gizmo_target& t : state.targets)
          if (pose_component* pose = pose_of(t)) {
            move_to(*pose, t, t.start_world + across);
            pose->set_z(t.start_z + rise);
          }
        break;
      }
      vec2 delta =
          state.handle == gizmo_handle::move_free ? total : state.axis_dir_world * total.dot(state.axis_dir_world);
      if (snap_move) {
        // The primary object's pivot lands on the grid; the others keep their
        // offsets from it.
        const vec2 anchor = primary.start_world + primary.pivot_offset;
        const vec2 to = anchor + delta;
        const vec2 axis = state.axis_dir_world;
        const float step = primary.corners_only ? cell : cell * 0.5f;
        if (state.handle == gizmo_handle::move_free) {
          vec2 at = to;
          if (primary.corners_only)
            at = {snap_to_step(to.x, cell), snap_to_step(to.y, cell)};
          else
            snap_center_or_corner(at.x, at.y, cell);
          delta = at - anchor;
        } else if (std::abs(axis.x) > 0.999f) {
          delta = {snap_to_step(to.x, step) - anchor.x, 0.0f};
        } else if (std::abs(axis.y) > 0.999f) {
          delta = {0.0f, snap_to_step(to.y, step) - anchor.y};
        } else {
          // A turned object's own axis: whole steps along it.
          delta = axis * snap_to_step(delta.dot(axis), step);
        }
      }
      for (const gizmo_target& t : state.targets)
        if (pose_component* pose = pose_of(t))
          move_to(*pose, t, t.start_world + delta);
      break;
    }
    case gizmo_handle::rotate: {
      vec2 d = mouse_world - state.pivot_world;
      float turn = std::atan2(d.y, d.x) - state.start_mouse_angle;
      if (snap) {
        // One object snaps its resulting angle, a group the angle turned by.
        const float step = kRotationSnapDegrees * (kPi / 180.0f);
        turn = single ? snap_to_step(primary.start_rotation + turn, step) - primary.start_rotation
                      : snap_to_step(turn, step);
      }
      const float c = std::cos(turn), sn = std::sin(turn);
      for (const gizmo_target& t : state.targets) {
        pose_component* pose = pose_of(t);
        if (!pose)
          continue;
        pose->set_rotation(t.start_rotation + turn);
        if (state.orbit) {
          vec2 off = t.start_world - state.pivot_world;
          move_to(*pose, t, state.pivot_world + vec2{off.x * c - off.y * sn, off.x * sn + off.y * c});
        }
      }
      break;
    }
    case gizmo_handle::scale_x:
    case gizmo_handle::scale_y:
    case gizmo_handle::scale_free: {
      vec2 d = mouse_world - state.pivot_world;
      vec2 ratio{1.0f, 1.0f};
      if (state.handle == gizmo_handle::scale_free) {
        const float r = d.length() / std::max(state.start_radial_dist, 1e-3f);
        ratio = {r, r};
      } else {
        float basis = std::abs(state.start_axis_dist) < 1e-3f ? 1e-3f : state.start_axis_dist;
        const float r = d.dot(state.axis_dir_world) / basis;
        (state.handle == gizmo_handle::scale_x ? ratio.x : ratio.y) = r;
      }
      const bool scales_x = state.handle != gizmo_handle::scale_y;
      const bool scales_y = state.handle != gizmo_handle::scale_x;
      if (snap && !single)
        ratio = {scales_x ? snap_scale(ratio.x) : 1.0f, scales_y ? snap_scale(ratio.y) : 1.0f};
      // The gizmo's axes, for moving objects away from / toward the pivot.
      vec2 ax{1.0f, 0.0f}, ay{0.0f, 1.0f};
      if (state.handle == gizmo_handle::scale_x) {
        ax = state.axis_dir_world;
        ay = {-ax.y, ax.x};
      } else if (state.handle == gizmo_handle::scale_y) {
        ay = state.axis_dir_world;
        ax = {ay.y, -ay.x};
      }
      for (const gizmo_target& t : state.targets) {
        pose_component* pose = pose_of(t);
        if (!pose)
          continue;
        const bool sx = t.swap_scale_axes ? scales_y : scales_x;
        const bool sy = t.swap_scale_axes ? scales_x : scales_y;
        const vec2 own = t.swap_scale_axes ? vec2{ratio.y, ratio.x} : ratio;
        float nsx = sx ? clamp_scale(t.start_scale.x * own.x) : t.start_scale.x;
        float nsy = sy ? clamp_scale(t.start_scale.y * own.y) : t.start_scale.y;
        if (snap && single) {
          nsx = sx ? snap_scale(nsx) : nsx;
          nsy = sy ? snap_scale(nsy) : nsy;
        }
        pose->set_scale(nsx, nsy);
        if (state.orbit) {
          vec2 off = t.start_world - state.pivot_world;
          move_to(*pose, t, state.pivot_world + ax * (off.dot(ax) * ratio.x) + ay * (off.dot(ay) * ratio.y));
        }
      }
      break;
    }
    default:
      break;
  }
}

void commit_gizmo_drag(gizmo_drag_state& state, context& gs) {
  const gizmo_handle handle = state.handle;
  state.handle = gizmo_handle::none; // reset first: an early return below must not wedge the drag open.
  if (!gs.editor_manager)
    return;

  std::vector<std::unique_ptr<editor_command>> commands;
  for (const gizmo_target& t : state.targets) {
    object* obj = resolve_object(gs, t.ref);
    auto* pose = obj ? obj->component_as<pose_component>() : nullptr;
    if (!pose)
      continue;
    auto add = [&](key_t method, dynamic new_params, dynamic old_params) {
      commands.push_back(std::make_unique<call_method_command>(
          t.ref, method, std::move(new_params), method, std::move(old_params), "PoseComponent"_key));
    };
    auto add_pair = [&](key_t method, vec2 now, vec2 before) {
      if (!changed(now.x, before.x) && !changed(now.y, before.y))
        return;
      dynamic new_p, old_p;
      new_p["x"_key] = now.x;
      new_p["y"_key] = now.y;
      old_p["x"_key] = before.x;
      old_p["y"_key] = before.y;
      add(method, std::move(new_p), std::move(old_p));
    };

    if (handle == gizmo_handle::rotate || handle == gizmo_handle::bone_fk || handle == gizmo_handle::bone_ik) {
      const float now = pose->get_as<float>("rotation"_key, 0.0f);
      if (changed(now, t.start_rotation)) {
        dynamic new_p, old_p;
        new_p["radians"_key] = now;
        old_p["radians"_key] = t.start_rotation;
        add("set_rotation"_key, std::move(new_p), std::move(old_p));
      }
    } else if (handle == gizmo_handle::scale_x || handle == gizmo_handle::scale_y ||
        handle == gizmo_handle::scale_free) {
      add_pair("set_scale"_key, static_cast<vec2>(vec2_field_view((*pose)["scale"_key])), t.start_scale);
    }
    if (const vec3 now = pose->position(); changed(now.z, t.start_z)) {
      dynamic new_p, old_p;
      new_p["x"_key] = now.x;
      new_p["y"_key] = now.y;
      new_p["z"_key] = now.z;
      old_p["x"_key] = t.start_position.x;
      old_p["y"_key] = t.start_position.y;
      old_p["z"_key] = t.start_z;
      add("set_position"_key, std::move(new_p), std::move(old_p));
    }
    // Moves, and the orbit of a group rotate/scale.
    add_pair("set_position"_key, static_cast<vec2>(vec2_field_view((*pose)["position"_key])), t.start_position);
  }
  if (commands.empty())
    return;

  // Several changes are one undo step.
  const char* verb = handle == gizmo_handle::rotate ? "Rotate "
      : handle == gizmo_handle::scale_x || handle == gizmo_handle::scale_y || handle == gizmo_handle::scale_free
      ? "Scale "
      : "Move ";
  const bool grouped = commands.size() > 1 &&
      gs.editor_manager->begin_group(verb + std::to_string(state.targets.size()) + " objects");
  for (auto& command : commands)
    gs.editor_manager->execute(gs, std::move(command));
  if (grouped)
    gs.editor_manager->end_group();
}

// ── Rect tool (spec/44_game_ui/DESIGN.md section 11) ────────────────────────

/// @brief Screen distance, in pixels, within which a Rect tool handle is hit.
constexpr float kRectHandleHitRadius = 6.0f;
/// @brief Half the size, in pixels, of a drawn Rect tool handle square.
constexpr float kRectHandleHalf = 3.5f;

object* rect_tool_target(context& gs, ui_rect_component** rc_out) {
  auto selection = gs.editor_manager ? gs.editor_manager->current_selection() : std::nullopt;
  object* obj = selection ? resolve_object(gs, *selection) : nullptr;
  auto* rc = obj ? dynamic_cast<ui_rect_component*>(obj->find_component("UiRectComponent"_key)) : nullptr;
  if (rc_out)
    *rc_out = rc;
  return rc ? obj : nullptr;
}

/// @brief The parent @p obj's offsets are measured in (null at top level).
object* rect_parent_of(object& obj) {
  auto ud = std::dynamic_pointer_cast<object_parent>(obj.getUserdata());
  return ud ? ud->parent : nullptr;
}

/// @brief Screen corners (top-left, top-right, bottom-right, bottom-left) of
///        @p rc's last laid-out rect.
std::array<vec2, 4> rect_tool_corners(const view_2d& view, object& obj, const ui_rect_component& rc) {
  const rect r = rc.laid_out_rect();
  const transform2d world = obj.world_transform();
  return {view.to_screen(world.apply({r.min.x, r.min.y})), view.to_screen(world.apply({r.max.x, r.min.y})),
      view.to_screen(world.apply({r.max.x, r.max.y})), view.to_screen(world.apply({r.min.x, r.max.y}))};
}

void draw_rect_tool(ImDrawList* dl, const view_2d& view, object& obj, const ui_rect_component& rc,
                    ui::rect_handle active) {
  const auto c = rect_tool_corners(view, obj, rc);
  const ImU32 frame = IM_COL32(80, 170, 255, 255);
  ImVec2 pts[4] = {to_im(c[0]), to_im(c[1]), to_im(c[2]), to_im(c[3])};
  dl->AddPolyline(pts, 4, frame, ImDrawFlags_Closed, active == ui::rect_handle::body ? 2.5f : 1.5f);
  auto square = [&](vec2 p, bool hot) {
    const ImVec2 lo{p.x - kRectHandleHalf, p.y - kRectHandleHalf}, hi{p.x + kRectHandleHalf, p.y + kRectHandleHalf};
    dl->AddRectFilled(lo, hi, hot ? frame : IM_COL32(255, 255, 255, 255));
    dl->AddRect(lo, hi, frame);
  };
  static constexpr ui::rect_handle kCorners[4] = {ui::rect_handle::top_left, ui::rect_handle::top_right,
      ui::rect_handle::bottom_right, ui::rect_handle::bottom_left};
  static constexpr ui::rect_handle kEdges[4] = {
      ui::rect_handle::top, ui::rect_handle::right, ui::rect_handle::bottom, ui::rect_handle::left};
  for (int i = 0; i < 4; ++i) {
    square(c[i], active == kCorners[i]);
    square((c[i] + c[(i + 1) % 4]) * 0.5f, active == kEdges[i]);
  }
  object* parent = rect_parent_of(obj);
  const auto parent_rect = ui_parent_rect(obj);
  if (!parent || !parent_rect)
    return;
  const ui::rect_spec spec = rc.spec();
  const transform2d pw = parent->world_transform();
  const vec2 size = parent_rect->max - parent_rect->min;
  for (vec2 a : {spec.anchor_min, vec2{spec.anchor_max.x, spec.anchor_min.y}, spec.anchor_max,
           vec2{spec.anchor_min.x, spec.anchor_max.y}}) {
    const vec2 p = view.to_screen(pw.apply({parent_rect->min.x + size.x * a.x, parent_rect->min.y + size.y * a.y}));
    const float k = 4.0f;
    dl->AddQuadFilled(ImVec2(p.x, p.y - k), ImVec2(p.x + k, p.y), ImVec2(p.x, p.y + k), ImVec2(p.x - k, p.y),
        IM_COL32(255, 255, 255, 200));
  }
}

bool try_begin_rect_drag(gizmo_drag_state& state, context& gs, const view_2d& base, ImVec2 mouse) {
  ui_rect_component* rc = nullptr;
  object* obj = rect_tool_target(gs, &rc);
  if (!obj)
    return false;
  const view_2d view = object_view(base, *obj);
  const ui::rect_handle part = ui::hit_rect_handle(rect_tool_corners(view, *obj, *rc), to_vec(mouse), kRectHandleHitRadius);
  if (part == ui::rect_handle::none)
    return false;
  state.handle = gizmo_handle::rect_edit;
  state.target = *gs.editor_manager->current_selection();
  state.rect_part = part;
  state.rect_start = rc->spec();
  object* parent = rect_parent_of(*obj);
  const auto parent_rect = ui_parent_rect(*obj);
  // A parent layout places its children itself, whatever their offsets.
  const bool driven = parent && !rc->ignore_layout() && parent->find_component("UiLayoutComponent"_key);
  const vec2 shown = rc->laid_out_rect().max - rc->laid_out_rect().min;
  for (int axis = 0; axis < 2; ++axis) {
    state.rect_content_start[axis].reset();
    if (parent_rect && !driven && ui::handle_resizes(part, axis) && rc->size_mode(axis) == ui_size_mode::content)
      state.rect_content_start[axis] =
          ui::with_fixed_size(*parent_rect, state.rect_start, axis, axis == 0 ? shown.x : shown.y);
  }
  state.rect_parent_inverse = parent ? parent->world_transform().inverse() : transform2d{};
  state.start_mouse_world = pointer_on(view, to_vec(mouse));
  return true;
}

void update_rect_drag(gizmo_drag_state& state, context& gs, const view_2d& base) {
  object* obj = resolve_object(gs, state.target);
  auto* rc = obj ? dynamic_cast<ui_rect_component*>(obj->find_component("UiRectComponent"_key)) : nullptr;
  if (!rc) {
    state.handle = gizmo_handle::none;
    return;
  }
  const vec2 now = pointer_on(object_view(base, *obj), to_vec(ImGui::GetMousePos()));
  const vec2 delta = state.rect_parent_inverse.apply_vector(now - state.start_mouse_world);
  ui::rect_spec start = state.rect_start;
  for (int axis = 0; axis < 2; ++axis) {
    const auto& content = state.rect_content_start[axis];
    if (!content)
      continue;
    // Until the mouse moves along it, the axis keeps following its content.
    const bool resized = changed(axis == 0 ? delta.x : delta.y, 0.0f);
    rc->set_size_mode(axis, resized ? ui_size_mode::fixed : ui_size_mode::content);
    if (!resized)
      continue;
    if (axis == 0) {
      start.offset_min.x = content->offset_min.x;
      start.offset_max.x = content->offset_max.x;
    } else {
      start.offset_min.y = content->offset_min.y;
      start.offset_max.y = content->offset_max.y;
    }
  }
  const ui::rect_spec spec = ui::drag_rect_handle(start, state.rect_part, delta, ImGui::GetIO().KeyCtrl);
  rc->set_offsets(spec.offset_min, spec.offset_max);
}

void commit_rect_drag(gizmo_drag_state& state, context& gs) {
  state.handle = gizmo_handle::none;
  object* obj = resolve_object(gs, state.target);
  auto* rc = obj ? dynamic_cast<ui_rect_component*>(obj->find_component("UiRectComponent"_key)) : nullptr;
  if (!rc || !gs.editor_manager)
    return;
  const ui::rect_spec now = rc->spec();
  const ui::rect_spec& start = state.rect_start;
  std::array<bool, 2> now_fixed{};
  for (int axis = 0; axis < 2; ++axis)
    now_fixed[axis] = state.rect_content_start[axis] && rc->size_mode(axis) == ui_size_mode::fixed;
  if (!now_fixed[0] && !now_fixed[1] && !changed(now.offset_min.x, start.offset_min.x) &&
      !changed(now.offset_min.y, start.offset_min.y) &&
      !changed(now.offset_max.x, start.offset_max.x) && !changed(now.offset_max.y, start.offset_max.y))
    return;
  // The commands record the pre-drag values as their undo state.
  rc->set_offsets(start.offset_min, start.offset_max);
  for (int axis = 0; axis < 2; ++axis)
    if (now_fixed[axis])
      rc->set_size_mode(axis, ui_size_mode::content);
  editor_manager& em = *gs.editor_manager;
  const bool grouped = em.begin_group(state.rect_part == ui::rect_handle::body ? "Move UI rect" : "Resize UI rect");
  auto set = [&](key_t name, auto v) {
    dynamic value;
    value[name] = std::move(v);
    em.execute(gs, std::make_unique<set_field_command>(state.target, name, std::move(value), "UiRectComponent"_key));
  };
  set("offset_min"_key, std::vector<float>{now.offset_min.x, now.offset_min.y});
  set("offset_max"_key, std::vector<float>{now.offset_max.x, now.offset_max.y});
  if (now_fixed[0])
    set("size_mode_x"_key, "Fixed"_key);
  if (now_fixed[1])
    set("size_mode_y"_key, "Fixed"_key);
  if (grouped)
    em.end_group();
}

// ── Light gizmo ─────────────────────────────────────────────────────────────
//
// The selected light's own handles, drawn whatever the transform tool is:
// a Point light shows its outer/inner radius and outer/inner angle (the
// Unity 2D point light model), a Directional light its aim and elevation.
// Geometry and drag math are in light_gizmo.hpp; a drag edits the fields
// live and records one undo step on release.

constexpr float kLightHandleHitRadius = 9.0f;
constexpr float kLightHandleSize = 5.5f;
constexpr float kLightMinHandleOffset = 16.0f; ///< Screen px: keeps an inner radius of 0 grabbable.
constexpr float kSunAimLength = 110.0f;        ///< Screen px.
constexpr float kSunElevationRadius = 72.0f;   ///< Screen px.
constexpr float kLightAimSnapDegrees = 15.0f;
constexpr ImU32 kLightOuterColor = IM_COL32(255, 220, 90, 255);
constexpr ImU32 kLightInnerColor = IM_COL32(255, 220, 90, 120);

/// @brief The raw (unclamped) `LightComponent` fields a gizmo drag edits, in
///        the order of `gizmo_drag_state::light_start_raw`.
constexpr const char* kLightRawFields[5] = {"range", "inner_range", "outer_angle", "inner_angle", "elevation"};
constexpr float kLightRawDefaults[5] = {200.0f, 0.0f, 360.0f, 360.0f, 0.0f};

object* light_gizmo_target(context& gs, light_component** light_out) {
  if (light_out)
    *light_out = nullptr;
  if (!gs.editor_manager || !gs.editor_manager->gizmo_category_visible("Lights") ||
      gs.editor_manager->current_play_state(gs) == editor_manager::play_state::playing)
    return nullptr;
  auto selection = gs.editor_manager->current_selection();
  object* obj = selection ? resolve_object(gs, *selection) : nullptr;
  if (!obj || in_locked_layer(*obj))
    return nullptr;
  auto* light = obj->component_as<light_component>();
  if (!light || (light->light_type().id != "Point"_key.id && light->light_type().id != "Directional"_key.id))
    return nullptr;
  if (light_out)
    *light_out = light;
  return obj;
}

view_2d light_gizmo_view(const view_2d& base, object& obj, const light_component& light) {
  view_2d view = object_view(base, obj);
  if (view.pitch == view_pitch::side) {
    if (light.light_type() == "Point"_key) {
      const light_placement place = light.placement(obj.world_transform());
      view.lift += place.height;
      view.stand = place.floor;
    } else {
      view.stand = obj.world_transform().apply({0.0f, 0.0f});
    }
  }
  return view;
}

/// @brief The direction the light gizmo of @p obj points in @p view (its
///        `light_gizmo_view()`): from the side, the turned direction the
///        lighting pass uses in the view plane.
vec2 light_forward(const view_2d& view, object& obj) {
  const vec2 forward = safe_normalized(obj.world_transform().apply_vector({0.0f, -1.0f}), {0.0f, -1.0f});
  return view.pitch == view_pitch::side ? view.turn_vector(forward) : forward;
}

spot_shape spot_shape_of(const view_2d& view, object& obj, const light_component& light) {
  const transform2d world = obj.world_transform();
  spot_shape shape;
  shape.center = light.placement(world).floor;
  shape.forward = light_forward(view, obj);
  shape.outer_radius = light.range();
  shape.inner_radius = light.inner_range();
  shape.outer_angle = light.outer_angle();
  shape.inner_angle = light.inner_angle();
  return shape;
}

sun_shape sun_shape_of(const view_2d& view, object& obj, const light_component& light) {
  const transform2d world = obj.world_transform();
  sun_shape shape;
  shape.origin = world.apply({0.0f, 0.0f});
  shape.forward = light_forward(view, obj);
  shape.elevation = std::clamp(light.elevation_radians() * (180.0f / kPi), 0.0f, 90.0f);
  return shape;
}

/// @brief The part of the circle arc around @p center (world units) from
///        @p from_deg to @p to_deg off @p forward, as screen points.
void arc_points(std::vector<ImVec2>& out, const view_2d& view, vec2 center, vec2 forward, float radius, float from_deg,
    float to_deg) {
  const int segments = std::max(8, static_cast<int>(std::abs(to_deg - from_deg) / 6.0f));
  for (int i = 0; i <= segments; ++i) {
    const float a = (from_deg + (to_deg - from_deg) * float(i) / float(segments)) * (kPi / 180.0f);
    const float c = std::cos(a), sn = std::sin(a);
    const vec2 dir{forward.x * c - forward.y * sn, forward.x * sn + forward.y * c};
    out.push_back(to_im(view.to_screen(center + dir * radius)));
  }
}

void draw_light_handle(ImDrawList* dl, ImVec2 at, ImU32 color, bool active) {
  dl->AddCircleFilled(at, kLightHandleSize, active ? kGizmoActiveColor : IM_COL32(255, 255, 255, 255));
  dl->AddCircle(at, kLightHandleSize, color, 0, 2.0f);
}

void draw_spot_gizmo(ImDrawList* dl, const view_2d& view, const spot_shape& s, light_part active) {
  const float min_offset = kLightMinHandleOffset / view.zoom;
  std::vector<ImVec2> pts;
  auto polyline = [&](ImU32 color, float thickness) {
    dl->AddPolyline(pts.data(), static_cast<int>(pts.size()), color, ImDrawFlags_None, thickness);
    pts.clear();
  };
  auto line = [&](vec2 from, vec2 to, ImU32 color) {
    dl->AddLine(to_im(view.to_screen(from)), to_im(view.to_screen(to)), color, 1.5f);
  };
  const bool spot = s.outer_angle < 359.99f;
  const float half_outer = s.outer_angle * 0.5f;
  const float half_inner = s.inner_angle * 0.5f;
  const float inner_radius = std::min(s.inner_radius, s.outer_radius);
  if (!spot) {
    arc_points(pts, view, s.center, s.forward, s.outer_radius, 0.0f, 360.0f);
    polyline(kLightOuterColor, 2.0f);
    if (inner_radius > 0.0f) {
      arc_points(pts, view, s.center, s.forward, inner_radius, 0.0f, 360.0f);
      polyline(kLightInnerColor, 1.5f);
    }
  } else {
    arc_points(pts, view, s.center, s.forward, s.outer_radius, -half_outer, half_outer);
    polyline(kLightOuterColor, 2.0f);
    if (inner_radius > 0.0f) {
      arc_points(pts, view, s.center, s.forward, inner_radius, -half_outer, half_outer);
      polyline(kLightInnerColor, 1.5f);
    }
    for (float side : {-1.0f, 1.0f}) {
      const float radians = side * half_outer * (kPi / 180.0f);
      const vec2 edge{s.forward.x * std::cos(radians) - s.forward.y * std::sin(radians),
          s.forward.x * std::sin(radians) + s.forward.y * std::cos(radians)};
      line(s.center, s.center + edge * s.outer_radius, kLightOuterColor);
      const float inner_radians = side * half_inner * (kPi / 180.0f);
      const vec2 inner_edge{s.forward.x * std::cos(inner_radians) - s.forward.y * std::sin(inner_radians),
          s.forward.x * std::sin(inner_radians) + s.forward.y * std::cos(inner_radians)};
      line(s.center, s.center + inner_edge * s.outer_radius, kLightInnerColor);
    }
  }
  for (light_part part : {light_part::outer_radius, light_part::inner_radius, light_part::outer_angle, light_part::inner_angle})
    draw_light_handle(dl, to_im(view.to_screen(spot_handle_world(s, part, min_offset))),
        part == light_part::outer_radius || part == light_part::outer_angle ? kLightOuterColor : kLightInnerColor,
        active == part);
}

void draw_sun_gizmo(ImDrawList* dl, const view_2d& view, const sun_shape& s, light_part active) {
  const ImVec2 origin = to_im(view.to_screen(s.origin));
  const ImVec2 tip = to_im(view.to_screen(sun_aim_world(s, kSunAimLength / view.zoom)));
  dl->AddLine(origin, tip, kLightOuterColor, 2.5f);
  std::vector<ImVec2> pts;
  arc_points(pts, view, s.origin, s.forward, kSunElevationRadius / view.zoom, 0.0f, 90.0f);
  dl->AddPolyline(pts.data(), static_cast<int>(pts.size()), kLightInnerColor, ImDrawFlags_None, 1.5f);
  const ImVec2 elevation = to_im(view.to_screen(sun_elevation_world(s, kSunElevationRadius / view.zoom)));
  dl->AddLine(origin, elevation, kLightInnerColor, 1.5f);
  draw_light_handle(dl, tip, kLightOuterColor, active == light_part::aim);
  draw_light_handle(dl, elevation, kLightInnerColor, active == light_part::elevation);
  char label[32];
  std::snprintf(label, sizeof(label), "%.0f deg", s.elevation);
  dl->AddText(ImVec2(elevation.x + 9.0f, elevation.y - 7.0f), kLightOuterColor, label);
}

void draw_viewer_gizmo(ImDrawList* dl, const view_2d& view, layer& lyr, object& obj, const vision_component& viewer) {
  constexpr ImU32 kRangeColor = IM_COL32(120, 200, 255, 255);
  constexpr ImU32 kSeenColor = IM_COL32(120, 200, 255, 50);
  constexpr int kSegments = 96;
  vec2 offset{0.0f, 0.0f};
  if (const auto* pose = obj.component_as<pose_component>())
    offset = pose->sort_offset();
  const transform2d world = obj.world_transform();
  const vec2 at = world.apply(offset);
  const vec2 forward = safe_normalized(world.apply_vector({0.0f, -1.0f}), {0.0f, -1.0f});
  const float range = std::max(viewer.range(), 1.0f);
  const float fov = viewer.fov() * 0.017453292519943295f;
  const float heading = std::atan2(forward.y, forward.x);

  std::vector<occlusion::edge> edges;
  gather_occluder_edges(lyr, rect{{at.x - range, at.y - range}, {at.x + range, at.y + range}}, edges, 1,
      view.pitch == view_pitch::side ? 0 : storey_under(lyr, at, height_of(obj)).level);
  std::vector<occlusion::texel> row;
  if (!edges.empty())
    row = occlusion::build_point_row(edges, at, viewer.occlusion_mask(), 1.0f, 1024);

  std::vector<ImVec2> outline;
  outline.reserve(kSegments + 1);
  const ImVec2 centre = to_im(view.to_screen(at));
  ImVec2 previous{};
  for (int i = 0; i <= kSegments; ++i) {
    const float a = heading - fov * 0.5f + fov * static_cast<float>(i) / kSegments;
    const vec2 dir{std::cos(a), std::sin(a)};
    outline.push_back(to_im(view.to_screen(at + dir * range)));
    // How far the ray gets: the farthest point still in sight.
    float low = 0.0f, high = range;
    if (!row.empty()) {
      for (int step = 0; step < 10; ++step) {
        const float mid = (low + high) * 0.5f;
        (occlusion::point_visibility(row, at, at + dir * mid, 1.0f) >= 0.5f ? low : high) = mid;
      }
    } else {
      low = range;
    }
    const ImVec2 seen = to_im(view.to_screen(at + dir * low));
    if (i > 0)
      dl->AddTriangleFilled(centre, previous, seen, kSeenColor);
    previous = seen;
  }
  dl->AddPolyline(outline.data(), static_cast<int>(outline.size()), kRangeColor, ImDrawFlags_None, 1.5f);
  if (viewer.fov() < 360.0f) {
    dl->AddLine(centre, outline.front(), kRangeColor, 1.5f);
    dl->AddLine(centre, outline.back(), kRangeColor, 1.5f);
  }
  if (viewer.near_radius() > 0.0f) {
    outline.clear();
    arc_points(outline, view, at, forward, viewer.near_radius(), 0.0f, 360.0f);
    dl->AddPolyline(outline.data(), static_cast<int>(outline.size()), kRangeColor, ImDrawFlags_None, 1.0f);
  }
}

bool try_begin_light_drag(gizmo_drag_state& state, context& gs, const view_2d& base, ImVec2 mouse) {
  light_component* light = nullptr;
  object* obj = light_gizmo_target(gs, &light);
  if (!obj)
    return false;
  const view_2d view = light_gizmo_view(base, *obj, *light);
  const bool directional = light->light_type() == "Directional"_key;
  const spot_shape spot = directional ? spot_shape{} : spot_shape_of(view, *obj, *light);
  const sun_shape sun = directional ? sun_shape_of(view, *obj, *light) : sun_shape{};
  auto near_handle = [&](vec2 world) {
    const vec2 screen = view.to_screen(world);
    return std::hypot(screen.x - mouse.x, screen.y - mouse.y) <= kLightHandleHitRadius;
  };
  light_part picked = light_part::none;
  if (directional) {
    if (near_handle(sun_aim_world(sun, kSunAimLength / view.zoom)))
      picked = light_part::aim;
    else if (near_handle(sun_elevation_world(sun, kSunElevationRadius / view.zoom)))
      picked = light_part::elevation;
  } else {
    for (light_part part : {light_part::outer_radius, light_part::inner_radius, light_part::outer_angle, light_part::inner_angle})
      if (picked == light_part::none && near_handle(spot_handle_world(spot, part, kLightMinHandleOffset / view.zoom)))
        picked = part;
  }
  if (picked == light_part::none)
    return false;
  state.handle = gizmo_handle::light_edit;
  state.target = *gs.editor_manager->current_selection();
  state.light_handle = picked;
  state.spot_start = spot;
  state.sun_start = sun;
  for (int i = 0; i < 5; ++i)
    state.light_start_raw[i] = light->get_as<float>(key_t{kLightRawFields[i]}, kLightRawDefaults[i]);
  auto* pose = obj->component_as<pose_component>();
  state.light_start_rotation = pose ? pose->get_as<float>("rotation"_key, 0.0f) : 0.0f;
  state.start_mouse_world = pointer_on(view, to_vec(mouse));
  return true;
}

void update_light_drag(gizmo_drag_state& state, context& gs, const view_2d& base) {
  object* obj = resolve_object(gs, state.target);
  auto* light = obj ? obj->component_as<light_component>() : nullptr;
  if (!light) {
    state.handle = gizmo_handle::none;
    return;
  }
  const vec2 mouse = pointer_on(light_gizmo_view(base, *obj, *light), to_vec(ImGui::GetMousePos()));
  const bool snap = ImGui::GetIO().KeyCtrl;
  auto set = [&](const char* name, float value) { (*light)[key_t{name}] = value; };
  switch (state.light_handle) {
    case light_part::outer_radius:
    case light_part::inner_radius:
    case light_part::outer_angle:
    case light_part::inner_angle: {
      const spot_shape now = drag_spot_part(state.spot_start, state.light_handle, state.start_mouse_world, mouse, snap);
      set("range", now.outer_radius);
      set("inner_range", now.inner_radius);
      set("outer_angle", now.outer_angle);
      set("inner_angle", now.inner_angle);
      break;
    }
    case light_part::elevation:
      set("elevation", drag_sun_elevation(state.sun_start, mouse, snap));
      break;
    case light_part::aim: {
      float turn = sun_aim_turn(state.sun_start.origin, state.start_mouse_world, mouse);
      if (snap) {
        const float step = kLightAimSnapDegrees * (kPi / 180.0f);
        turn = snap_to_step(state.light_start_rotation + turn, step) - state.light_start_rotation;
      }
      if (auto* pose = obj->component_as<pose_component>())
        pose->set_rotation(state.light_start_rotation + turn);
      break;
    }
    case light_part::none:
      break;
  }
}

void commit_light_drag(gizmo_drag_state& state, context& gs) {
  state.handle = gizmo_handle::none;
  object* obj = resolve_object(gs, state.target);
  auto* light = obj ? obj->component_as<light_component>() : nullptr;
  if (!light || !gs.editor_manager)
    return;
  editor_manager& em = *gs.editor_manager;

  if (state.light_handle == light_part::aim) {
    auto* pose = obj->component_as<pose_component>();
    if (!pose)
      return;
    const float now = pose->get_as<float>("rotation"_key, 0.0f);
    if (!changed(now, state.light_start_rotation))
      return;
    dynamic new_p, old_p;
    new_p["radians"_key] = now;
    old_p["radians"_key] = state.light_start_rotation;
    em.execute(gs,
        std::make_unique<call_method_command>(state.target, "set_rotation"_key, std::move(new_p), "set_rotation"_key,
            std::move(old_p), "PoseComponent"_key));
    return;
  }

  float now[5];
  for (int i = 0; i < 5; ++i)
    now[i] = light->get_as<float>(key_t{kLightRawFields[i]}, kLightRawDefaults[i]);
  bool any = false;
  for (int i = 0; i < 5; ++i)
    any = any || changed(now[i], state.light_start_raw[i]);
  if (!any)
    return;
  // The commands record the pre-drag values as their undo state.
  for (int i = 0; i < 5; ++i)
    (*light)[key_t{kLightRawFields[i]}] = state.light_start_raw[i];
  const bool grouped = em.begin_group("Edit light");
  for (int i = 0; i < 5; ++i) {
    if (!changed(now[i], state.light_start_raw[i]))
      continue;
    dynamic value;
    value[key_t{kLightRawFields[i]}] = now[i];
    em.execute(gs,
        std::make_unique<set_field_command>(state.target, key_t{kLightRawFields[i]}, std::move(value), "LightComponent"_key));
  }
  if (grouped)
    em.end_group();
}

// ── Cull volume gizmo (spec/67_cull_volumes/DESIGN.md section 5) ────────────

constexpr ImU32 kCullExcludeColor = IM_COL32(255, 110, 110, 255);
constexpr ImU32 kCullIncludeColor = IM_COL32(110, 230, 140, 255);
/// The faces outlined at most, so that a box over a whole world stays cheap.
constexpr int kMaxHeldFaces = 4096;

cull_volume_component* cull_volume_of(object& obj) {
  return dynamic_cast<cull_volume_component*>(obj.find_component("CullVolumeComponent"_key));
}

object* cull_volume_gizmo_target(context& gs, cull_volume_component** volume_out) {
  if (volume_out)
    *volume_out = nullptr;
  if (!gs.editor_manager || !gs.editor_manager->gizmo_category_visible("Cull Volumes") ||
      gs.editor_manager->current_play_state(gs) == editor_manager::play_state::playing)
    return nullptr;
  auto selection = gs.editor_manager->current_selection();
  object* obj = selection ? resolve_object(gs, *selection) : nullptr;
  auto* volume = obj && !in_locked_layer(*obj) ? cull_volume_of(*obj) : nullptr;
  if (!volume)
    return nullptr;
  if (volume_out)
    *volume_out = volume;
  return obj;
}

/// @brief The view a volume's box is drawn and dragged in: its layer's.
view_2d cull_volume_view(const view_2d& base, object& obj) {
  const layer* lyr = owning_layer_of(obj);
  return lyr ? layer_view(base, *lyr) : base;
}

/// @brief Outlines the faces of @p sc's maps that @p volume holds.
void draw_held_faces(
    ImDrawList* dl, const view_2d& base, scene& sc, object& obj, const cull_volume_component& volume, ImU32 color) {
  cull_volume_set held{sc.cell_size()};
  held.add({volume.box(), false, 1.0f, volume.layer_only() ? owning_layer_of(obj) : nullptr});
  int left = kMaxHeldFaces;
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    const cull_volume_set volumes = held.for_layer(lyr);
    if (volumes.empty() || !lyr.visible())
      return;
    const view_2d view = layer_view(base, lyr);
    lyr.for_each_component<tilemap_component>("TilemapComponent"_key, [&](object& owner, tilemap_component& map) {
      if (map.tile_sprite())
        return;
      const map_cull cull = volumes.for_map(map);
      const tile_grid grid = map.grid(map.cached_tileset());
      const transform2d world = map.world_transform();
      const float unit = map.level_unit(), floor = placed_height(owner);
      const auto at = [&](vec2 local, float z) {
        const vec2 g = world.apply(local);
        return to_im(box_point_on_screen(view, {g.x, g.y, z}));
      };
      std::vector<face_ref> faces = map.faces();
      for (const int32_t level : map.block_levels())
        faces.push_back({tile_face::block, level});
      for (const face_ref face : faces) {
        const float z = floor + static_cast<float>(face.level) * unit;
        for (const tile_coord chunk : map.chunk_coords(std::nullopt, face)) {
          const int32_t* ids = left > 0 && cull.alpha_over(chunk, face) != 1.0f ? map.chunk_tiles(chunk, face) : nullptr;
          for (int32_t i = 0; ids && i < kTileChunkCells && left > 0; ++i) {
            const tile_coord cell{chunk.x * kTileChunkSize + i % kTileChunkSize,
                chunk.y * kTileChunkSize + i / kTileChunkSize};
            if (!ids[i] || cull.alpha(cell, face) == 1.0f)
              continue;
            --left;
            const rect r = grid.cell_bounds(cell);
            ImVec2 quad[4] = {at(r.min, z), at({r.max.x, r.min.y}, z), at(r.max, z), at({r.min.x, r.max.y}, z)};
            if (face.face == tile_face::block) { // its top
              quad[0] = at(r.min, z + unit);
              quad[1] = at({r.max.x, r.min.y}, z + unit);
              quad[2] = at(r.max, z + unit);
              quad[3] = at({r.min.x, r.max.y}, z + unit);
            } else if (!is_floor_like(face.face)) {
              const auto [from, to] = tile_face_segment(r, face.face);
              quad[0] = at(from, z + unit);
              quad[1] = at(to, z + unit);
              quad[2] = at(to, z);
              quad[3] = at(from, z);
            }
            dl->AddPolyline(quad, 4, color, ImDrawFlags_Closed, 1.0f);
          }
        }
      }
    });
  });
}

void draw_cull_volume_gizmo(ImDrawList* dl, const view_2d& base, scene& sc, object& obj,
    const cull_volume_component& volume, box_face active) {
  const ImU32 color = volume.includes() ? kCullIncludeColor : kCullExcludeColor;
  const cull_box box = volume.box();
  const view_2d view = cull_volume_view(base, obj);
  draw_held_faces(dl, base, sc, obj, volume, (color & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, 90));
  for (const auto& [from, to] : box_edges_on_screen(view, box))
    dl->AddLine(to_im(from), to_im(to), color, 2.0f);
  for (const box_face face : kBoxFaces)
    if (box_face_travel(view, box, face))
      draw_light_handle(dl, to_im(box_point_on_screen(view, box_face_centre(box, face))), color, active == face);
}

namespace {

std::vector<float> as_floats(const vec3& v) {
  return {v.x, v.y, v.z};
}

} // namespace

bool try_begin_cull_volume_drag(gizmo_drag_state& state, context& gs, const view_2d& base, ImVec2 mouse) {
  cull_volume_component* volume = nullptr;
  object* obj = cull_volume_gizmo_target(gs, &volume);
  if (!obj)
    return false;
  const view_2d view = cull_volume_view(base, *obj);
  const cull_box box = volume->box();
  float nearest = kLightHandleHitRadius;
  state.box_part = box_face::none;
  for (const box_face face : kBoxFaces) {
    const auto travel = box_face_travel(view, box, face);
    if (!travel)
      continue;
    const vec2 at = box_point_on_screen(view, box_face_centre(box, face));
    const float distance = std::hypot(at.x - mouse.x, at.y - mouse.y);
    if (distance < nearest) {
      nearest = distance;
      state.box_part = face;
      state.box_travel = *travel;
    }
  }
  if (state.box_part == box_face::none)
    return false;
  state.handle = gizmo_handle::cull_volume_edit;
  state.target = *gs.editor_manager->current_selection();
  state.box_start = box;
  state.box_start_size = volume->size();
  state.box_start_offset = volume->offset();
  state.start_mouse_screen = to_vec(mouse);
  return true;
}

void update_cull_volume_drag(gizmo_drag_state& state, context& gs) {
  object* obj = resolve_object(gs, state.target);
  auto* volume = obj ? cull_volume_of(*obj) : nullptr;
  if (!volume) {
    state.handle = gizmo_handle::none;
    return;
  }
  const vec2 moved = to_vec(ImGui::GetMousePos()) - state.start_mouse_screen;
  // What was only clicked never snaps.
  if (moved.x == 0.0f && moved.y == 0.0f)
    return;
  const bool snap = ImGui::GetIO().KeyCtrl || (gs.editor_manager && gs.editor_manager->snap_to_grid());
  const cull_box now = drag_box_face(
      state.box_start, state.box_part, box_drag_amount(state.box_travel, moved), snap ? grid_cell_of(*obj) : 0.0f);
  // The box is centred on the object in x and y and stands on it in z.
  const vec3 from = state.box_start_offset;
  const cull_box& was = state.box_start;
  (*volume)["size"_key] = as_floats(now.max - now.min);
  (*volume)["offset"_key] = as_floats({from.x + (now.min.x + now.max.x - was.min.x - was.max.x) * 0.5f,
      from.y + (now.min.y + now.max.y - was.min.y - was.max.y) * 0.5f, from.z + now.min.z - was.min.z});
}

void commit_cull_volume_drag(gizmo_drag_state& state, context& gs) {
  state.handle = gizmo_handle::none;
  object* obj = resolve_object(gs, state.target);
  auto* volume = obj ? cull_volume_of(*obj) : nullptr;
  if (!volume || !gs.editor_manager)
    return;
  editor_manager& em = *gs.editor_manager;
  const vec3 size = volume->size(), offset = volume->offset();
  const auto differs = [](const vec3& a, const vec3& b) {
    return changed(a.x, b.x) || changed(a.y, b.y) || changed(a.z, b.z);
  };
  const bool resized = differs(size, state.box_start_size), moved = differs(offset, state.box_start_offset);
  // The commands record the pre-drag values as their undo state.
  (*volume)["size"_key] = as_floats(state.box_start_size);
  (*volume)["offset"_key] = as_floats(state.box_start_offset);
  if (!resized && !moved)
    return;
  const bool grouped = em.begin_group("Edit cull volume");
  const auto set = [&](key_t name, const vec3& v) {
    dynamic value;
    value[name] = as_floats(v);
    em.execute(gs, std::make_unique<set_field_command>(state.target, name, std::move(value), "CullVolumeComponent"_key));
  };
  if (resized)
    set("size"_key, size);
  if (moved)
    set("offset"_key, offset);
  if (grouped)
    em.end_group();
}

// ── Click-to-select ──────────────────────────────────────────────────────

void click_select(context& gs, const object_ref& ref) {
  const ImGuiIO& io = ImGui::GetIO();
  if (io.KeyCtrl || io.KeyShift)
    gs.editor_manager->toggle_selection(ref);
  else if (!gs.editor_manager->is_selected(ref))
    gs.editor_manager->select(ref);
}

} // namespace bdg::genie::viewport

#endif // GENIE_PLAYER_ONLY

#endif // WISH_IMGUI_ENABLED
