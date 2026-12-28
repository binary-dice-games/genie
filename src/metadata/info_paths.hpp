// MIT License © 2026 Binary Dice Games
/**
 * @file info_paths.hpp
 * @brief Mapping an asset's resource path to its `.info` sidecar
 *        (spec/31_agent_metadata/DESIGN.md section 4.2).
 */
#pragma once

#include "src/source_tree/source_tree.hpp"

#include <filesystem>
#include <optional>
#include <string>

namespace bdg::genie::metadata {

/// @brief A resource address: `path` plus an optional `#part`.
struct asset_address {
  std::string path;
  std::string part;
};

/// @brief Splits `"atlas.atlas#hull"` into path and part.
asset_address split_address(const std::string& address);

/**
 * @brief The sidecar file for resource path @p resource_path, or nullopt when
 *        the asset has no `.meta` (it cannot hold info).
 *
 * Strips trailing extensions until `<source_dir>/<stem>.meta` exists, then
 * returns `<stem>.info`. Absolute paths and `..` are rejected (nullopt).
 */
std::optional<std::filesystem::path> resolve_info_path(
    const source_tree& sources, const std::string& resource_path);

/// @brief `<source_dir>/<folder>/_folder.info`, or nullopt for an unsafe folder.
std::optional<std::filesystem::path> folder_info_path(const source_tree& sources, const std::string& folder);

} // namespace bdg::genie::metadata
