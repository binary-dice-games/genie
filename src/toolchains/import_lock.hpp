// MIT License © 2026 Binary Dice Games
/**
 * @file import_lock.hpp
 * @brief What an import read and wrote, recorded beside its `.meta`, and
 *        whether it has to run again (spec/65_import_pipeline/DESIGN.md
 *        section 5).
 */
#pragma once

#include "src/toolchains/asset_meta.hpp"

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace bdg::genie::toolchains {

/// @brief The contents of a `<owner stem>.import.lock`.
struct import_lock {
  struct input {
    std::string path; ///< Relative to the project, '/'-separated.
    std::string hash; ///< portable_file_hash(); empty: the file did not exist.
  };
  struct output {
    std::string path;     ///< Relative to the assets directory, '/'-separated.
    std::string hash;     ///< portable_file_hash(); empty for a `.meta`.
    std::string document; ///< A `.meta`'s JSON as generated, the base of a merge.
  };

  std::string importer;
  uint32_t version = 0;
  std::string settings; ///< import_settings_hash().
  std::vector<input> inputs;
  std::vector<output> outputs;
};

/// @brief The lock file of the import that `.meta` file @p owner declares.
std::filesystem::path import_lock_path(const std::filesystem::path& owner);

/// @brief Read a lock. @return `nullopt` if it is missing, damaged or of
///        another format: the import then runs.
std::optional<import_lock> read_import_lock(const std::filesystem::path& file);

/// @brief @p lock as file text: sorted, one file per line.
std::string import_lock_text(import_lock lock);

/// @brief Hash of an `"import"` section and of @p name, the imported asset's.
std::string import_settings_hash(const asset_import& section, const std::string& name);

/**
 * @brief @p path relative to @p root, '/'-separated.
 * @return `nullopt` if it lies outside, links resolved, or is @p root itself.
 */
std::optional<std::string> path_inside(const std::filesystem::path& root, const std::filesystem::path& path);

/**
 * @brief portable_file_hash() that remembers each file's time and size, so
 *        that large unchanged art is not read on every build. Kept in the
 *        output directory, for this machine only.
 */
class file_hash_cache {
 public:
  file_hash_cache() = default;
  /// @brief Loads @p file; a missing or damaged one is empty.
  explicit file_hash_cache(std::filesystem::path file);

  /// @brief The hash of @p path; empty if it is not a readable file.
  std::string hash(const std::filesystem::path& path);

  /// @brief Writes the cache back if it changed, without files that are gone.
  void save();

 private:
  struct entry {
    std::string stamp;
    std::string hash;
  };
  std::filesystem::path file_;
  std::map<std::string, entry> entries_;
  bool changed_ = false;
};

/// @brief Whether an import must run, and what it would find.
struct import_state {
  bool stale = false;
  std::string reason; ///< Why it is stale, for messages.
  bool outputs_exist = false; ///< It ran before and all its files are there.
  /// Set when it cannot run because art is not on this machine, while nothing
  /// else about it changed: the missing file.
  std::string missing_input;
};

/**
 * @brief Compare an import with its @p lock.
 * @param owner   The `.meta` file declaring @p section.
 * @param lock    Null: it never ran.
 * @param version The importer's current version; `nullopt`: unknown, not
 *                compared.
 */
import_state check_import(const std::filesystem::path& owner, const asset_import& section, const import_lock* lock,
    std::optional<uint32_t> version, const std::filesystem::path& project_dir, const std::filesystem::path& assets_dir,
    file_hash_cache& hashes);

} // namespace bdg::genie::toolchains
