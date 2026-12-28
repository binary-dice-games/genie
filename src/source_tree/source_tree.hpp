// MIT License © 2026 Binary Dice Games
/**
 * @file source_tree.hpp
 * @brief genie::source_tree -- a project's source assets: its `assets_dir`
 *        plus the external `"folders"` of its `genie.project`, each mounted as
 *        a top-level folder (spec/26_genie_app_and_demos/DESIGN.md section 3.1).
 *
 * A resource path such as `shared/textures/rock.png` names the same asset
 * everywhere; only its source differs: it lies in the folder mounted as
 * `shared`, and it bakes into `<resources_dir>/shared/` like any other. So
 * only code that reads or writes sources needs this class.
 */
#pragma once

#include <filesystem>
#include <functional>
#include <string>
#include <utility>
#include <vector>

namespace bdg::genie {

/// @brief One external folder of a project.
struct source_folder {
  std::string name;          ///< The top-level folder it appears as.
  std::filesystem::path dir; ///< Where it is: absolute, normalized.
};

/// @brief A source location: `dir / rel` is the file.
struct source_location {
  std::filesystem::path dir; ///< The assets folder or an external folder.
  std::string prefix;        ///< `"<name>/"` for an external folder, else empty.
  std::filesystem::path rel; ///< The path inside @ref dir.
};

/**
 * @brief The source assets of a project. A plain path converts to a tree
 *        without external folders; a default one is empty (no sources).
 */
class source_tree {
 public:
  source_tree() = default;
  source_tree(std::filesystem::path root, std::vector<source_folder> folders = {})
      : root_(std::move(root)), folders_(std::move(folders)) {}

  /// @brief The project's own `assets_dir`.
  const std::filesystem::path& root() const { return root_; }
  const std::vector<source_folder>& folders() const { return folders_; }
  /// @brief Whether there are no sources at all.
  bool empty() const { return root_.empty(); }

  /// @brief The folder holding resource path @p rel.
  source_location locate(const std::filesystem::path& rel) const;

  /// @brief Where resource path @p rel is on disk (it need not exist).
  std::filesystem::path resolve(const std::filesystem::path& rel) const;

  /// @brief The resource path of @p file, or an empty path when it lies in
  ///        none of the folders.
  std::filesystem::path relative(const std::filesystem::path& file) const;

  /**
   * @brief Visit every regular file, recursively, of the assets folder and of
   *        each external folder. Unreadable folders are skipped.
   * @param fn     Called with the file on disk and its resource path.
   * @param under  When not empty, only the files below this resource folder.
   */
  void for_each_file(const std::function<void(const std::filesystem::path& file, const std::string& rel)>& fn,
      const std::string& under = {}) const;

 private:
  std::filesystem::path root_;
  std::vector<source_folder> folders_;
};

/**
 * @brief Read and validate the `"folders"` of a manifest.
 *
 * Each entry is a path (`"../shared"`) or `{"path": ..., "name": ...}`, the
 * path relative to @p project_dir (or absolute) and the name defaulting to the
 * folder's own.
 *
 * @param manifest_text  The `genie.project` JSON text.
 * @param project_dir    The directory holding it.
 * @param assets_dir     The project's source folder.
 * @param resources_dir  The project's baked folder.
 * @return The folders in manifest order; empty when there is no `"folders"`.
 * @throws std::runtime_error for a wrong type, a name that is invalid,
 *         reserved, repeated or already a folder of @p assets_dir, a missing
 *         folder, or one overlapping another of the project's folders.
 */
std::vector<source_folder> parse_source_folders(const std::string& manifest_text,
    const std::filesystem::path& project_dir, const std::filesystem::path& assets_dir,
    const std::filesystem::path& resources_dir);

/**
 * @brief The sources a baker of @p assets_dir works on: with the folders of the
 *        `genie.project` in @p project_dir (empty: the parent of
 *        @p assets_dir) when that project's assets are @p assets_dir.
 * @throws std::runtime_error as parse_source_folders(), naming the manifest.
 */
source_tree read_source_tree(const std::filesystem::path& assets_dir, const std::filesystem::path& project_dir = {});

} // namespace bdg::genie
