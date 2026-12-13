// MIT License © 2026 Binary Dice Games
/**
 * @file window_icon.hpp
 * @brief genie's application icon on an SDL window.
 */
#pragma once

struct SDL_Window;

namespace bdg::genie {

/// @brief Give @p window genie's icon (embedded from
///        resources/embedded/app/genie_icon.png).
/// @return false if the platform refused it (some have no window icons) or it
///         could not be decoded; the window keeps the platform's default.
bool set_genie_window_icon(SDL_Window* window);

} // namespace bdg::genie
