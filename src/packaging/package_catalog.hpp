// MIT License © 2026 Binary Dice Games
/**
 * @file package_catalog.hpp
 * @brief `catalog.json`: the build's index of packages, scenes and files,
 *        read by the player before any mount (spec/36_asset_packages
 *        section 3.3).
 */
#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace bdg::genie {

/// @brief Catalog format this engine reads and writes.
inline constexpr int kCatalogFormat = 1;

/// @brief One package listed in the catalog.
struct catalog_package {
  std::string name;
  std::string file;      ///< file name inside `packages_dir`
  std::uint64_t size = 0;
  std::string build_id;  ///< build that wrote the package
  std::string description;
};

/// @brief The parsed catalog.
struct package_catalog {
  int format = kCatalogFormat;
  std::string build_id;
  std::string startup_package;
  std::vector<catalog_package> packages;
  /// scene path -> packages it needs (own package first, startup package excluded)
  std::map<std::string, std::vector<std::string>> scenes;
  /// file path -> owning package
  std::map<std::string, std::string> files;

  /// @brief The package entry named @p name, or null.
  const catalog_package* find_package(const std::string& name) const;
  /// @brief Package owning @p path, or empty.
  std::string package_of(const std::string& path) const;

  /// @brief Serialize as JSON text.
  std::string to_json() const;
  /**
   * @brief Parse JSON text.
   * @throws std::runtime_error on invalid JSON, a missing key or a format
   *         newer than kCatalogFormat.
   */
  static package_catalog from_json(const std::string& text);
  /// @brief Read and parse @p file. @throws std::runtime_error.
  static package_catalog read(const std::filesystem::path& file);
};

/// @brief Write @p text to @p file via a temporary file and rename.
/// @throws std::runtime_error on failure.
void write_file_atomically(const std::filesystem::path& file, const std::string& text);

} // namespace bdg::genie
