// MIT License © 2026 Binary Dice Games
/**
 * @file png_tag.hpp
 * @brief A short text stored in a PNG (its first `tEXt` chunk), by which the
 *        editor recognises the pictures it makes.
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace bdg::genie {

/// @brief A tag read back, with the size of the picture.
struct png_tag {
  std::string text;
  int width = 0;
  int height = 0;
};

/// @brief @p png with @p text stored under @p keyword; empty if @p png is no
///        PNG. @p keyword and @p text together are at most 255 bytes.
std::vector<uint8_t> tag_png(const std::vector<uint8_t>& png, const std::string& keyword, const std::string& text);

/// @brief What tag_png() stored in the file @p png under @p keyword, if
///        anything. Reads only the start of the file.
std::optional<png_tag> read_png_tag(const std::filesystem::path& png, const std::string& keyword);

} // namespace bdg::genie
