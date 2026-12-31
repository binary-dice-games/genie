// MIT License © 2026 Binary Dice Games
/**
 * @file new_project.hpp
 * @brief genie::create_project -- write a new, empty game project that the
 *        editor opens, plays and builds as it is (docs/releases.md, "Making
 *        a game").
 */
#pragma once

#include <filesystem>
#include <string>

namespace bdg::genie {

/// @brief Resource-relative startup scene of a project made by
///        create_project().
inline constexpr const char* kNewProjectScene = "scenes/main.scene";

/// @brief Startup package of a project made by create_project().
inline constexpr const char* kNewProjectPackage = "main";

/**
 * @brief Create a new project in @p dir.
 *
 * Writes `genie.project` (startup scene @ref kNewProjectScene, startup
 * package @ref kNewProjectPackage), `assets/main.package.meta` declaring
 * that package over all of `assets/`, an empty startup scene with one
 * layer (`assets/scenes/main.scene` and its `copy` toolchain `.meta`), and
 * a `.gitignore` for the baked `resources/`, the `build/` output and `.genie/`. The
 * editor bakes the rest on first open.
 *
 * Registers the engine classes it needs (register_engine_classes()).
 * @param dir  The project directory; created if missing. It may exist but
 *             must not hold a `genie.project` already.
 * @param name The project's `"name"`; empty: the directory's name.
 * @return The path of the new `genie.project`.
 * @throws std::runtime_error naming @p dir when it already holds a project
 *         or a file cannot be written.
 */
std::filesystem::path create_project(const std::filesystem::path& dir, const std::string& name = {});

} // namespace bdg::genie
