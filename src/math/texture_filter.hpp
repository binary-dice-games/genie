// MIT License © 2026 Binary Dice Games
/**
 * @file texture_filter.hpp
 * @brief How textures are sampled, and the names of the choices
 *        (spec/73_texture_filtering/DESIGN.md).
 */
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>

namespace bdg::genie {

/// @brief How a texture is sampled.
enum class texture_filter : uint8_t {
  Linear = 0,   ///< Smooth: bilinear, with mipmaps where the image is minified.
  Nearest = 1,  ///< The one texel under the pixel's centre. For whole-number zooms.
  PixelArt = 2, ///< Sharp texels whose edges blend over one screen pixel, with mipmaps.
};

/// @brief The filter called @p name (`"PixelArt"`), or `"pixel_art"` as asset
///        files spell it; none for any other name (`"Auto"`, `"Inherit"`).
constexpr std::optional<texture_filter> texture_filter_named(std::string_view name) {
  if (name == "Linear" || name == "linear")
    return texture_filter::Linear;
  if (name == "Nearest" || name == "nearest")
    return texture_filter::Nearest;
  if (name == "PixelArt" || name == "pixel_art")
    return texture_filter::PixelArt;
  return std::nullopt;
}

/// The most mipmaps used below a full-size image.
inline constexpr int kMaxMipLevels = 6;

/// @brief The mipmaps in which images @p padding pixels apart do not mix: a
///        texel of mipmap n covers 2^n pixels.
constexpr int mip_levels_for_padding(int padding) {
  int levels = 0;
  while (levels < kMaxMipLevels && (2 << levels) <= padding)
    ++levels;
  return levels;
}

} // namespace bdg::genie
