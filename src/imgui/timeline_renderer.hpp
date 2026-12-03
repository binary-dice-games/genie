// MIT License © 2026 Binary Dice Games
/**
 * @file timeline_renderer.hpp
 * @brief The `Timeline` UI element of the Animation panel: a track tree, a
 *        frame ruler and key diamonds
 *        (spec/37_animation_system/DESIGN.md section 7).
 */
#pragma once

#include <context/context.hpp>
#include <imgui/imgui_renderer.hpp>
#include <ui/ui_element.hpp>

namespace bdg::genie {

/// @brief Register the "Timeline" element in the "wish" bison namespace. Safe
///        to call more than once.
void register_timeline_element();

/// @brief Pixel metrics of the widget, relative to its top-left corner.
namespace timeline_metrics {
inline constexpr float kTreeWidth = 240.0f;   ///< Track names, left.
inline constexpr float kActionsWidth = 56.0f; ///< Per-track buttons, right.
inline constexpr float kRulerHeight = 24.0f;
inline constexpr float kRowHeight = 20.0f;    ///< Summary, group and track rows.
inline constexpr float kFooterHeight = 24.0f; ///< Scroll and zoom.
inline constexpr float kDefaultFrameWidth = 10.0f;
inline constexpr float kFrameZeroInset = 8.0f; ///< Left of frame 0's diamond.
} // namespace timeline_metrics

/**
 * @brief Draw and drive a `Timeline` over `context::animation_session`,
 *        filling the space left in its window.
 *
 * Rows: a summary of every key frame, then each target component with its
 * tracks (collapsible). Click or drag the ruler or empty space to scrub;
 * click a key to select it (Ctrl toggles; a summary or group key selects all
 * under it); drag selected keys to retime them; Shift-drag to box select.
 * Right-click for interpolation, copy, paste and delete. Each track row ends
 * with its interpolation and delete buttons. The wheel scrolls rows, Ctrl+
 * wheel zooms, Shift+wheel scrolls frames. The current frame is written back
 * to the panel's frame field (sibling `toolbar.frame` of the node's path).
 */
void render_timeline(bdg::wish::imgui_renderer& r, const bdg::wish::ui_element& node, const bdg::wish::context& s);

} // namespace bdg::genie
