// MIT License © 2026 Binary Dice Games
/**
 * @file atlas_naming.hpp
 * @brief genie::toolchains::atlas_naming -- what the file names of an atlas's
 *        source images mean, as its `.meta` configures it
 *        (spec/64_directional_sprites/DESIGN.md section 2.4).
 */
#pragma once

#include "src/toolchains/texture_atlas_toolchain.hpp"

#include "src/bison/bison_object.hpp"

#include <optional>
#include <regex>
#include <string>
#include <utility>
#include <vector>

namespace bdg::genie::toolchains {

/**
 * @brief Reads source file names by the `.meta`'s `"name_pattern"` and
 *        `"direction_names"`, or by `parse_atlas_image_name()`'s convention
 *        without them.
 *
 * `"name_pattern"` is a pattern or an array of them, of which the first that
 * fits a whole name (without its extension) is used. In a pattern
 *  - `{name}` is the image's base name; without it, the atlas's output name;
 *  - `{animation}` is the animation. A name with a frame but no animation
 *    belongs to the animation `default`;
 *  - `{direction}` is one of the direction names, and `{frame}` digits;
 *  - `{channel}` is `color`, `albedo`, `normal` or `depth`; without it, the
 *    file is a colour image;
 *  - `[...]` may be missing, and everything else stands for itself.
 *
 * Parts take as few characters as they can, from left to right, and case does
 * not count. `"direction_names"` lists the 4, 8 or 16 names used for the
 * directions, starting with down on the screen and going on over right, up and
 * left; `""` is a direction without a name. The default are `kDirectionNames`.
 *
 * Whatever the files are called, the result has the engine's own names: the
 * direction follows a `-` at the end of the animation, or of the base name of
 * a still image, as in `kDirectionNames`.
 */
class atlas_naming {
 public:
  /// @brief The convention of `parse_atlas_image_name()`.
  atlas_naming() = default;

  /// @param meta         The atlas's `.meta` document; may be null.
  /// @param output_name  The atlas's, for patterns without `{name}`.
  /// @throws std::runtime_error for a malformed field.
  atlas_naming(const bison::dynamic_ptr& meta, std::string output_name);

  /// @brief The meaning of @p file_stem, or `std::nullopt` if it does not
  ///        follow the convention or fits no pattern.
  std::optional<parsed_atlas_image_name> parse(const std::string& file_stem) const;

  /// @brief Whether the `.meta` has a `"name_pattern"`.
  bool has_pattern() const {
    return !patterns_.empty();
  }

 private:
  enum class part { name, animation, direction, frame, channel };
  struct pattern {
    std::regex regex;
    std::vector<part> parts; ///< What each capture group holds.
  };

  pattern compile(const std::string& text) const;
  /// @brief The `kDirectionNames` entry @p name stands for, or empty.
  std::string canonical_direction(const std::string& name) const;

  std::vector<pattern> patterns_;
  /// Lower-case name in files -> name in the engine, the longest first. Empty
  /// for the default names.
  std::vector<std::pair<std::string, std::string>> directions_;
  std::string output_name_;
};

} // namespace bdg::genie::toolchains
