// MIT License © 2026 Binary Dice Games
/**
 * @file asset_dependencies.hpp
 * @brief What a scene needs loaded before it can be drawn without stalling
 *        (spec/35_async_loading/DESIGN.md section 5, "Dependency discovery").
 */
#pragma once

#include "src/assets/asset.hpp"
#include "src/scene/scene.hpp"

#include <filesystem>
#include <string>
#include <unordered_set>
#include <vector>

namespace bdg::genie {

class asset_manager;
class scene_manager;

/// @brief One asset (`klass` is its class in the "genie" namespace) or, with
///        a zero `klass`, one image file to decode. `path` is
///        resource-relative, exactly as the lazy `resolved_*()` accessors use.
struct asset_dependency {
  bison::key_t klass{0U};
  std::string path;
  /// A guess: text in a script that reads like an asset's path. Skipped when
  /// there is no such file.
  bool optional = false;
};

/// @brief The file of @p dep, or an empty string for a path outside @p resource_dir.
std::string dependency_file(const asset_dependency& dep, const std::filesystem::path& resource_dir);

/// @brief Whether @p dep is worth loading: false for an optional one without a file.
bool dependency_exists(const asset_dependency& dep, const std::filesystem::path& resource_dir);

/// @brief Append the assets @p obj and its descendants reference directly.
///        Paths in its scripts' parameters are optional.
void collect_object_dependencies(
    object& obj,
    std::vector<asset_dependency>& out);

/// @brief The direct dependencies of every object in @p sc, without duplicates.
std::vector<asset_dependency> collect_scene_dependencies(scene& sc);

/**
 * @brief Append what a loaded @p a (registered at @p path) references itself.
 *
 * A prefab references what its objects do, and a script, as optional
 * dependencies, the modules it imports and every quoted asset path in it
 * (`'prefabs/orc.prefab'`). A path put together while it runs is not found.
 */
void collect_asset_dependencies(
    asset& a,
    const std::string& path,
    std::vector<asset_dependency>& out);

/**
 * @brief The image files the loaded scenes of @p scenes list, as the paths a
 *        renderer caches them by: what `release_idle_textures()` must keep
 *        (spec/66 AST-2). Follows the assets @p assets holds; what is not
 *        loaded yet names nothing further.
 */
std::unordered_set<std::string> collect_texture_files(
    const scene_manager& scenes,
    asset_manager& assets,
    const std::filesystem::path& resource_dir);

/// @brief Guess the asset class of a `"preload"` path from its extension.
/// @return The class, or a zero key for an image or an unknown extension.
bison::key_t asset_class_for_path(const std::string& path);

} // namespace bdg::genie
