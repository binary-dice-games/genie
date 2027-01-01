// MIT License © 2026 Binary Dice Games
/**
 * @file asset_processor.hpp
 * @brief genie::toolchains::asset_processor -- scans a source-asset tree
 *        for `.meta` files and bakes whichever are stale, in parallel, via
 *        a `thread_pool` (spec/13_asset_toolchains/DESIGN.md).
 */
#pragma once

#include "src/source_tree/source_tree.hpp"
#include "src/toolchains/import_pipeline.hpp"
#include "src/toolchains/toolchain_registry.hpp"

#include <cstddef>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

namespace bdg::genie::toolchains {

/// @brief Configuration for one `asset_processor::run()` pass.
struct asset_processor_options {
  /// Root of the source-asset tree to scan recursively for `*.meta` files.
  std::filesystem::path assets_dir;

  /// External source folders, scanned like folders of @ref assets_dir named
  /// after them (`source_tree`). An import in one reads and writes only it.
  std::vector<source_folder> folders;

  /// Root directory baked outputs are written into, mirroring each
  /// `.meta` file's position under `assets_dir`.
  std::filesystem::path output_dir;

  /// Worker thread count; clamped to at least 1.
  size_t worker_count = std::thread::hardware_concurrency()
      ? std::thread::hardware_concurrency()
      : 1;

  /// Reprocess every asset, ignoring the persisted up-to-date cache.
  bool force = false;

  /// When non-empty, only this `.meta` file (under `assets_dir` or a folder) is
  /// processed instead of scanning the whole tree -- the editor rebakes the
  /// one asset it just edited this way.
  std::filesystem::path only_meta;

  /// When non-empty, only `.meta` files under this folder (relative to
  /// `assets_dir`, '/'-separated) are processed.
  std::string only_dir;

  /// When non-empty, only `.meta` files naming this toolchain are processed.
  std::string only_toolchain;

  /// The imports to run before baking (spec/65_import_pipeline). Off by
  /// default: an in-process bake only bakes what the editor just wrote.
  import_options imports;
};

/// @brief Whether @p path names a package declaration
///        (`<name>.package.meta`, spec/36_asset_packages section 3.1), which
///        `asset_processor` skips: it is not a toolchain `.meta`.
bool is_package_meta(const std::filesystem::path& path);

/// @brief One baked asset as recorded in `<output_dir>/.genie_asset_cache.json`.
struct asset_cache_record {
  std::string meta_path;            ///< relative to `assets_dir`, '/'-separated
  std::vector<std::string> outputs; ///< relative to `output_dir`, '/'-separated
};

/// @brief Read the asset cache in @p output_dir (empty when missing or
///        corrupt), sorted by `meta_path`.
std::vector<asset_cache_record> read_asset_cache(const std::filesystem::path& output_dir);

/// @brief Name of the asset cache file inside `output_dir`.
inline constexpr const char* kAssetCacheFileName = ".genie_asset_cache.json";

/// @brief Outcome of baking one `.meta` file, or of the import it declares.
struct asset_process_result {
  std::filesystem::path meta_path;
  bool processed = false; // false => skipped, already up to date
  bool success = false;
  std::string error; // populated when !success
  bool is_import = false; ///< The outcome of an `"import"` section.
  bool waiting = false; ///< Not baked: its import, which was skipped, has yet to make its source. A success.
  std::vector<std::string> warnings; ///< Imports only.
};

/**
 * @brief Scans `options.assets_dir` for `.meta` files and bakes whichever
 *        are stale (per a persisted timestamp/size signature covering the
 *        `.meta` file and every source it declares) into
 *        `options.output_dir`, dispatching the actual `toolchain::process()`
 *        calls onto a `thread_pool` so independent assets bake in parallel.
 *
 * See spec/13_asset_toolchains/DESIGN.md for the full design: the `.meta`
 * schema, the `<output_dir>/.genie_asset_cache.json` staleness cache format,
 * and why both are arrays-of-objects rather than JSON objects keyed by path.
 */
class asset_processor {
 public:
  asset_processor(
      asset_processor_options options,
      const toolchain_registry& registry);

  /// @brief Runs one full scan/bake pass. Safe to call more than once on
  ///        the same instance (each call re-scans and re-derives
  ///        staleness from the cache the previous call persisted).
  /// @return One result per import looked at, then one per discovered
  ///         `.meta` file of an asset, each in a stable (lexicographically
  ///         sorted by path) order.
  std::vector<asset_process_result> run();

 private:
  asset_processor_options options_;
  const toolchain_registry& registry_;
};

} // namespace bdg::genie::toolchains
