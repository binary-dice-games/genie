// MIT License © 2026 Binary Dice Games
/**
 * @file alpha_trace.hpp
 * @brief Traces the outline of an image's opaque pixels into a polygon, for
 *        the sprite editor's "Trace alpha" button that writes an atlas
 *        image's light occluder (spec/50_light_occlusion/DESIGN.md section
 *        3.2.1).
 */
#pragma once

#include "src/math/vec2.hpp"

#include <cstdint>
#include <vector>

namespace bdg::genie {

/**
 * @brief The outer contour of the largest opaque region of an RGBA image.
 *
 * A pixel is opaque when its alpha is at least @p threshold (0-1) of 255.
 * The staircase boundary of the region is simplified with Douglas-Peucker
 * so no vertex of the staircase is farther than @p tolerance pixels from
 * the result. Holes and smaller regions are ignored.
 * @param rgba       `width * height * 4` bytes, tightly packed, +y down.
 * @param stride     Bytes per row (`width * 4` for a tight image).
 * @return Corner points in image pixels, clockwise on screen; empty when no
 *         pixel is opaque or the result has fewer than 3 points.
 */
std::vector<vec2> trace_alpha(
    const uint8_t* rgba, int width, int height, int stride, float threshold = 0.5f, float tolerance = 1.5f);

} // namespace bdg::genie
