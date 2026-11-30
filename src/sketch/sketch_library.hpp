// MIT License © 2026 Binary Dice Games
/**
 * @file sketch_library.hpp
 * @brief The symbol library behind the Sketch panel's palette
 *        (spec/32_sketch_layer/DESIGN.md section 7): SVG icons with a
 *        manifest, from a built-in root and an optional project root.
 */
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace bdg::genie {

/// @brief One palette entry.
struct sketch_symbol_entry {
  std::string id;          ///< "lib:tree".
  std::filesystem::path file; ///< Absolute path of the SVG.
  std::string name;
  std::string category;
  std::vector<std::string> tags;
  float default_size[2] = {48.0f, 48.0f};
  std::string default_role;
  std::string description;
};

/// @brief Loaded library: manifest entries merged by id across roots (a later
///        root overrides an earlier one), plus SVGs without a manifest entry
///        (named from the file, categorized by folder).
class sketch_library {
 public:
  /// @brief Loads @p roots in order (built-in first, project last), replaces
  ///        the contents, and installs the id -> file index used by
  ///        `sketch_symbol_document()`.
  /// @return Number of entries.
  std::size_t load(const std::vector<std::filesystem::path>& roots);

  const std::vector<sketch_symbol_entry>& entries() const { return entries_; }
  const sketch_symbol_entry* find(const std::string& id) const;

  /// @brief Distinct categories in entry order.
  std::vector<std::string> categories() const;

  /// @brief Entries matching @p query (all tokens must hit name, tags,
  ///        description or id; empty query matches all), optionally limited to
  ///        @p category, best first (name hits outrank tag hits outrank
  ///        description hits; ties by name).
  std::vector<const sketch_symbol_entry*> search(const std::string& query, const std::string& category = {}) const;

  /// @brief Problems found while loading (unreadable manifest, missing file).
  const std::vector<std::string>& warnings() const { return warnings_; }

 private:
  std::vector<sketch_symbol_entry> entries_;
  std::vector<std::string> warnings_;
};

} // namespace bdg::genie
