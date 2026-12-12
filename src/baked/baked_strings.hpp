// MIT License © 2026 Binary Dice Games
/**
 * @file baked_strings.hpp
 * @brief Baked localization tables (spec/44_game_ui/DESIGN.md section 7.2):
 *        one binary `<lang>.strings` per language and one `.languages`
 *        index per project, written by the `strings` toolchain from wish's
 *        `.lang` text format and read by `localization_manager`.
 */
#pragma once

#include "src/bison/bison_object.hpp"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace bdg::genie::baked {

/// @brief Version of the baked `.strings` and `.languages` formats.
inline constexpr uint32_t kStringsFormatVersion = 1;

/// @brief One language's table.
struct string_table_record {
  std::string language;                                   ///< e.g. "es".
  std::string direction = "ltr";                          ///< "ltr" (only value for now; DESIGN 12).
  std::vector<std::pair<std::string, std::string>> entries; ///< KEY -> text, sorted by key.
  std::vector<std::pair<std::string, std::string>> fonts;   ///< font name -> replacement (DESIGN 7.6).
  std::vector<std::pair<std::string, std::string>> assets;  ///< asset path -> replacement (DESIGN 7.7).
  bool operator==(const string_table_record&) const = default;
};

/// @brief One shipped language in the index.
struct language_entry {
  std::string code;
  std::string name; ///< Native display name ("Español").
  bool operator==(const language_entry&) const = default;
};

/// @brief The project's language index.
struct language_index_record {
  std::string default_language = "en";
  std::vector<language_entry> languages;
  std::vector<std::string> warnings; ///< Build checks (DESIGN 7.2), logged at load.
  bool operator==(const language_index_record&) const = default;
};

/// @brief The baked `.strings` bytes of @p table.
std::vector<uint8_t> encode_string_table(const string_table_record& table);
/// @brief Inverse of encode_string_table().
/// @throws baked_error on a bad or stale file.
string_table_record decode_string_table(const uint8_t* bytes, size_t size);

/// @brief The baked `.languages` bytes of @p index.
std::vector<uint8_t> encode_language_index(const language_index_record& index);
/// @brief Inverse of encode_language_index().
/// @throws baked_error on a bad or stale file.
language_index_record decode_language_index(const uint8_t* bytes, size_t size);

} // namespace bdg::genie::baked
