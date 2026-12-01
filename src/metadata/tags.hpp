// MIT License © 2026 Binary Dice Games
/**
 * @file tags.hpp
 * @brief Tag normalization and matching shared by every agent-metadata
 *        surface (spec/31_agent_metadata/DESIGN.md section 3).
 */
#pragma once

#include <optional>
#include <string>
#include <vector>

namespace bdg::genie::metadata {

constexpr std::size_t kMaxTags = 32;
constexpr std::size_t kMaxTagLength = 48;
constexpr std::size_t kMaxText = 2000;

/// @brief Normalizes one tag: lower-case, whitespace to `-`, only `a-z 0-9 _ - : /`.
///        Characters outside the set are dropped. nullopt when nothing is left.
std::optional<std::string> normalize_tag(const std::string& raw);

/// @brief Normalizes @p raw (dropping empties, deduplicating, keeping order,
///        at most `kMaxTags`). When @p strict is set, an entry that loses
///        characters or is over `kMaxTagLength` throws `std::invalid_argument`
///        naming it (the write path); otherwise it is silently cleaned (reads).
std::vector<std::string> normalize_tags(const std::vector<std::string>& raw, bool strict = false);

/// @brief Splits a comma-separated field into normalized tags.
std::vector<std::string> split_tags(const std::string& csv);
/// @brief Joins tags into the comma-separated field form (`a, b`).
std::string join_tags(const std::vector<std::string>& tags);

/// @brief True if @p tag matches @p pattern: exact, or a `prefix:*` / `prefix*` wildcard.
bool tag_matches(const std::string& tag, const std::string& pattern);

} // namespace bdg::genie::metadata
