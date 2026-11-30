// MIT License © 2026 Binary Dice Games
/**
 * @file sketch_draw.hpp
 * @brief Draw primitives for sketch elements and layers
 *        (spec/32_sketch_layer/DESIGN.md section 5.1): the single entry point
 *        the editor overlay and the agent's raster both use.
 */
#pragma once

#include "src/scene/sketch_element.hpp"
#include "src/scene/sketch_layer.hpp"
#include "src/sketch/sketch_primitives.hpp"

#include <vector>

namespace bdg::genie {

/// @brief The element's style fields as a plain `sketch_style`.
sketch_style sketch_element_style(const sketch_element& e);

/// @brief Appends the primitives drawing @p e (shape, fill, symbol SVG, and
///        its name label when `"show_label"` is on).
void build_element_primitives(const sketch_element& e, std::vector<sketch_prim>& out);

} // namespace bdg::genie
