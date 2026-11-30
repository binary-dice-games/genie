// MIT License © 2026 Binary Dice Games
/**
 * @file sketch_palette.hpp
 * @brief Named sketch color palette (spec/32_sketch_layer/DESIGN.md section
 *        6.3): the swatches the Sketch panel offers, and the nearest-name
 *        lookup that lets an agent filter "the blue area".
 */
#pragma once

#include "src/math/color.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace bdg::genie {

/// @brief One named swatch.
struct sketch_swatch {
  const char* name;
  color4 color;
};

/// @brief The fixed palette (black, gray, red, orange, yellow, green, teal,
///        blue, purple, pink), fully opaque.
const std::vector<sketch_swatch>& sketch_palette();

/// @brief Name of the palette color closest to @p c (RGB distance); alpha
///        is ignored. A fully transparent color is named "none".
std::string sketch_color_name(const color4& c);

/// @brief `#rrggbb` (alpha omitted when 1, else `#rrggbbaa`).
std::string sketch_color_hex(const color4& c);

/// @brief Parses `#rgb`, `#rrggbb` or `#rrggbbaa`; false if malformed.
bool sketch_parse_hex(std::string_view text, color4& out);

/// @brief Palette color for a name (case-insensitive); false if unknown.
bool sketch_color_by_name(std::string_view name, color4& out);

} // namespace bdg::genie
