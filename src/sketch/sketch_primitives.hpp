// MIT License © 2026 Binary Dice Games
/**
 * @file sketch_primitives.hpp
 * @brief Converts a sketch element into draw primitives
 *        (spec/32_sketch_layer/DESIGN.md section 5.1): world-space stroke
 *        polylines, filled triangles and text runs, with the hand-drawn look
 *        applied. The editor overlay and the agent's CPU raster both consume
 *        this list, so what the user sees is what the agent reads.
 */
#pragma once

#include "src/math/color.hpp"
#include "src/math/vec2.hpp"
#include "src/sketch/sketch_geometry.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace bdg::genie {

/// @brief Style inputs of one element (a plain copy of the element's fields).
struct sketch_style {
  color4 stroke_color{0.118f, 0.118f, 0.118f, 1.0f};
  color4 fill_color{0, 0, 0, 0};
  int fill_style = 0;   ///< 0 None, 1 Solid, 2 Hachure, 3 CrossHatch.
  float stroke_width = 2.0f;
  int stroke_style = 0; ///< 0 Solid, 1 Dashed, 2 Dotted.
  int roughness = 1;    ///< 0 Architect, 1 Artist, 2 Cartoonist.
  float opacity = 1.0f;
  std::int32_t seed = 1;
  bool rounded_corners = false; ///< CellShape `corners: Rounded`.
  std::string text;             ///< Text elements.
  float font_size = 20.0f;
  bool symbol_missing = true;   ///< Symbol with no loaded SVG: draw a placeholder.
};

/// @brief One draw primitive in world space.
struct sketch_prim {
  enum class kind { Stroke, Fill, Text };
  kind type = kind::Stroke;
  std::vector<vec2> points; ///< Stroke: polyline; Fill: triangle corner triples; Text: one anchor point.
  bool closed = false;      ///< Stroke only.
  color4 color;
  float width = 1.0f;       ///< Stroke width in world units.
  int dash = 0;             ///< 0 solid, 1 dashed, 2 dotted.
  std::string text;         ///< Text only.
  float font_size = 20.0f;  ///< Text only.
  float angle = 0.0f;       ///< Text only (radians).
  bool centered = false;    ///< Text only: anchor is the text's center, not its top-left.
};

/// @brief Appends the primitives drawing @p shape with @p style to @p out.
///        Deterministic: same inputs, same output.
void build_sketch_primitives(const sketch_shape& shape, const sketch_style& style, std::vector<sketch_prim>& out);

} // namespace bdg::genie
