// MIT License © 2026 Binary Dice Games
/**
 * @file importer.hpp
 * @brief The importers genie ships (`tools/import/`) and how they are run
 *        (spec/65_import_pipeline/DESIGN.md section 6).
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace bdg::genie::toolchains {

/// @brief One entry of the importer registry.
struct importer_info {
  std::filesystem::path script;
  uint32_t version = 0; ///< Raised when its output changes: imports run again.
};

/// @brief Name of the registry file in the importers' directory.
inline constexpr const char* kImporterRegistryName = "importers.json";

/**
 * @brief The directory holding the importer scripts: the source tree's in a
 *        developer build, else `tools/import` beside the asset processor.
 * @param processor_dir Directory of `genie_asset_processor`; empty: unknown.
 * @return An empty path if there is none.
 */
std::filesystem::path find_importers_dir(const std::filesystem::path& processor_dir);

/// @brief Read the registry in @p dir. @return `nullopt` if it is missing or
///        damaged.
std::optional<std::map<std::string, importer_info>> read_importers(const std::filesystem::path& dir);

/// @brief The Python to run importers with: @p preferred if set, else the
///        environment variable `GENIE_PYTHON`, else the first of `python3`
///        and `python` that starts. Empty: none.
std::string find_python(const std::string& preferred);

/// @brief One run of an importer.
struct importer_request {
  std::vector<std::filesystem::path> sources;
  std::string name;                 ///< The imported asset's.
  std::string options = "{}";       ///< JSON object.
  std::filesystem::path base_dir;   ///< Options naming a file are relative to it.
  std::filesystem::path assets_dir; ///< Where it writes: a staging folder.
  std::filesystem::path work_dir;   ///< Existing folder for the request and report.
};

/// @brief How a run ended.
struct importer_result {
  enum class status {
    done,
    unavailable, ///< A Python module it needs is not installed.
    failed,
  };
  status state = status::failed;
  std::string error;
  std::vector<std::filesystem::path> inputs; ///< Every file it read.
};

/// @brief Run @p script with @p python and wait. Its output goes to @p log,
///        line by line.
importer_result run_importer(const std::string& python, const std::filesystem::path& script,
    const importer_request& request, const std::function<void(const std::string&)>& log);

} // namespace bdg::genie::toolchains
