// MIT License © 2026 Binary Dice Games
/// @file window_icon.cpp
/// @brief Implementation of window_icon.hpp.
#include "src/render/window_icon.hpp"

#include "genie_app_icon.h"

#include <SDL3/SDL.h>
#include <stb_image.h>

namespace bdg::genie {

bool set_genie_window_icon(SDL_Window* window) {
  const auto& entry = genie_app_icon[0];
  int width = 0;
  int height = 0;
  int channels = 0;
  stbi_uc* rgba =
      stbi_load_from_memory(entry.data, static_cast<int>(entry.size), &width, &height, &channels, STBI_rgb_alpha);
  if (!rgba)
    return false;
  bool ok = false;
  if (SDL_Surface* surface = SDL_CreateSurfaceFrom(width, height, SDL_PIXELFORMAT_RGBA32, rgba, width * 4)) {
    ok = SDL_SetWindowIcon(window, surface); // SDL keeps its own copy
    SDL_DestroySurface(surface);
  }
  stbi_image_free(rgba);
  return ok;
}

} // namespace bdg::genie
