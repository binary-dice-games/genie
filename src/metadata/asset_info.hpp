// MIT License © 2026 Binary Dice Games
/**
 * @file asset_info.hpp
 * @brief The `.info` sidecar of an asset (spec/31_agent_metadata/DESIGN.md
 *        section 4): record, patch semantics, atomic write.
 */
#pragma once

#include <nlohmann/json.hpp>

#include <filesystem>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace bdg::genie::metadata {

/// @brief Description/tags of one sub-asset ("atlas#hull").
struct part_info {
  std::string description;
  std::vector<std::string> tags;
};

/// @brief Authored information about an asset.
struct asset_info {
  std::string description;
  std::vector<std::string> tags;
  std::string notes;
  std::vector<std::string> related; ///< <= 16 asset paths.
  std::string license;
  std::string authored_by = "human"; ///< "human" or "ai".
  std::map<std::string, part_info> parts;
  /// Unknown top-level keys of the file, kept so a rewrite loses nothing.
  nlohmann::ordered_json extra = nlohmann::ordered_json::object();

  bool empty() const {
    return description.empty() && tags.empty() && notes.empty() && related.empty() && license.empty() && parts.empty();
  }
};

/// @brief A malformed or newer-format `.info` file: never overwritten.
struct info_error : std::runtime_error {
  using std::runtime_error::runtime_error;
};

/// @brief Reads @p file; an absent file gives an empty record. Throws
///        `info_error` for malformed JSON or a `"format"` newer than 1.
asset_info read_asset_info(const std::filesystem::path& file);

/// @brief Parses sidecar text (tests, undo).
asset_info parse_asset_info(const std::string& text);

/// @brief Serializes with a stable key order (`ordered_json`); unknown keys last.
std::string serialize_asset_info(const asset_info& info);

/// @brief Applies a patch (DESIGN 6.3): present keys replace (`description`,
///        `notes`, `license`, `tags`, `related`, `authored_by`), `add_tags` /
///        `remove_tags` edit the set, empty string / array clears, absent keys are
///        untouched. `part` selects a sub-asset (then only `description`/`tags`/
///        `add_tags`/`remove_tags` apply). Validates everything first; throws
///        `std::invalid_argument` and changes nothing on a bad patch.
/// @return True if @p info changed.
bool apply_patch(asset_info& info, const nlohmann::json& patch, const std::string& part = {});

/// @brief Atomic write (temp file + rename) of @p text to @p file, creating
///        directories. An empty record removes the file.
void write_asset_info(const std::filesystem::path& file, const asset_info& info);

} // namespace bdg::genie::metadata
