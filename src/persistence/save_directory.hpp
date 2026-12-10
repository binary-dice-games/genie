// MIT License © 2026 Binary Dice Games
/**
 * @file save_directory.hpp
 * @brief Where a session's save games live (spec/43_persistence/DESIGN.md
 *        section 5.2).
 */
#pragma once

#include <filesystem>
#include <string>

namespace bdg::genie {

struct project;

/// @brief Name of a project's local, never packaged data folder.
inline constexpr const char* kProjectLocalDir = ".genie";

/**
 * @brief The save directory for a session.
 *
 * In order: config `persistence.dir`; in the editor, `<project>/.genie/saves`;
 * a game run of a project (`--mode=game`, the packaged player), the
 * per-user `SDL_GetPrefPath(organization, name)` + `saves`; otherwise
 * @p sandbox_dir `/genie/saves`. In the browser build the per-user path is
 * the IDBFS mount `/genie/saves`.
 *
 * @param proj         The server's project, or null.
 * @param editor_mode  Whether the server runs the editor.
 * @param sandbox_dir  The session's resource directory.
 */
std::filesystem::path save_directory_for(
    const project* proj,
    bool editor_mode,
    const std::filesystem::path& sandbox_dir);

/// @brief Browser build: mount IndexedDB-backed storage (IDBFS) at
///        `/genie/saves` and load what it holds. Call once on the main
///        thread before sessions start. No-op in native builds.
void mount_save_storage();

/// @brief Browser build: persist `/genie/saves` to IndexedDB (asynchronous,
///        on the main thread); call after each save write or delete. No-op
///        in native builds. Safe from any thread.
void sync_save_storage();

/// @brief Make sure a project's `.gitignore` ignores `.genie/` (created if
///        missing); no-op when it already does. Errors are ignored.
void ignore_project_local_dir(const std::filesystem::path& project_root);

} // namespace bdg::genie
