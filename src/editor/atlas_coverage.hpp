// MIT License © 2026 Binary Dice Games
/**
 * @file atlas_coverage.hpp
 * @brief How much of each texture atlas its sprites use, for the Inspector's
 *        coverage map and the performance panel's atlas list
 *        (spec/38_performance_panel/DESIGN.md section 9).
 */
#pragma once

#include "src/baked/baked_atlas.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace bdg::genie {

class context;

/// @brief The pixels of one atlas's pages by use, counted over one channel
///        (albedo and normal pages share a layout).
struct atlas_coverage {
  int32_t page_width = 0;
  int32_t page_height = 0;
  int32_t pages = 0;        ///< Albedo pages.
  int32_t normal_pages = 0;
  uint64_t sprite_px = 0;   ///< Inside an image rect.
  uint64_t padding_px = 0;  ///< Extruded edge around the rects.

  uint64_t total_px() const;
  uint64_t unused_px() const;
  /// @brief Texture bytes of every page, RGBA8, not counting the mipmaps (a third more).
  uint64_t bytes() const;
  /// @brief The share of bytes() that unused pixels take.
  uint64_t unused_bytes() const;
  /// @brief @p px as a fraction of total_px(), 0 for an empty atlas.
  double fraction(uint64_t px) const;
};

/// @brief One atlas of a project.
struct atlas_report {
  std::string path;        ///< Resource-relative, "textures/demo.atlas".
  std::string first_image; ///< Selected to show the atlas in the Inspector.
  atlas_coverage coverage;
};

/// @brief Count @p data's pixels, with @p padding pixels around each image.
atlas_coverage measure_atlas(const baked::atlas_data& data, int32_t padding);

/// @brief The `"padding"` of @p atlas_path's `.meta` (the toolchain's default,
///        1, without one): the baked manifest does not record it.
int32_t atlas_padding(context& gs, const std::string& atlas_path);

/// @brief Every readable `.atlas` under the resource folder, most unused bytes
///        first.
std::vector<atlas_report> scan_atlases(context& gs);

/// @brief "Sprites 8.5% · Padding 1.1% · Unused 90.4% (115.7 MB of 128.0 MB)".
std::string describe_coverage(const atlas_coverage& c);

/// @brief @p fraction as "8.5%".
std::string percent_text(double fraction);

} // namespace bdg::genie
