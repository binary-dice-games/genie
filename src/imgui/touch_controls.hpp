// MIT License © 2026 Binary Dice Games
/**
 * @file touch_controls.hpp
 * @brief Draws the on-screen sticks and buttons (src/input/touch_overlay.hpp)
 *        over a Game view.
 */
#pragma once

#include "src/game_ui/ui_layout.hpp"
#include "src/imgui/viewport_common.hpp"

#ifdef WISH_IMGUI_ENABLED

namespace bdg::genie::viewport {

/**
 * @brief Draw @p gs's touch controls over the last ImGui item, a Game view,
 *        and tell the overlay where it is.
 *
 * Nothing shows, and nothing can be touched, while the game does not run, a
 * menu panel is open, a gamepad is in use (and no player has the touch
 * screen) or a script hid the controls. A control also hides while the action
 * map of its action is disabled.
 * @param insets  The view's unsafe edges (notches): left, top, right, bottom, in window
 *                pixels.
 */
void draw_touch_controls(const context& gs, const ui::edges4& insets);

} // namespace bdg::genie::viewport

#endif // WISH_IMGUI_ENABLED
