// MIT License © 2026 Binary Dice Games
/**
 * @file sketch_geometry.hpp
 * @brief Spatial queries over authored sketch shapes
 *        (spec/32_sketch_layer/DESIGN.md sections 2, 8): bounds, containment,
 *        distance, area, simplification and area sampling. Always exact
 *        authored geometry, never the roughened drawing.
 *
 * Pure C++ with no bison/wish dependency: `SketchElement` (src/scene) converts
 * itself to a `sketch_shape` for these queries.
 */
#pragma once

#include "src/math/rect.hpp"
#include "src/math/vec2.hpp"
#include "src/sketch/sketch_cells.hpp"

#include <cstdint>
#include <vector>

namespace bdg::genie {

/// @brief Kinds of sketch element (DESIGN 3.2).
enum class sketch_kind { Freehand, Line, Arrow, Rectangle, Ellipse, Polygon, CellShape, Text, Symbol };

/// @brief Plain geometric description of one sketch element, in world space.
struct sketch_shape {
  sketch_kind kind = sketch_kind::Rectangle;
  vec2 origin;         ///< World position (cell (0,0) corner for CellShape).
  float angle = 0.0f;  ///< Radians, counter-clockwise; ignored for CellShape.
  vec2 size;           ///< Local box (Rectangle/Ellipse/Text/Symbol).
  std::vector<vec2> points; ///< Local to origin (Freehand/Line/Arrow/Polygon).
  bool closed = false; ///< Polygon/Freehand closed (an area).
  float cell_size = 1.0f;   ///< CellShape only.
  cell_set cells;           ///< CellShape only.
};

/// @brief True if the shape encloses an area (`contains()` can be true).
bool is_area(const sketch_shape& s);

/// @brief World-space axis-aligned bounds. Empty shapes give a zero rect at origin.
rect shape_bounds(const sketch_shape& s);

/// @brief Center of `shape_bounds()`.
vec2 shape_center(const sketch_shape& s);

/// @brief Enclosed area in world units squared; 0 for open shapes.
/// For cell shapes `cell_count * cell_size^2`.
float shape_area(const sketch_shape& s);

/// @brief True if world @p point lies inside the shape. Open shapes (lines,
///        open freehand, arrows, text) never contain; Symbol and Text use
///        their box. Cell shapes test the cell, so holes are outside.
bool shape_contains(const sketch_shape& s, vec2 point);

/// @brief Distance from @p point to the shape's outline (0 when it lies on it);
///        for area shapes also 0 when inside.
float shape_distance(const sketch_shape& s, vec2 point);

/// @brief Distance from @p point to the shape's outline only (a point inside
///        a hollow shape is not 0): what click hit-testing of unfilled
///        shapes needs. Open shapes: distance to the polyline.
float shape_outline_distance(const sketch_shape& s, vec2 point);

/// @brief True if the shape's bounds overlap @p r (a cheap superset test used
///        by region filters).
bool shape_intersects(const sketch_shape& s, const rect& r);

/// @brief World-space outline rings: polygons for areas, one open polyline
///        for lines. Rectangles give 4 corners, ellipses 32 points; cell
///        shapes one ring per contour (see `shape_hole_flags`).
std::vector<std::vector<vec2>> shape_world_rings(const sketch_shape& s);

/// @brief Douglas-Peucker simplification keeping the endpoints; the result
///        has at most @p max_points points (tolerance grows until it fits).
std::vector<vec2> simplify_polyline(const std::vector<vec2>& pts, std::size_t max_points);

/// @brief Douglas-Peucker simplification with an explicit distance
///        tolerance (keeps the endpoints): thins dense pen input.
std::vector<vec2> simplify_polyline_tolerance(const std::vector<vec2>& pts, float tolerance);

/// @brief Up to @p count world points inside an area shape, deterministic for
///        a given @p seed, with pairwise distance >= @p min_spacing and at
///        least @p margin from the outline. Returns fewer points (never an
///        error) when the area cannot fit them; empty for non-area shapes.
std::vector<vec2> sample_points(const sketch_shape& s, int count, float min_spacing, float margin, std::uint32_t seed);

} // namespace bdg::genie
