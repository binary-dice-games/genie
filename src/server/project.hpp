// MIT License © 2026 Binary Dice Games
/**
 * @file project.hpp
 * @brief genie::project -- a game project on disk: a directory holding a
 *        `genie.project` manifest, its source assets and its baked
 *        resources (spec/26_genie_app_and_demos/DESIGN.md section 3.1).
 */
#pragma once

#include "src/bison/bison_object.hpp"
#include "src/source_tree/source_tree.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <utility>
#include <vector>

namespace bdg::genie {

/// @brief Newest `genie.project` `"format"` this engine reads.
inline constexpr int32_t kProjectFormat = 1;

/// @brief File name of a project's manifest.
inline constexpr const char* kProjectManifestName = "genie.project";

/**
 * @brief A parsed, validated `genie.project` manifest.
 *
 * Paths are absolute, resolved against the manifest's directory; scene and
 * input-map paths stay resource-relative, as the managers load them.
 */
struct project {
  std::filesystem::path root;          ///< Directory holding the manifest.
  std::filesystem::path manifest;      ///< The manifest file itself.
  std::string name;                    ///< `"name"`, default: the directory name.
  std::string version = "0.0.0";       ///< `"version"`, informational.
  /// `"organization"`: with `name`, names the player's per-user data
  /// directory (save games, spec/43_persistence section 5.2).
  std::string organization = "genie";
  int32_t format = kProjectFormat;     ///< `"format"`.
  std::string startup_scene;           ///< `"startup_scene"`, resource-relative.
  std::filesystem::path assets_dir;    ///< `"assets_dir"` (default `assets`).
  std::filesystem::path resources_dir; ///< `"resources_dir"` (default `resources`).
  /// `"folders"`: external source folders, each mounted as a top-level folder
  /// of the assets (empty for a packaged project).
  std::vector<source_folder> folders;
  std::vector<std::string> input_maps; ///< `"input_maps"`, resource-relative.
  bison::dynamic_ptr settings;         ///< `"settings"`, a `genie::config` layer (never null).
  /// `"platforms"`: settings by platform tag, merged over @ref settings where
  /// the tag applies (`platform::settings_layers()`, docs/platforms.md).
  bison::dynamic_ptr platforms;
  /// `"startup_package"`: package mounted at launch (spec/36_asset_packages
  /// section 6.3); required to build packages, empty otherwise.
  std::string startup_package;
  std::filesystem::path build_dir;     ///< `"build_dir"` (default `build`): build output, a player project.
  bool packaged = false;               ///< `"packaged"`: a built player project that reads packages only.
  std::filesystem::path packages_dir;  ///< `"packages_dir"` (default `packages`): `.package` files and the catalog.
  /// `"packages_url"` (or `--packages_url`): where a built player downloads
  /// packages missing from @ref packages_dir; empty: none are downloaded.
  std::string packages_url;

  /// @brief The source assets: @ref assets_dir with @ref folders.
  source_tree sources() const { return {assets_dir, folders}; }

  /// @brief The build's catalog file, `packages_dir / "catalog.json"`.
  std::filesystem::path catalog_file() const { return packages_dir / "catalog.json"; }

  /// @brief The screen its player opens with, from `"settings"`:
  ///        {`video.width`, `video.height`}, 1280x720 where unset or not positive.
  std::pair<int32_t, int32_t> resolution() const;

  /**
   * @brief Read and validate a project.
   * @param path  The project directory or its `genie.project` file.
   * @throws std::runtime_error naming the file (and key, where one is at
   *         fault) when the manifest is missing or not a JSON object, a
   *         key has the wrong type, `"platforms"` names an unknown tag, `"format"` is newer than
   *         `kProjectFormat`, `"startup_scene"` is missing, a `"folders"`
   *         entry is invalid (see parse_source_folders()), or the startup
   *         scene exists neither as a source asset nor as a baked resource
   *         (for a `"packaged"` project: when its catalog is missing).
   */
  static project open(const std::filesystem::path& path);

  /// @brief Every `.scene` file of the project, resource-relative and
  ///        sorted, gathered from both the source and the baked tree (for
  ///        a packaged project: from the catalog).
  std::vector<std::string> list_scenes() const;
};

} // namespace bdg::genie
