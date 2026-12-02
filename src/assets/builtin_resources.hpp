// MIT License © 2026 Binary Dice Games
/**
 * @file builtin_resources.hpp
 * @brief Engine-shipped assets addressed as `genie:<path>` -- the built-in
 *        post-processing effect library (spec/34_post_processing/DESIGN.md
 *        section 9), baked at build time into the built-in resources dir.
 *
 * A project file at the same relative path under its own resource dir
 * overrides the built-in one (the sketch library's two-root model,
 * spec/32_sketch_layer).
 */
#pragma once

#include <filesystem>
#include <string>

namespace bdg::genie {

/// @brief The `genie:` prefix.
inline constexpr const char* kBuiltinPrefix = "genie:";

/// @brief Whether @p path starts with `genie:`.
bool is_builtin_path(const std::string& path);

/// @brief The baked built-in resources dir: `set_builtin_resources_dir()`,
///        else `$GENIE_BUILTIN_DIR`, else the build tree's
///        (`GENIE_BUILTIN_DEFAULT_DIR`). Any thread.
std::filesystem::path builtin_resources_dir();

/// @brief Overrides `builtin_resources_dir()` (an installed app, tests).
void set_builtin_resources_dir(std::filesystem::path dir);

/**
 * @brief The file a `genie:` @p path names: `project_dir/<rest>` when that
 *        file exists (a project override), else `builtin_resources_dir()/<rest>`.
 * @return Empty if @p path is not a `genie:` path, or `<rest>` is absolute or
 *         contains `..` (it could escape either root).
 */
std::filesystem::path resolve_builtin_path(const std::string& path, const std::filesystem::path& project_dir);

} // namespace bdg::genie
