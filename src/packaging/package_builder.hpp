// MIT License © 2026 Binary Dice Games
/**
 * @file package_builder.hpp
 * @brief The package build: bake, assign files, check scene links, write
 *        packages incrementally, then the catalog and the player project
 *        (spec/36_asset_packages section 5).
 */
#pragma once

#include "src/server/project.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace bdg::genie {

/// @brief Name of the build cache inside `build_dir`.
inline constexpr const char* kPackageBuildCacheName = ".genie_package_cache.json";

/// @brief Final state of a build.
enum class package_build_state { idle, running, succeeded, failed, cancelled };

/// @brief Lower-case name of @p s (`"idle"`, `"running"`, ...).
const char* to_string(package_build_state s);

/// @brief One progress report.
struct package_build_progress {
  float fraction = 0.0f;           ///< 0..1, never decreasing
  std::string stage;               ///< `bake`, `declarations`, `assign`, `links`, `validate`, `pack`, `write`
  std::string detail;              ///< e.g. "packing 312/1040 files, 84 MB"
  std::vector<std::string> lines;  ///< new log lines since the last report
};

/// @brief Outcome of a build.
struct package_build_result {
  package_build_state state = package_build_state::idle;
  std::string error;                 ///< first error, for a failed build
  std::vector<std::string> errors;   ///< every error
  std::vector<std::string> warnings;
  int packages_written = 0;
  int packages_skipped = 0;
  int files_compressed = 0;
  int files_reused = 0;
  double seconds = 0.0;
};

/// @brief Inputs of a build.
struct package_build_options {
  project source;     ///< the project being built (not a packaged one)
  bool clean = false; ///< ignore the build cache: recompress everything
  /**
   * @brief Bakes the project (spec/26 `--rebake`): returns `false` and sets
   *        the message on failure. Empty: skip baking (tests).
   */
  std::function<bool(std::string& error)> bake;
  unsigned workers = 0; ///< package-writing threads; 0 = hardware threads
};

/**
 * @brief Runs one build synchronously on the calling thread (package files
 *        are written on worker threads). Threading and events are the
 *        caller's (`package_manager::build`).
 *
 * Writes `build_dir/packages/*.package`, `catalog.json`,
 * `build_dir/genie.project` and the build cache. Packages are finished to
 * temporary files and replaced together after all succeeded, then the
 * catalog, so a failed or cancelled build leaves the previous build valid.
 * Needs the engine's classes registered (`register_engine_classes()`).
 */
class package_builder {
 public:
  /// Called in order and by one thread at a time, though not always the same.
  using progress_fn = std::function<void(const package_build_progress&)>;

  package_builder(package_build_options options, progress_fn progress);

  /// @brief Run the build; @p cancel is polled between files.
  package_build_result run(const std::atomic<bool>& cancel);

 private:
  struct state;
  package_build_options options_;
  progress_fn progress_;
};

/// @brief The command line baking @p p with `genie_asset_processor`.
/// @param imports Its `--imports` mode: "run", or "skip" to leave stale
///                imports for later (spec/65_import_pipeline section 8).
std::string bake_command(const project& p, const std::filesystem::path& processor, const std::string& imports);

/**
 * @brief Run `genie_asset_processor` (@p processor) on @p p as a subprocess.
 *        Its output lines go to @p log.
 * @param imports As in bake_command().
 * @return `true` when everything baked (or there is nothing to bake).
 */
bool bake_project(const project& p, const std::filesystem::path& processor,
    const std::function<void(const std::string&)>& log, std::string& error, const std::string& imports = "run");

} // namespace bdg::genie
