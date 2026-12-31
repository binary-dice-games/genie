// MIT License © 2026 Binary Dice Games
/**
 * @file document_text.hpp
 * @brief Text of scene and prefab sources
 *        (spec/40_binary_baked_assets/DESIGN.md "Scene sources").
 */
#pragma once

#include <nlohmann/json.hpp>

#include <string>

namespace bdg::genie::baked {

/// Numbers per line in an array too long for one line: a row of a tilemap's
/// 16x16 chunk, so painting a tile changes one line.
inline constexpr std::size_t kNumbersPerLine = 16;

/**
 * @brief @p doc as source text: like `dump(2)` with a trailing newline, but
 *        an array of numbers takes one line, or one per `kNumbersPerLine`,
 *        and so does `{"$ints": text}`, a tilemap's chunk.
 *
 * Deterministic, so diffs show only what changed.
 */
std::string document_text(const nlohmann::json& doc);

} // namespace bdg::genie::baked
