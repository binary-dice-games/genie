// MIT License © 2026 Binary Dice Games
/**
 * @file asset_preview_settings.hpp
 * @brief The `"preview"` object of a post effect's or sprite shader's
 *        `.meta` (spec/63_shader_thumbnails/DESIGN.md section 6). Read from
 *        the source file by the editor; never baked.
 */
#pragma once

#include "src/math/vec2.hpp"

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace bdg::genie {

class context;

/// @brief How an effect or shader is shown in thumbnails and previews.
struct asset_preview_settings {
  static constexpr int kMaxFrames = 32;

  std::map<std::string, std::vector<float>> params; ///< Parameter values, by name.
  std::map<std::string, std::string> textures;      ///< Asset paths of declared textures.
  std::optional<int> frames;                        ///< Frames rendered, 1 to `kMaxFrames`.
  vec2 camera_velocity{0.0f, 0.0f};                 ///< World units per frame.
  std::string image;                                ///< `.shader` only: the image it is shown on.

  /// @brief Takes what @p over sets, keeping the rest.
  void merge(const asset_preview_settings& over);

  /// @brief Drops parameters that are not in @p sizes (name to component
  ///        count) or have another size, and textures not in @p declared,
  ///        with one warning each that names @p path.
  void keep_declared(const std::map<std::string, int>& sizes, const std::vector<std::string>& declared,
      const std::string& path);
};

/// @brief The settings in the JSON text of a `.meta`. Malformed entries are
///        left out with a warning that names @p label.
asset_preview_settings parse_asset_preview(const std::string& meta_json, const std::string& label);

/**
 * @brief The settings of the baked asset @p path.
 * @param base  The base effect of a preset, whose settings come first; else
 *              empty.
 * @return Defaults without a source tree or a `"preview"` object.
 */
asset_preview_settings read_asset_preview(const context& gs, const std::string& path, const std::string& base = {});

/// @brief The `.meta` the baked asset @p path is made from, or empty without
///        a source tree. It may not exist.
std::filesystem::path asset_preview_meta(const context& gs, const std::string& path);

} // namespace bdg::genie
