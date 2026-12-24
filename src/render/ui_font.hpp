// MIT License © 2026 Binary Dice Games
/**
 * @file ui_font.hpp
 * @brief The UI's default font: wish's embedded `fonts/default.ttf`.
 */
#pragma once

struct ImFont;

namespace bdg::genie {

/// @brief Add wish's embedded UI font (Google Sans) to the current ImGui
///        context's atlas. Called before any other font is added, it becomes
///        the default font.
///
/// Read straight from the archive compiled into the binary: renderers start
/// before any session exists, so there is no extracted `res/` folder yet.
/// @param size_px Font size in physical pixels.
/// @return The font; ImGui's built-in one if the embedded font is missing.
ImFont* add_ui_font(float size_px);

} // namespace bdg::genie
