// MIT License © 2026 Binary Dice Games
/**
 * @file install_layout.hpp
 * @brief Where the genie app finds the files it runs with: in the build
 *        tree of a developer build, or beside the executable in a release
 *        archive (docs/releases.md).
 */
#pragma once

#include <filesystem>
#include <string>

namespace bdg::genie::app {

/// @brief Name of the asset baker's executable (`.exe` on Windows).
std::string asset_processor_name();

/// @brief The files the app uses besides a project. An empty path: none.
struct install_layout {
  std::filesystem::path asset_processor; ///< `genie_asset_processor`, for baking.
  std::filesystem::path default_project; ///< Opened without `--project` nor `./genie.project`.
  std::filesystem::path sketch_dir;      ///< Built-in sketch symbols and fonts.
};

/**
 * @brief Resolve the install layout.
 *
 * A developer build compiles in its build-tree paths (@p built); each one
 * that exists is used. A release build (`GENIE_RELOCATABLE`) compiles in
 * none, and anything not found there is looked up in the release archive's
 * layout beside the executable:
 * `<exe_dir>/genie_asset_processor[.exe]`, `<exe_dir>/projects/demo`,
 * `<exe_dir>/resources/sketch`.
 * @param exe_dir Directory of the running executable; empty: unknown (only
 *                @p built is used).
 * @param built   Paths compiled into this build; empty members: none.
 * @return Each member found, else empty.
 */
install_layout resolve_install_layout(const std::filesystem::path& exe_dir, const install_layout& built);

} // namespace bdg::genie::app
