// MIT License © 2026 Binary Dice Games
/**
 * @file curve_overlay.cpp
 * @brief The CurveEditor widget.
 */
#include "src/imgui/viewport_editor.hpp"
#include "src/animation/property_animation_manager.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/navigation/nav_manager.hpp"
#include "src/particle/particle_emitter_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/server/genie_context.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/editor/editor_command.hpp"
#include "src/editor/prefab_commands.hpp"
#include "src/editor/scene_path.hpp"
#include "src/editor/sketch_tool.hpp"
#endif

#include <imgui.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#ifdef WISH_IMGUI_ENABLED

#ifndef GENIE_PLAYER_ONLY

namespace bdg::genie {

using namespace bdg::bison;
namespace wish = bdg::wish;
using namespace viewport;

// (g), spec/19_particles/DESIGN.md) ───────────────────────────────────────────
//
// Structurally mirrors the transform gizmo just above: a per-node
// bison::userdata drag state, live no-undo feedback while dragging, one
// set_field_command commit on release. v1 scope is value-only dragging (a
// keyframe's time stays fixed as authored) -- see render_curve_editor()'s
// own doc comment (genie_ui_renderer.hpp) for why.

constexpr float kCurveNodeRadius = 4.0f;
constexpr float kCurveNodeHitRadius = 6.0f;

/// @brief Per-node drag state for one CurveEditor -- mirrors
///        gizmo_drag_state/gizmo_state_for()'s exact "transient, node-scoped,
///        never a serialized field" convention.
class curve_drag_state : public bison::userdata {
 public:
  bool dragging = false;
  int32_t keyframe_index = -1;
  int32_t channel_index = -1; ///< Which value channel (0-based, excludes time).
  object_ref target{};        ///< Captured at drag-begin from current_selection().
  key_t component_class{};
  key_t field_name{};
  float start_value = 0.0f; ///< This channel's value at drag start.
};

curve_drag_state& curve_state_for(const wish::ui_element& node) {
  auto state = std::dynamic_pointer_cast<curve_drag_state>(node.getUserdata());
  if (!state) {
    state = std::make_shared<curve_drag_state>();
    const_cast<wish::ui_element&>(node).setUserdata(state);
  }
  return *state;
}

/// @brief A small, fixed per-channel color palette: a single-channel curve
///        (`"frame_curve"`) gets a neutral gray/white node; a 4-channel
///        curve (`"tint_curve"`) gets R/G/B/A-tinted nodes so its 4
///        overlaid curves stay visually distinguishable.
ImU32 curve_channel_color(int32_t value_components, int32_t channel) {
  if (value_components <= 1)
    return IM_COL32(220, 220, 220, 255);
  static constexpr ImU32 kPalette[4] = {
      IM_COL32(230, 80, 80, 255),   // r
      IM_COL32(80, 200, 100, 255),  // g
      IM_COL32(100, 140, 230, 255), // b
      IM_COL32(220, 220, 220, 255), // a
  };
  return kPalette[std::clamp(channel, 0, 3)];
}

void render_curve_editor(wish::imgui_renderer&, const wish::ui_element& node, const wish::context& s) {
  const auto& gs = static_cast<const context&>(s);
  auto& mut_gs = const_cast<context&>(gs);

  float width = node.get_as<float>("width"_key, 240.0f);
  float height = node.get_as<float>("height"_key, 120.0f);
  if (width <= 0.0f || height <= 0.0f) {
    ImGui::Dummy(ImVec2(width, height));
    return;
  }

  int32_t value_components = std::max(node.get_as<int32_t>("value_components"_key, 1), 1);
  auto stride = static_cast<size_t>(std::max(node.get_as<int32_t>("stride"_key, value_components + 1), value_components + 1));
  key_t interpolation = node.get_as<key_t>("interpolation"_key, "Linear"_key);
  float domain_max = std::max(node.get_as<float>("domain_max"_key, 5.0f), 1e-3f);
  float value_min = node.get_as<float>("value_min"_key, 0.0f);
  float value_max = node.get_as<float>("value_max"_key, 1.0f);
  if (value_max <= value_min)
    value_max = value_min + 1.0f;

  ImGui::Dummy(ImVec2(width, height));
  ImVec2 origin = ImGui::GetItemRectMin();

  auto time_to_x = [&](float t) { return origin.x + (t / domain_max) * width; };
  auto value_to_y = [&](float v) { return origin.y + height - ((v - value_min) / (value_max - value_min)) * height; };
  auto y_to_value = [&](float y) {
    float f = (origin.y + height - y) / height;
    return value_min + std::clamp(f, 0.0f, 1.0f) * (value_max - value_min);
  };

  std::vector<float> keyframes = node.get_as<std::vector<float>>("keyframes"_key, {});
  size_t count = keyframes.size() / stride;

  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(origin, ImVec2(origin.x + width, origin.y + height), true);
  dl->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + height), IM_COL32(30, 30, 30, 200));

  for (int32_t c = 0; c < value_components; ++c) {
    ImU32 color = curve_channel_color(value_components, c);
    ImVec2 prev{};
    bool have_prev = false;
    for (size_t i = 0; i < count; ++i) {
      float t = keyframes[i * stride];
      float v = keyframes[i * stride + 1 + static_cast<size_t>(c)];
      ImVec2 p{time_to_x(t), value_to_y(v)};
      if (have_prev) {
        if (interpolation.id == "Step"_key.id) {
          ImVec2 corner{p.x, prev.y};
          dl->AddLine(prev, corner, color, 1.5f);
          dl->AddLine(corner, p, color, 1.5f);
        } else {
          dl->AddLine(prev, p, color, 1.5f);
        }
      }
      dl->AddCircleFilled(p, kCurveNodeRadius, color);
      prev = p;
      have_prev = true;
    }
  }
  dl->PopClipRect();

  curve_drag_state& state = curve_state_for(node);

  // Continue (or end) an in-progress drag before hit-testing a new one --
  // same ordering reason draw_and_handle_gizmo()'s own step 1/3 split gives.
  if (state.dragging) {
    size_t idx = static_cast<size_t>(state.keyframe_index) * stride + 1 + static_cast<size_t>(state.channel_index);
    if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      if (idx < keyframes.size()) {
        keyframes[idx] = y_to_value(ImGui::GetMousePos().y);
        const_cast<wish::ui_element&>(node)["keyframes"_key] = keyframes;
      }
    }
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
      state.dragging = false; // Reset first -- an early return below must not wedge the drag open.
      float final_value = idx < keyframes.size() ? keyframes[idx] : state.start_value;
      if (changed(final_value, state.start_value) && gs.editor_manager) {
        object* obj = resolve_object(mut_gs, state.target);
        bool target_exists = obj != nullptr;
        if (obj && state.component_class.id != 0)
          target_exists = obj->find_component(state.component_class) != nullptr;
        if (target_exists) {
          dynamic new_value;
          new_value[state.field_name] = keyframes;
          auto component_class =
              state.component_class.id != 0 ? std::optional<key_t>(state.component_class) : std::nullopt;
          auto cmd = std::make_unique<set_field_command>(
              state.target, state.field_name, std::move(new_value), component_class);
          mut_gs.editor_manager->execute(mut_gs, std::move(cmd));
        }
      }
    }
    return;
  }

  if (!ImGui::IsItemHovered() || !gs.editor_manager)
    return;
  const ImVec2 mouse = ImGui::GetMousePos();
  // The Inspector's object, which its lock keeps apart from the selection.
  const auto shown_target = [&]() -> std::optional<object_ref> {
    auto target = gs.editor_manager->current_selection();
    if (const key_t shown = node.get_as<key_t>("target_object"_key, key_t{0U}); target && shown.id != 0U)
      target->object_id = shown;
    return target;
  };
  const auto set_keys = [&](std::vector<float> keys) {
    const auto target = shown_target();
    if (!target)
      return;
    const_cast<wish::ui_element&>(node)["keyframes"_key] = keys;
    const key_t name = node.get_as<key_t>("target_field"_key, key_t{0U});
    dynamic value;
    value[name] = std::move(keys);
    mut_gs.editor_manager->execute(mut_gs,
        std::make_unique<set_field_command>(
            *target, name, std::move(value), node.get_as<key_t>("target_component_class"_key, key_t{0U})));
  };
  const auto key_at_mouse = [&]() -> std::optional<size_t> {
    for (size_t i = 0; i < count; ++i)
      for (size_t c = 0; c < static_cast<size_t>(value_components); ++c) {
        const float dx = mouse.x - time_to_x(keyframes[i * stride]);
        const float dy = mouse.y - value_to_y(keyframes[i * stride + 1 + c]);
        if (dx * dx + dy * dy <= kCurveNodeHitRadius * kCurveNodeHitRadius)
          return i;
      }
    return std::nullopt;
  };
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal))
    ImGui::SetTooltip("Double-click: add a key. Alt+click: remove one. Drag: change its value.");

  if (ImGui::GetIO().KeyAlt && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    if (const auto at = key_at_mouse()) {
      const auto first = keyframes.begin() + static_cast<std::ptrdiff_t>(*at * stride);
      keyframes.erase(first, first + static_cast<std::ptrdiff_t>(stride));
      set_keys(std::move(keyframes));
    }
    return;
  }
  if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left) && !key_at_mouse()) {
    const float t = std::clamp((mouse.x - origin.x) / width, 0.0f, 1.0f) * domain_max;
    size_t at = 0;
    while (at < count && keyframes[at * stride] <= t)
      ++at;
    std::vector<float> key(stride, 1.0f);
    key[0] = t;
    if (value_components == 1) {
      key[1] = y_to_value(mouse.y);
    } else if (count > 0) { // several channels: what the curve is there now
      const size_t before = at > 0 ? at - 1 : 0, after = std::min(at, count - 1);
      const float from = keyframes[before * stride], span = keyframes[after * stride] - from;
      const float f = span > 0.0f ? std::clamp((t - from) / span, 0.0f, 1.0f) : 0.0f;
      for (size_t c = 1; c < stride; ++c)
        key[c] = keyframes[before * stride + c] * (1.0f - f) + keyframes[after * stride + c] * f;
    }
    keyframes.insert(keyframes.begin() + static_cast<std::ptrdiff_t>(at * stride), key.begin(), key.end());
    set_keys(std::move(keyframes));
    return;
  }

  if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
    for (int32_t c = 0; c < value_components && !state.dragging; ++c) {
      for (size_t i = 0; i < count; ++i) {
        float t = keyframes[i * stride];
        float v = keyframes[i * stride + 1 + static_cast<size_t>(c)];
        ImVec2 p{time_to_x(t), value_to_y(v)};
        float dx = mouse.x - p.x;
        float dy = mouse.y - p.y;
        if (dx * dx + dy * dy > kCurveNodeHitRadius * kCurveNodeHitRadius)
          continue;
        const auto selection = shown_target();
        if (!selection)
          break;
        state.dragging = true;
        state.keyframe_index = static_cast<int32_t>(i);
        state.channel_index = c;
        state.target = *selection;
        state.component_class = node.get_as<key_t>("target_component_class"_key, key_t{0U});
        state.field_name = node.get_as<key_t>("target_field"_key, key_t{0U});
        state.start_value = v;
        break;
      }
    }
  }
}

} // namespace bdg::genie

#endif // GENIE_PLAYER_ONLY

#endif // WISH_IMGUI_ENABLED
