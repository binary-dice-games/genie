// MIT License © 2026 Binary Dice Games
/**
 * @file baked_atlas.hpp
 * @brief The texture-atlas manifest schema: binary baked `.atlas`
 *        (spec/40_binary_baked_assets/DESIGN.md). Pages stay PNG files beside
 *        it. The source is an image folder; the JSON form below is the
 *        former manifest layout, kept for tests and tools that describe an
 *        atlas by hand.
 */
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace bdg::genie::baked {

/// @brief Version of the baked `.atlas` format.
inline constexpr uint32_t kAtlasFormatVersion = 1;

/// @brief One piece of a sliced source image (spec/30_tilemaps section 3.5).
struct atlas_slice_record {
  std::string source;
  int32_t col = 0;
  int32_t row = 0;
  int32_t cols = 1;
  int32_t rows = 1;
  bool operator==(const atlas_slice_record&) const = default;
};

/// @brief One logical image: its pixel rect on a page and metadata.
struct atlas_image_record {
  std::string name;
  int32_t page = 0;
  int32_t x = 0;
  int32_t y = 0;
  int32_t w = 0;
  int32_t h = 0;
  std::string anim;  ///< "<base>_<animation>", or empty.
  int32_t frame = -1; ///< Frame number, -1 when not animated.
  float pivot_x = 0.5f;
  float pivot_y = 0.5f;
  std::optional<atlas_slice_record> slice;
  /// Nine-slice border in pixels: left, top, right, bottom
  /// (spec/44_game_ui/DESIGN.md section 9.1). Stored only when not zero.
  std::array<int32_t, 4> border{};
  bool operator==(const atlas_image_record&) const = default;
};

/// @brief The content of one atlas manifest.
struct atlas_data {
  int32_t page_size = 0;
  std::string filter = "linear"; ///< "linear" or "nearest".
  int32_t albedo_pages = 0;
  int32_t normal_pages = 0;
  std::vector<atlas_image_record> images; ///< In toolchain order.
  bool operator==(const atlas_data&) const = default;
};

/// @brief The baked `.atlas` bytes of @p data.
std::vector<uint8_t> encode_atlas(const atlas_data& data);

/// @brief Inverse of encode_atlas().
/// @throws baked_error on a bad or stale file.
atlas_data decode_atlas(const uint8_t* bytes, size_t size);

/**
 * @brief Parse the JSON manifest form (`page_size`, `filter`, `channels`
 *        `{albedo, normal}`, `images` `[{name, page, x, y, w, h, anim,
 *        frame, pivot, slice, border}]`). Malformed images are skipped, as the
 *        engine always did.
 * @throws std::runtime_error on invalid JSON or a missing page size.
 */
atlas_data atlas_from_json(const std::string& text);

} // namespace bdg::genie::baked
