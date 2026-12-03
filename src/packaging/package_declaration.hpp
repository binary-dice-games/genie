// MIT License © 2026 Binary Dice Games
/**
 * @file package_declaration.hpp
 * @brief Package declarations (`<name>.package.meta` in `assets/`) and the
 *        assignment of baked files to packages (spec/36_asset_packages
 *        sections 3.1 and 3.2).
 */
#pragma once

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace bdg::genie {

/// @brief Suffix of a package declaration file.
inline constexpr const char* kPackageMetaSuffix = ".package.meta";

/// @brief One parsed `<name>.package.meta`.
struct package_declaration {
  std::string name;                 ///< file stem before `.package.meta`
  std::string dir;                  ///< directory it covers, relative to `assets_dir` ('' = root), '/'-separated
  std::filesystem::path meta_file;  ///< the declaration file
  std::vector<std::string> exclude; ///< globs relative to `dir`
  std::vector<std::string> include; ///< resource-relative globs outside `dir`
  std::string compression = "auto"; ///< `auto`, `store` or `deflate`
  std::string description;
};

/// @brief Whether @p name is a valid package name: 1-128 characters from
///        `[A-Za-z0-9_.-]`, not starting with `.`.
bool valid_package_name(const std::string& name);

/**
 * @brief Glob match over '/'-separated paths: `*` matches within one
 *        segment, `**` across segments, `?` one character.
 */
bool glob_match(const std::string& pattern, const std::string& path);

/// @brief Whether baked file @p rel is editor-only and never packed:
///        thumbnails, `.info` sidecars, the asset cache, `private/`, `.genie/`.
bool is_editor_only_file(const std::string& rel);

/**
 * @brief Parse one declaration file.
 * @param meta_file   The `<name>.package.meta` file.
 * @param assets_dir  The project's source asset root.
 * @param error       Set on failure.
 * @return The declaration, or nullopt on invalid JSON, an invalid name or a
 *         bad key type.
 */
std::optional<package_declaration> parse_package_declaration(
    const std::filesystem::path& meta_file, const std::filesystem::path& assets_dir, std::string& error);

/**
 * @brief Find and parse every declaration under @p assets_dir, sorted by
 *        name. Duplicate names and parse failures are reported in @p errors.
 */
std::vector<package_declaration> scan_package_declarations(
    const std::filesystem::path& assets_dir, std::vector<std::string>& errors);

/// @brief Result of assigning baked files to packages.
struct file_assignment {
  std::map<std::string, std::vector<std::string>> files; ///< package -> sorted resource-relative files
  std::map<std::string, std::string> owner;              ///< file -> package
  std::vector<std::string> unassigned;                   ///< baked files in no package, sorted
  std::vector<std::string> errors;                       ///< files claimed twice, etc.
};

/**
 * @brief Assign every baked file to its package.
 *
 * Baked files are the outputs recorded in `resources_dir`'s asset cache. A
 * file belongs to the declaration whose directory most closely encloses the
 * `.meta` that produced it, minus that declaration's `exclude`; `include`
 * globs add files from elsewhere (an error when another package already
 * owns them). Editor-only files are never assigned.
 */
file_assignment assign_files(const std::vector<package_declaration>& decls, const std::filesystem::path& assets_dir,
    const std::filesystem::path& resources_dir);

/**
 * @brief Path -> declared package lookup for the editor, without a build:
 *        the same rules as assign_files(), refreshed on demand.
 */
class package_lookup {
 public:
  package_lookup() = default;
  /// @brief Rescan declarations and the asset cache.
  void refresh(const std::filesystem::path& assets_dir, const std::filesystem::path& resources_dir);
  /// @brief Package owning resource-relative @p rel, or empty when none.
  std::string find(const std::string& rel) const;
  /// @brief The scanned declarations.
  const std::vector<package_declaration>& declarations() const { return decls_; }
  /// @brief The declaration named @p name, or null.
  const package_declaration* declaration(const std::string& name) const;
  /// @brief Every assigned file of @p package.
  const std::vector<std::string>& files_of(const std::string& package) const;

 private:
  std::vector<package_declaration> decls_;
  file_assignment assignment_;
};

} // namespace bdg::genie
