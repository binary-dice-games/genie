// MIT License © 2026 Binary Dice Games
/**
 * @file sketch_rough.hpp
 * @brief Rough.js-style hand-drawn geometry generator
 *        (spec/32_sketch_layer/DESIGN.md section 5.2): seeded jittered lines,
 *        hachure fills clipped to polygons, Chaikin smoothing and polygon
 *        triangulation. Pure C++, deterministic for a given seed.
 */
#pragma once

#include "src/math/vec2.hpp"

#include <cstdint>
#include <vector>

namespace bdg::genie {

/// @brief Jitter amplitude multiplier for a roughness level (0 Architect,
///        1 Artist, 2 Cartoonist). Architect is exactly 0.
float rough_amplitude(int roughness);

/// @brief One hand-drawn pass along segment a-b: the segment is subdivided,
///        interior points are displaced perpendicular to it (at most
///        `amplitude * clamp(length * 0.03, 0.4, 3)` units) and the ends are
///        nudged. With amplitude 0 returns exactly `{a, b}`.
std::vector<vec2> rough_line(vec2 a, vec2 b, int roughness, std::uint32_t seed);

/// @brief Two overlapping rough passes along a-b (the sketchy double stroke),
///        as two separate polylines. Architect yields one exact pass.
std::vector<std::vector<vec2>> rough_double_line(vec2 a, vec2 b, int roughness, std::uint32_t seed);

/// @brief Rough strokes for an open or closed polyline: every segment
///        double-stroked. @p closed adds the closing segment.
std::vector<std::vector<vec2>> rough_polyline(
    const std::vector<vec2>& pts, bool closed, int roughness, std::uint32_t seed);

/// @brief Hachure strokes filling the union of @p rings (even-odd rule, so
///        holes stay empty): parallel lines at @p angle radians separated by
///        @p gap, each clipped to the polygon.
std::vector<std::pair<vec2, vec2>> hachure_lines(
    const std::vector<std::vector<vec2>>& rings, float angle, float gap);

/// @brief Triangles filling the union of @p rings (even-odd, holes stay empty)
///        as horizontal bands of height @p step: a robust fill for outlines
///        with holes that `triangulate()` (single ring) cannot take.
std::vector<vec2> scanline_fill(const std::vector<std::vector<vec2>>& rings, float step);

/// @brief Chaikin corner cutting, @p iterations rounds (closed or open).
std::vector<vec2> chaikin(const std::vector<vec2>& pts, bool closed, int iterations);

/// @brief Ear-clipping triangulation of a simple polygon (any winding).
///        Returns triangle corner triples (size multiple of 3); empty for
///        fewer than 3 points or a degenerate polygon.
std::vector<vec2> triangulate(const std::vector<vec2>& polygon);

} // namespace bdg::genie
