// MIT License © 2026 Binary Dice Games
/**
 * @file ui_scale.hpp
 * @brief The editor's DPI scale (spec/21_editor_ux): set by the renderer from
 *        the display, applied to the style, the fonts and fixed pixel sizes.
 */
#pragma once

#include "src/bison/bison_object.hpp"

#include <cstdlib>

namespace bdg::genie {

namespace detail {
inline bool ui_scaling = false;
inline float ui_scale_value = 1.0f;
inline int ui_font_size = 16;
} // namespace detail

/// @brief Follow the display's scale (the editor) or not (games, which lay
///        their own UI out). Call before the renderer starts.
inline void set_ui_scaling(bool enabled) {
  detail::ui_scaling = enabled;
  if (!enabled)
    detail::ui_scale_value = 1.0f;
}

/// @brief Physical pixels per layout pixel; 1 unless scaling is enabled.
inline float ui_scale() {
  return detail::ui_scale_value;
}

/// @brief @p layout_px in physical pixels.
inline float ui_px(float layout_px) {
  return layout_px * ui_scale();
}

/// @brief The renderer's font size, in layout pixels.
inline void set_ui_font_size(int size) {
  detail::ui_font_size = size;
}

/// @brief The height of a framed widget (input, button): the font plus the
///        theme's 4 px padding above and below.
inline float ui_frame_height() {
  return ui_px(static_cast<float>(detail::ui_font_size + 8));
}

/// @brief Record the display's scale once the window exists. The
///        `GENIE_UI_SCALE` environment variable overrides it.
inline void set_display_scale(float display_scale) {
  if (!detail::ui_scaling)
    return;
  float scale = display_scale;
  if (const char* forced = std::getenv("GENIE_UI_SCALE"))
    scale = static_cast<float>(std::atof(forced));
  detail::ui_scale_value = scale >= 0.5f && scale <= 8.0f ? scale : 1.0f;
}

/// @brief Scale a form element's fixed pixel sizes. Negative sizes ("fill")
///        and ratios (table columns under 1) stay as they are.
inline void scale_ui_sizes(bison::dynamic& element) {
  const float scale = ui_scale();
  if (scale == 1.0f)
    return;
  for (const char* name : {"width", "height", "init_width", "icon_size"}) {
    auto* value = element.findField(bison::key_t{bison::hash(name)});
    if (!value)
      continue;
    if (value->is<float>() && value->as<float>() > 1.0f)
      value->as<float>() *= scale;
    else if (value->is<int32_t>() && value->as<int32_t>() > 1)
      value->as<int32_t>() = static_cast<int32_t>(static_cast<float>(value->as<int32_t>()) * scale);
  }
}

} // namespace bdg::genie
