// MIT License © 2026 Binary Dice Games
/**
 * @file svg_shapes.hpp
 * @brief SVG parsing and flattening for sketch symbols
 *        (spec/32_sketch_layer/DESIGN.md section 5.3), on top of the vendored
 *        nanosvg. A symbol is flattened once into polylines with their fill and
 *        stroke colors; `build_svg_primitives()` then places it in a box and
 *        applies the hand-drawn look and an optional tint.
 */
#pragma once

#include "src/math/color.hpp"
#include "src/math/vec2.hpp"
#include "src/sketch/sketch_primitives.hpp"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace bdg::genie {

/// @brief Limits on a symbol SVG (DESIGN 3.4).
struct svg_limits {
  static constexpr std::size_t kMaxBytes = 256 * 1024;
  static constexpr std::size_t kMaxSegments = 2000;
};

/// @brief One flattened subpath.
struct svg_path {
  std::vector<vec2> points;
  bool closed = false;
};

/// @brief One SVG shape: its subpaths and paint.
struct svg_shape {
  std::vector<svg_path> paths;
  bool has_fill = false;
  color4 fill;
  bool has_stroke = false;
  color4 stroke;
  float stroke_width = 1.0f; ///< In SVG user units.
  float opacity = 1.0f;
};

/// @brief A parsed SVG, flattened.
struct svg_document {
  float width = 0.0f;  ///< Document box (viewBox size when present).
  float height = 0.0f;
  std::vector<svg_shape> shapes;
  std::vector<std::string> warnings; ///< Unsupported features that were ignored.
};

/**
 * @brief Parses and flattens @p data.
 * @param error Receives a message on failure.
 * @return The document, or false in `ok` when the file is oversize, malformed
 *         or has too many segments. Unsupported features (filters, masks, clip
 *         paths, raster images, text) do not fail: they add a warning.
 */
bool parse_svg(std::string_view data, svg_document& out, std::string* error);

/// @brief Where and how a symbol is drawn.
struct svg_placement {
  vec2 origin;          ///< World position of the box's local (0, 0) corner.
  vec2 size;            ///< Box size in world units.
  float angle = 0.0f;   ///< Rotation about origin, radians.
  color4 tint{0, 0, 0, 0}; ///< Alpha 0: keep the SVG colors; else replace RGB.
  int roughness = 1;
  std::int32_t seed = 1;
  float opacity = 1.0f;
  float stroke_scale = 1.0f; ///< Multiplies SVG stroke widths (world units per user unit).
};

/// @brief Appends the primitives drawing @p doc into the placement box.
void build_svg_primitives(const svg_document& doc, const svg_placement& place, std::vector<sketch_prim>& out);

} // namespace bdg::genie
