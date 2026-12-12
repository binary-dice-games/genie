// MIT License © 2026 Binary Dice Games
/**
 * @file sdl3_window_video.hpp
 * @brief SDL3 window helpers shared by `sdl3_gpu_renderer` and
 *        `sdl3_gl_renderer` for the player's video settings
 *        (spec/44_game_ui/DESIGN.md section 8.2). Vsync is backend-specific
 *        and handled by each renderer.
 */
#pragma once

#include "src/render/video_settings.hpp"

#include <array>
#include <optional>
#include <vector>

struct SDL_Window;

namespace bdg::genie {

/// @brief Applies @p request's fullscreen flag, windowed size and
///        fullscreen mode to @p window (the closest mode the display has;
///        no fullscreen mode = desktop fullscreen). Failures are logged.
void apply_window_video(SDL_Window* window, const video_request& request);

/// @brief @p window's display's fullscreen modes, largest first.
std::vector<display_mode> window_display_modes(SDL_Window* window);

/// @brief @p window's safe area (x, y, width, height in window
///        coordinates), or nullopt when SDL cannot report it.
std::optional<std::array<int, 4>> window_safe_area(SDL_Window* window);

} // namespace bdg::genie
