// MIT License © 2026 Binary Dice Games
/**
 * @file import_merge.hpp
 * @brief Brings the files an importer generated into the assets directory
 *        without losing hand edits (spec/65_import_pipeline/DESIGN.md
 *        section 7).
 */
#pragma once

#include "src/toolchains/import_lock.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace bdg::genie::toolchains {

/// @brief What to merge.
struct import_merge_input {
  std::filesystem::path staging_dir; ///< The generated tree.
  std::filesystem::path assets_dir;
  std::string owner;                 ///< The `.meta` with the `"import"`, relative to `assets_dir`.
  const import_lock* base = nullptr; ///< The last import's lock; null: none.
  bool overwrite_edits = false;      ///< Discard hand edits, except `"import"`.
};

/// @brief Everything a merge would do, decided before anything is written.
struct import_merge_plan {
  struct write {
    std::string path;                ///< Relative to the assets directory.
    std::optional<std::string> text; ///< A merged document; none: copy the staged file.
  };
  std::vector<write> writes;
  std::vector<std::string> deletes;
  std::vector<std::string> conflicts; ///< Edited files the import would change.
  std::vector<std::string> warnings;
  std::vector<import_lock::output> outputs; ///< For the new lock.
};

/**
 * @brief Compare the generated files with those in the assets directory and
 *        those of the last import.
 * @return false with @p error set if a file cannot be read or would land
 *         outside the assets directory. Conflicts are not an error here.
 */
bool plan_import_merge(const import_merge_input& input, import_merge_plan& plan, std::string& error);

/// @brief Carry out @p plan, each file by write-then-rename.
/// @return false with @p error set if a file cannot be written.
bool apply_import_merge(const import_merge_input& input, const import_merge_plan& plan, std::string& error);

/// @brief Write @p text to @p file by write-then-rename.
bool write_text_atomically(const std::filesystem::path& file, const std::string& text, std::string& error);

} // namespace bdg::genie::toolchains
