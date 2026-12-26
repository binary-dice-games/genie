// MIT License © 2026 Binary Dice Games
/**
 * @file meta_merge.hpp
 * @brief Three-way merge of the JSON documents an import generates and the
 *        editor edits (spec/65_import_pipeline/DESIGN.md section 7).
 *
 * Includes nlohmann_json, so only `.cpp` files of `genie_toolchains` and its
 * tests may include it.
 */
#pragma once

#include <nlohmann/json.hpp>

#include <optional>
#include <string>
#include <vector>

namespace bdg::genie::toolchains {

/// @brief Whether two documents are equal, whatever the order of their keys.
bool same_json(const nlohmann::ordered_json& a, const nlohmann::ordered_json& b);

/**
 * @brief Merge the changes from @p base to @p theirs into @p mine.
 *
 * What only one side changed is taken from that side, a deletion included.
 * Objects merge by key and arrays of objects by entry, matched by `"image"`,
 * `"name"` and `"role"`; other values are taken whole. Where both sides
 * changed a value differently, @p mine stays.
 * @param base      What the last import wrote; `nullopt`: nothing.
 * @param conflicts Gets the path of each value that differs on all sides
 *                  (`pivots[hero].pivot_px`).
 */
nlohmann::ordered_json merge_meta(const std::optional<nlohmann::ordered_json>& base,
    const nlohmann::ordered_json& mine, const nlohmann::ordered_json& theirs, std::vector<std::string>& conflicts);

} // namespace bdg::genie::toolchains
