// MIT License © 2026 Binary Dice Games
/**
 * @file thumbnail.hpp
 * @brief Asset-panel thumbnail helpers shared by `asset_processor` and the
 *        toolchains (spec/13_asset_toolchains/DESIGN.md, "Thumbnails").
 */
#pragma once

#include "src/toolchains/toolchain.hpp"

#include <filesystem>
#include <string>

namespace bdg::genie::toolchains {

/// Edge length in pixels of generated thumbnails.
inline constexpr int kAssetThumbnailSize = 128;

/// @brief The sidecar path the asset panel looks for next to a baked file:
///        `<baked file>.thumbnail.png`.
std::filesystem::path thumbnail_sidecar_path(const std::filesystem::path& baked_file);

/// @brief Renders @p text with the TrueType/OpenType font at @p font_path,
///        centered on a dark square, shrunk to fit if wide.
/// @return `false` if the font cannot be read or parsed.
bool render_text_thumbnail(const std::filesystem::path& font_path, const std::string& text, thumbnail_image& out);

/// @brief A flat @p rgba (each 0-1) swatch over a checkerboard, so
///        translucent colors read as such.
void render_color_thumbnail(const float rgba[4], thumbnail_image& out);

/// @brief Encodes @p image as a PNG at @p path.
/// @return `false` if the image is empty/inconsistent or the write fails.
bool write_thumbnail_png(const std::filesystem::path& path, const thumbnail_image& image);

} // namespace bdg::genie::toolchains
