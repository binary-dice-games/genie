// MIT License © 2026 Binary Dice Games
/// @file touch_controls.cpp
#include "src/imgui/touch_controls.hpp"

#include "src/game_ui/ui_manager.hpp"
#include "src/input/input_manager.hpp"
#include "src/input/touch_overlay.hpp"
#include "src/server/genie_context.hpp"

#include <imgui.h>

#include <algorithm>
#include <cstddef>

#ifdef WISH_IMGUI_ENABLED

namespace bdg::genie::viewport {

namespace {

ImU32 white(float alpha) {
  return ImGui::ColorConvertFloat4ToU32(ImVec4(1.0f, 1.0f, 1.0f, std::clamp(alpha, 0.0f, 1.0f)));
}
ImU32 black(float alpha) {
  return ImGui::ColorConvertFloat4ToU32(ImVec4(0.0f, 0.0f, 0.0f, std::clamp(alpha, 0.0f, 1.0f)));
}

/// A disc with a rim, seen on bright and dark scenes alike.
void draw_disc(ImDrawList& dl, ImVec2 center, float radius, float alpha, bool filled) {
  dl.AddCircleFilled(center, radius, filled ? white(alpha) : black(alpha * 0.6f));
  dl.AddCircle(center, radius, white(alpha * 1.6f), 0, std::max(1.5f, radius * 0.04f));
}

} // namespace

void draw_touch_controls(const context& gs, const ui::edges4& insets) {
  if (!gs.input_manager || gs.simulation_now() != context::simulation_state::running)
    return;
  const std::shared_ptr<touch_overlay>& overlay = gs.input_manager->get_touch_overlay();
  if (!overlay || !gs.input_manager->touch_controls_visible() || gs.input_manager->captured() ||
      (gs.input_manager->last_device() == input_device::gamepad && !gs.input_manager->touch_has_player()) ||
      (gs.ui_manager && gs.ui_manager->top_panel() != 0))
    return;

  const ImGuiViewport* main = ImGui::GetMainViewport();
  const ImVec2 lo = ImGui::GetItemRectMin(), hi = ImGui::GetItemRectMax();
  touch_view view;
  view.window = {main->Size.x, main->Size.y};
  view.area = {{lo.x - main->Pos.x + insets[0], lo.y - main->Pos.y + insets[1]},
      {hi.x - main->Pos.x - insets[2], hi.y - main->Pos.y - insets[3]}};
  if (view.area.max.x <= view.area.min.x || view.area.max.y <= view.area.min.y)
    return;
  overlay->set_view(view);

  ImDrawList& dl = *ImGui::GetWindowDrawList();
  dl.PushClipRect(lo, hi, true);
  const auto& controls = overlay->controls();
  for (size_t i = 0; i < controls.size(); ++i) {
    const bool shown = gs.input_manager->has_enabled_action(controls[i].action);
    overlay->set_shown(i, shown);
    if (!shown)
      continue;
    const touch_overlay::placed at = overlay->place(i);
    const ImVec2 center{main->Pos.x + at.center.x, main->Pos.y + at.center.y};
    const float alpha = overlay->opacity();
    if (controls[i].stick) {
      draw_disc(dl, center, at.radius, alpha, false);
      const float travel = at.radius * 0.6f;
      draw_disc(dl, ImVec2(center.x + at.knob.x * travel, center.y + at.knob.y * travel), at.radius * 0.42f,
          at.held ? alpha * 1.6f : alpha, true);
      continue;
    }
    draw_disc(dl, center, at.radius, at.held ? alpha * 1.6f : alpha, at.held);
    if (const std::string& label = controls[i].label; !label.empty()) {
      ImFont* font = ImGui::GetFont();
      float size = at.radius * 0.9f;
      ImVec2 extent = font->CalcTextSizeA(size, 1e6f, 0.0f, label.c_str());
      if (extent.x > at.radius * 1.5f) { // a word: shrink it to fit
        const float fit = at.radius * 1.5f / extent.x;
        size *= fit;
        extent = ImVec2(extent.x * fit, extent.y * fit);
      }
      dl.AddText(font, size, ImVec2(center.x - extent.x * 0.5f, center.y - extent.y * 0.5f),
          at.held ? black(alpha * 2.4f) : white(alpha * 2.4f), label.c_str());
    }
  }
  dl.PopClipRect();
}

} // namespace bdg::genie::viewport

#endif // WISH_IMGUI_ENABLED
