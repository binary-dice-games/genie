// MIT License © 2026 Binary Dice Games
/**
 * @file ui_component_icon.hpp
 * @brief The Inspector icon of a UI widget component.
 */
#pragma once

#include "src/editor/editor_icons.hpp"

#include <cctype>
#include <string>

namespace bdg::genie {

/// @brief The icon named after @p display_name ("UI Scroll View" ->
///        "ui_scroll_view"), the one the Create menu uses for that widget.
inline std::string ui_component_icon(const std::string& display_name) {
  std::string stem;
  for (char c : display_name)
    stem += c == ' ' ? '_' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return genie_icon(stem == "ui_toggle_group" ? "ui_radio_group" : stem);
}

} // namespace bdg::genie
