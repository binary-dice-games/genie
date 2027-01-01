// MIT License © 2026 Binary Dice Games
/**
 * @file import_pipeline.hpp
 * @brief The import phase of the asset pipeline: runs the stale `"import"`
 *        sections of a project's `.meta` files, all of them before any
 *        toolchain (spec/65_import_pipeline/DESIGN.md section 4), and what
 *        the editor needs to know about them.
 */
#pragma once

#include "src/source_tree/source_tree.hpp"
#include "src/toolchains/asset_meta.hpp"
#include "src/toolchains/import_lock.hpp"

#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace bdg::genie::toolchains {

/// @brief What to do with imports.
enum class import_mode {
  off,   ///< Do not look at them (in-process bakes).
  run,   ///< Run the stale ones.
  skip,  ///< Run none; a stale one is a warning.
  check, ///< Run none; a stale one is an error.
};

/// @brief Configuration of the import phase.
struct import_options {
  import_mode mode = import_mode::off;
  std::filesystem::path project_dir;   ///< Inputs lie in it. Empty: the parent of the assets directory.
  std::filesystem::path importers_dir; ///< See find_importers_dir().
  std::string python;                  ///< See find_python().
  bool force = false;                  ///< Run up-to-date imports too.
  bool overwrite_edits = false;        ///< Discard hand edits of generated files.
  std::function<void(const std::string&)> log; ///< Gets the importers' output, by line.
};

/// @brief An `"import"` section and what it generated.
struct import_entry {
  std::string owner; ///< Its `.meta`, relative to the assets directory.
  asset_import section;
  std::optional<import_lock> lock;

  /// @brief Whether it generated file @p path (relative to the assets directory).
  bool generates(const std::string& path) const;
};

/// @brief Every import under @p assets_dir, sorted by owner. Files with a
///        malformed section are left out: baking reports them.
std::vector<import_entry> find_imports(const source_tree& sources);

/// @brief The import that owns or generated the `.meta` file @p meta
///        (relative to @p assets_dir).
std::optional<import_entry> find_import_of(const source_tree& sources, const std::string& meta);

/// @brief Compare @p entry with its files, as the pipeline does, without
///        running or writing anything.
import_state import_status(const import_entry& entry, const source_tree& sources,
    const std::filesystem::path& output_dir, const import_options& options);

/**
 * @brief Remove the `"import"` section of @p owner (relative to
 *        @p assets_dir) and its lock: what it generated are ordinary assets
 *        from then on. An owner without a toolchain is deleted.
 * @return false with @p error set if it has none or cannot be written.
 */
bool detach_import(const source_tree& sources, const std::string& owner, std::string& error);

/// @brief Outcome of one import.
struct import_result {
  std::string owner; ///< Relative to the assets directory.
  bool ran = false;
  bool success = false;
  std::string error;                 ///< Set when !success.
  std::vector<std::string> warnings;
  std::vector<std::string> metas;    ///< When it ran, the `.meta` files it generated.
  /// When it should run but may not (`import_mode::skip`) and files it makes
  /// are missing: the `.meta` files whose sources may be among them.
  std::vector<std::string> waiting;
};

/**
 * @brief Run the import phase: the selected imports, one at a time, in the
 *        order of their owners.
 * @param selected Whether a `.meta` file (relative to @p assets_dir) is in the
 *                 bake's filters. An import runs if its owner or a `.meta` it
 *                 generated is.
 */
std::vector<import_result> run_imports(const source_tree& sources, const std::filesystem::path& output_dir,
    const import_options& options, const std::function<bool(const std::string&)>& selected);

} // namespace bdg::genie::toolchains
