// MIT License © 2026 Binary Dice Games
/**
 * @file genie_theme.hpp
 * @brief genie's editor theme: a dark, Godot/Unity-like ImGui style
 *        registered with wish's theme registry as `"genie"`
 *        (spec/21_editor_ux/DESIGN.md section 10).
 */
#pragma once

struct ImGuiStyle;

namespace bdg::genie {

/// @brief Registry name of genie's editor theme.
inline constexpr const char* kGenieThemeName = "genie";

/// @brief Applies genie's editor style to @p dst (or the current style when
///        null): dark slate panels, a blue accent for selection/active
///        items/focused tabs, and compact rounded frames.
void style_colors_genie(ImGuiStyle* dst);

/// @brief Registers `"genie"` with wish's theme registry (idempotent).
///        Call before a server applies its default theme, e.g. together with
///        `wish::server::set_default_theme(kGenieThemeName)`.
void register_genie_theme();

} // namespace bdg::genie
