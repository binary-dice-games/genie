// MIT License © 2026 Binary Dice Games
/**
 * @file window_scale.hpp
 * @brief Grow a new window by the UI scale, within its display.
 */
#pragma once

#include "src/imgui/ui_scale.hpp"

#include <SDL3/SDL_video.h>

#include <algorithm>

namespace bdg::genie {

/// @brief Resize @p window from @p width x @p height layout pixels to the
///        scaled size, no larger than its display's usable area (maximized
///        when that is what it takes). No-op at scale 1 or in fullscreen.
inline void scale_window(SDL_Window* window, int width, int height) {
  if (ui_scale() == 1.0f || (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN))
    return;
  const int w = static_cast<int>(static_cast<float>(width) * ui_scale());
  const int h = static_cast<int>(static_cast<float>(height) * ui_scale());
  SDL_Rect usable{};
  if (SDL_GetDisplayUsableBounds(SDL_GetDisplayForWindow(window), &usable) && (w >= usable.w || h >= usable.h)) {
    SDL_MaximizeWindow(window);
    return;
  }
  SDL_SetWindowSize(window, w, h);
  SDL_SetWindowPosition(window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
}

} // namespace bdg::genie
