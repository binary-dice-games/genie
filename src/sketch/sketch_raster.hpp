// MIT License © 2026 Binary Dice Games
/**
 * @file sketch_raster.hpp
 * @brief CPU rasterizer for sketch primitives
 *        (spec/32_sketch_layer/DESIGN.md decision D4): turns the same
 *        `sketch_prim` list the editor overlay draws into an RGBA image, with
 *        no window or GPU, for the agent's `get_sketch_image`.
 */
#pragma once

#include "src/math/color.hpp"
#include "src/math/rect.hpp"
#include "src/sketch/sketch_primitives.hpp"

#include <cstdint>
#include <filesystem>
#include <vector>

namespace bdg::genie {

/// @brief A tightly packed top-down RGBA8888 image.
struct raster_image {
  int width = 0;
  int height = 0;
  std::vector<std::uint8_t> rgba;
};

/// @brief Loads the TTF used for text primitives. Returns false if the file
///        cannot be read or parsed (text is then drawn as an underline).
bool sketch_raster_load_font(const std::filesystem::path& ttf);

/// @brief True once a font is loaded.
bool sketch_raster_has_font();

/**
 * @brief Rasterizes @p prims over the world rectangle @p world.
 * @param width_px Image width; the height follows the aspect ratio (each side
 *        capped at 4096 and at least 1).
 * @param background Straight-alpha clear color (e.g. opaque white, or fully
 *        transparent).
 * @note Strokes keep a minimum width of one pixel, like the overlay.
 */
raster_image rasterize_sketch(
    const std::vector<sketch_prim>& prims, const rect& world, int width_px, const color4& background);

} // namespace bdg::genie
