// MIT License © 2026 Binary Dice Games
/**
 * @file package_links.hpp
 * @brief A scene's visible packages and the build's link check
 *        (spec/36_asset_packages sections 3.4 and 5.3).
 */
#pragma once

#include "src/assets/asset_manager.hpp"
#include "src/scene/scene.hpp"

#include <map>
#include <set>
#include <string>
#include <vector>

namespace bdg::genie {

/**
 * @brief The packages a scene may use: its own package (the one holding the
 *        scene file), the startup package and its linked packages, in that
 *        order, without duplicates or empty names.
 */
std::vector<std::string> visible_set(
    const std::string& own_package, const std::string& startup_package, const std::vector<std::string>& linked);

/// @brief One file a scene uses, and the dependency that led to it.
struct used_file {
  std::string path; ///< resource-relative
  std::string via;  ///< the scene-level dependency that references it (empty: the scene itself)
};

/**
 * @brief Every file @p sc uses, transitively: spec/35's dependency discovery
 *        (materials, atlases and pages, shaders, tilesets, prefabs, post
 *        effects, fonts, sounds, videos, scripts), loading manifests with
 *        @p assets' `load_sync()` to follow them. Built-in `genie:` paths are
 *        skipped. Sorted by path, without duplicates.
 */
std::vector<used_file> discover_used_files(scene& sc, asset_manager& assets);

/// @brief One problem the link check found.
struct link_issue {
  bool error = true;     ///< false: a warning
  std::string scene;     ///< resource-relative scene path
  std::string file;      ///< offending file (empty for link-level issues)
  std::string package;   ///< the file's package, or the link at fault
  std::string message;   ///< full human-readable text
};

/**
 * @brief Check one scene's links (pure: no file access).
 * @param scene_path       Resource-relative scene path.
 * @param linked           The scene's `"packages"` field.
 * @param used             discover_used_files() of the scene.
 * @param owner            file -> owning package (assign_files()).
 * @param known_packages   Every declared package name.
 * @param startup_package  The project's startup package.
 * @return Errors: a used file outside the visible set, a used file in no
 *         package, an unknown linked name. Warning: a linked package the
 *         scene uses nothing from.
 */
std::vector<link_issue> check_scene_links(const std::string& scene_path, const std::vector<std::string>& linked,
    const std::vector<used_file>& used, const std::map<std::string, std::string>& owner,
    const std::set<std::string>& known_packages, const std::string& startup_package);

} // namespace bdg::genie
