// MIT License © 2026 Binary Dice Games
/**
 * @file png_encode.hpp
 * @brief genie::encode_png_rgba -- PNG encoding for renderer screenshots.
 */
#pragma once

#include <cstdint>
#include <vector>

namespace bdg::genie {

/**
 * @brief Encode a tightly packed, top-down RGBA8888 image as PNG.
 *
 * Wraps stb_image_write in its own translation unit, compiled with
 * `STB_IMAGE_WRITE_STATIC`, so genie never depends on (or collides with)
 * whichever other library in the final binary happens to define
 * `STB_IMAGE_WRITE_IMPLEMENTATION` (e.g. wish's `sdl3_renderer.cpp`).
 * @param rgba        `height` rows of `row_bytes` bytes each.
 * @param width       Image width in pixels.
 * @param height      Image height in pixels.
 * @param row_bytes   Stride between rows, at least `width * 4`.
 * @return The PNG file bytes, or empty on failure.
 */
std::vector<uint8_t>
encode_png_rgba(const uint8_t* rgba, int width, int height, int row_bytes);

} // namespace bdg::genie
