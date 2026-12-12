// MIT License © 2026 Binary Dice Games
/// @file sdl3_window_video.cpp
/// @brief SDL3 window fullscreen/size/mode and safe-area helpers.
#include "src/render/sdl3_window_video.hpp"

#include "src/logging/genie_log.hpp"

#include <SDL3/SDL_video.h>

#include <string>

namespace bdg::genie {

void apply_window_video(SDL_Window* window, const video_request& request) {
  if (!window)
    return;
  auto check = [](bool ok, const char* what) {
    if (!ok)
      log_warning(kLogRendering, std::string("video settings: ") + what + " failed: " + SDL_GetError());
  };
  if (request.fullscreen_mode) {
    const display_mode& m = *request.fullscreen_mode;
    SDL_DisplayMode closest{};
    const SDL_DisplayID display = SDL_GetDisplayForWindow(window);
    if (display && SDL_GetClosestFullscreenDisplayMode(display, m.width, m.height, m.refresh_rate, true, &closest))
      check(SDL_SetWindowFullscreenMode(window, &closest), "SDL_SetWindowFullscreenMode");
    else
      log_warning(kLogRendering, "video settings: the display has no mode near " + format_display_mode(m));
  }
  if (request.window_size)
    check(SDL_SetWindowSize(window, request.window_size->width, request.window_size->height), "SDL_SetWindowSize");
  if (request.fullscreen)
    check(SDL_SetWindowFullscreen(window, *request.fullscreen), "SDL_SetWindowFullscreen");
}

std::vector<display_mode> window_display_modes(SDL_Window* window) {
  std::vector<display_mode> out;
  if (!window)
    return out;
  const SDL_DisplayID display = SDL_GetDisplayForWindow(window);
  if (!display)
    return out;
  int count = 0;
  SDL_DisplayMode** modes = SDL_GetFullscreenDisplayModes(display, &count);
  if (!modes)
    return out;
  for (int i = 0; i < count; ++i)
    if (modes[i])
      out.push_back({modes[i]->w, modes[i]->h, modes[i]->refresh_rate});
  SDL_free(modes);
  if (out.empty())
    if (const SDL_DisplayMode* desktop = SDL_GetDesktopDisplayMode(display))
      out.push_back({desktop->w, desktop->h, desktop->refresh_rate});
  return out;
}

std::optional<std::array<int, 4>> window_safe_area(SDL_Window* window) {
  SDL_Rect r{};
  if (!window || !SDL_GetWindowSafeArea(window, &r))
    return std::nullopt;
  return std::array<int, 4>{r.x, r.y, r.w, r.h};
}

} // namespace bdg::genie
