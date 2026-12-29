// MIT License © 2026 Binary Dice Games
/**
 * @file baked_cursor.hpp
 * @brief The binary baked `.cursor`: the pictures of a mouse cursor, its
 *        hotspot and its animation (spec/12_input/DESIGN.md "Mouse cursors",
 *        spec/40_binary_baked_assets/DESIGN.md).
 */
#pragma once

#include "src/bison/bison_object.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace bdg::genie::baked {

/// @brief Version of the baked `.cursor` format.
inline constexpr uint32_t kCursorFormatVersion = 1;

/// @brief Largest width and height of a cursor: what every platform shows.
inline constexpr int32_t kMaxCursorSize = 256;

/// @brief A cursor as it is shown, scaled already.
struct cursor_data {
  int32_t width = 0;
  int32_t height = 0;
  int32_t hotspot_x = 0; ///< The pixel that points, from the top left.
  int32_t hotspot_y = 0;
  float frame_rate = 8.0f; ///< Frames per second.
  bool loop = true;        ///< False: stops at the last frame.
  /// One image per frame: rows of RGBA8 from the top, width * height * 4 bytes.
  std::vector<std::string> frames;
  bool operator==(const cursor_data&) const = default;

  /// @brief The frame shown @p seconds after the cursor was set.
  size_t frame_at(double seconds) const;
};

/// @brief Checks sizes, hotspot and frame rate.
/// @throws std::runtime_error naming what is wrong.
void validate_cursor(const cursor_data& data);

/// @brief The baked `.cursor` bytes of @p data.
std::vector<uint8_t> encode_cursor(const cursor_data& data);

/// @brief Inverse of encode_cursor().
/// @throws baked_error on a bad or stale file.
cursor_data decode_cursor(const uint8_t* bytes, size_t size);

} // namespace bdg::genie::baked
