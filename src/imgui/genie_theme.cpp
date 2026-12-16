// MIT License © 2026 Binary Dice Games
/// @file genie_theme.cpp
/// @brief Implementation of genie_theme.hpp.
#include "src/imgui/ui_scale.hpp"
#include "src/imgui/genie_theme.hpp"

#ifdef WISH_IMGUI_ENABLED

#include <imgui/imgui_renderer.hpp>

#include <imgui.h>

namespace bdg::genie {

namespace {

constexpr ImVec4 rgb(int r, int g, int b, float a = 1.0f) {
  return ImVec4(float(r) / 255.0f, float(g) / 255.0f, float(b) / 255.0f, a);
}

} // namespace

void style_colors_genie(ImGuiStyle* dst) {
  ImGuiStyle& style = dst ? *dst : ImGui::GetStyle();
  if (ui_scale() != 1.0f) {
    // Start from unscaled sizes: this runs again on an already scaled style.
    const ImGuiStyle previous = style;
    style = ImGuiStyle();
    style.FontSizeBase = previous.FontSizeBase;
    style.FontScaleMain = previous.FontScaleMain;
    style.FontScaleDpi = previous.FontScaleDpi;
  }
  ImGui::StyleColorsDark(&style);

  style.WindowRounding = 4.0f;
  style.ChildRounding = 3.0f;
  style.FrameRounding = 3.0f;
  style.PopupRounding = 3.0f;
  style.GrabRounding = 3.0f;
  style.TabRounding = 3.0f;
  style.WindowPadding = ImVec2(8.0f, 8.0f);
  style.FramePadding = ImVec2(6.0f, 4.0f);
  style.ItemSpacing = ImVec2(6.0f, 4.0f);
  style.ItemInnerSpacing = ImVec2(4.0f, 4.0f);
  style.IndentSpacing = 16.0f;
  style.SelectableTextAlign = ImVec2(0.0f, 0.5f); // centred in a taller row
  style.WindowBorderSize = 1.0f;
  style.FrameBorderSize = 0.0f;
  style.TabBarBorderSize = 1.0f;

  const ImVec4 bg = rgb(33, 37, 43);
  const ImVec4 panel = rgb(40, 44, 52);
  const ImVec4 frame = rgb(26, 29, 34);
  const ImVec4 accent = rgb(71, 140, 191);
  const ImVec4 accent_hi = rgb(96, 163, 214);
  const ImVec4 hover = rgb(58, 64, 75);

  ImVec4* c = style.Colors;
  c[ImGuiCol_Text] = rgb(220, 223, 228);
  c[ImGuiCol_TextDisabled] = rgb(120, 126, 136);
  c[ImGuiCol_WindowBg] = panel;
  c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
  c[ImGuiCol_PopupBg] = rgb(30, 33, 39, 0.98f);
  c[ImGuiCol_Border] = rgb(20, 22, 26);
  c[ImGuiCol_FrameBg] = frame;
  c[ImGuiCol_FrameBgHovered] = rgb(36, 40, 47);
  c[ImGuiCol_FrameBgActive] = rgb(44, 49, 58);
  c[ImGuiCol_TitleBg] = bg;
  c[ImGuiCol_TitleBgActive] = bg;
  c[ImGuiCol_TitleBgCollapsed] = bg;
  c[ImGuiCol_MenuBarBg] = bg;
  c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
  c[ImGuiCol_CheckMark] = accent_hi;
  c[ImGuiCol_SliderGrab] = accent;
  c[ImGuiCol_SliderGrabActive] = accent_hi;
  c[ImGuiCol_Button] = rgb(52, 57, 67);
  c[ImGuiCol_ButtonHovered] = hover;
  c[ImGuiCol_ButtonActive] = accent;
  c[ImGuiCol_Header] = rgb(52, 57, 67);
  c[ImGuiCol_HeaderHovered] = hover;
  c[ImGuiCol_HeaderActive] = accent;
  c[ImGuiCol_Separator] = rgb(24, 26, 31);
  c[ImGuiCol_SeparatorHovered] = accent;
  c[ImGuiCol_SeparatorActive] = accent_hi;
  c[ImGuiCol_ResizeGrip] = ImVec4(0, 0, 0, 0);
  c[ImGuiCol_ResizeGripHovered] = accent;
  c[ImGuiCol_ResizeGripActive] = accent_hi;
  c[ImGuiCol_Tab] = bg;
  c[ImGuiCol_TabHovered] = hover;
  c[ImGuiCol_TabSelected] = panel;
  c[ImGuiCol_TabSelectedOverline] = accent;
  c[ImGuiCol_TabDimmed] = bg;
  c[ImGuiCol_TabDimmedSelected] = panel;
  c[ImGuiCol_TabDimmedSelectedOverline] = rgb(71, 140, 191, 0.5f);
  c[ImGuiCol_DockingPreview] = rgb(71, 140, 191, 0.7f);
  c[ImGuiCol_DockingEmptyBg] = rgb(24, 26, 31);
  c[ImGuiCol_TableHeaderBg] = bg;
  c[ImGuiCol_TableRowBgAlt] = rgb(255, 255, 255, 0.025f);
  c[ImGuiCol_TextSelectedBg] = rgb(71, 140, 191, 0.45f);
  c[ImGuiCol_NavCursor] = accent_hi;
  c[ImGuiCol_DragDropTarget] = accent_hi;
  if (ui_scale() != 1.0f)
    style.ScaleAllSizes(ui_scale());
}

void register_genie_theme() {
  static const bool registered = [] {
    wish::register_theme(kGenieThemeName, style_colors_genie, /*is_light=*/false, "Genie");
    return true;
  }();
  (void)registered;
}

} // namespace bdg::genie

#endif // WISH_IMGUI_ENABLED
