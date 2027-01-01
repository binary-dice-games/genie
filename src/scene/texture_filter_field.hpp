// MIT License © 2026 Binary Dice Games
/**
 * @file texture_filter_field.hpp
 * @brief The `"texture_filter"` field of layers and the components
 *        that draw images
 *        (spec/73_texture_filtering/DESIGN.md).
 */
#pragma once

#include "src/math/texture_filter.hpp"
#include "src/scene/component.hpp"

#include <optional>

namespace bdg::genie {

/// @brief The filter a `"texture_filter"` field names; none for `"Inherit"`
///        and unknown names.
inline std::optional<texture_filter> texture_filter_of(bison::key_t name) {
  static constexpr bison::key_t kLinear{"Linear"}, kNearest{"Nearest"}, kPixelArt{"PixelArt"};
  if (name.id == kLinear.id)
    return texture_filter::Linear;
  if (name.id == kNearest.id)
    return texture_filter::Nearest;
  if (name.id == kPixelArt.id)
    return texture_filter::PixelArt;
  return std::nullopt;
}

} // namespace bdg::genie
