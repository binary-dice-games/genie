// MIT License © 2026 Binary Dice Games
/**
 * @file asset_files.hpp
 * @brief Creating, renaming and deleting source assets for the Assets panel:
 *        an asset is its `.meta`, the sources that meta names and its `.info`
 *        sidecar (spec/13_asset_toolchains, spec/31_agent_metadata).
 */
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bdg::genie {

/// @brief One kind of asset the editor can create from nothing.
struct new_asset_type {
  std::string id;    ///< e.g. `"script"`; also names the new files.
  std::string label; ///< Menu text.
};

/// @brief The kinds create_asset() accepts, in menu order. Assets that need
///        an imported file (images, audio, fonts) are not among them.
const std::vector<new_asset_type>& new_asset_types();

/**
 * @brief Write a new asset of @p type into @p folder of @p source_dir, named
 *        `new_<type>` (numbered when taken): sources, `.meta` and `.info`.
 * @return The `.meta` path relative to @p source_dir, or nullopt with
 *         @p error set.
 */
std::optional<std::string> create_asset(const std::filesystem::path& source_dir, const std::string& folder,
    std::string_view type, std::string& error);

/// @brief The `.meta` describing resource @p resource_path, relative to the
///        source directory: `"<dir>/<name up to the first '.'>.meta"` (an atlas
///        image "textures/demo.atlas#x" -> "textures/demo.meta").
std::string meta_path_of(const std::string& resource_path);

/**
 * @brief Rename the asset behind resource @p resource_path to @p new_name (no
 *        extension): its `.meta`, `.info` and the sources named after it.
 *        Its old baked files are removed from @p resource_dir; the caller
 *        bakes the returned meta. References from other assets are not
 *        rewritten.
 *        An asset an import owns is refused: the next import would bring the
 *        old name back (spec/65_import_pipeline section 8).
 * @return The new `.meta` path relative to @p source_dir, or nullopt with
 *         @p error set and nothing changed.
 */
std::optional<std::string> rename_asset(const std::filesystem::path& source_dir,
    const std::filesystem::path& resource_dir, const std::string& resource_path, const std::string& new_name,
    std::string& error);

/**
 * @brief Delete the asset behind @p resource_path: `.meta`, `.info`, the
 *        sources named after it (shared ones stay) and its baked files.
 * @return false with @p error set when the resource has no source asset or an
 *         import owns it.
 */
bool delete_asset(const std::filesystem::path& source_dir, const std::filesystem::path& resource_dir,
    const std::string& resource_path, std::string& error);

} // namespace bdg::genie
