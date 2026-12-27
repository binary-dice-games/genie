// MIT License © 2026 Binary Dice Games
/**
 * @file fullscreen_quad.hpp
 * @brief The quad every full-screen pass draws (lighting, blur, post).
 */
#pragma once

#include <cstdint>

namespace bdg::genie {

/// Clip-space position and uv, no per-object data.
struct fullscreen_vertex {
  float x, y, u, v;
};

/// v = 0 is the screen's top row on every backend
/// (spec/07_rendering/DESIGN.md "Clip-space orientation").
inline constexpr fullscreen_vertex kFullscreenQuad[4] = {
    {-1.0f, -1.0f, 0.0f, 0.0f},
    {1.0f, -1.0f, 1.0f, 0.0f},
    {1.0f, 1.0f, 1.0f, 1.0f},
    {-1.0f, 1.0f, 0.0f, 1.0f},
};
inline constexpr uint16_t kFullscreenIndices[6] = {0, 1, 2, 0, 2, 3};

} // namespace bdg::genie
