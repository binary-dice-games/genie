// MIT License © 2026 Binary Dice Games
/**
 * @file package_manager.hpp
 * @brief Per-session package mounting with reference counts
 *        (spec/36_asset_packages sections 3.7, 4.1, 4.2 and 6.1).
 */
#pragma once

#include "src/packaging/package_catalog.hpp"
#include "src/packaging/package_declaration.hpp"
#include "src/packaging/vfs.hpp"
#include "src/server/project.hpp"

#include "src/bison/bison_object.hpp"
#include "src/bison/bison_sync.hpp"

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace bdg::genie {

class package_manager;
using package_manager_ptr = std::shared_ptr<package_manager>;

/**
 * @brief Mounts packages into the session's `file_system`, counting
 *        references per holder.
 *
 * A holder is a string naming who needs a set of packages: `scene:<name>`
 * for a loaded scene, `job:<id>` for an in-flight async load, `script` for
 * explicit `mount()` calls (counted), `startup` for the permanent startup
 * reference. A package whose count reaches zero is unmounted at the next
 * frame boundary (`process_pending()`), so acquiring a package again in
 * the same frame keeps it open.
 *
 * In loose-file mode (an unbuilt project, the editor) references are kept
 * the same way but nothing is mounted: `vfs` reads disk.
 *
 * Thread safety: every method may be called from any thread (scene loader
 * workers acquire); the state is a `bison::synchronized`.
 */
class package_manager : public bison::dynamic {
 public:
  /// @brief Holder of the permanent startup reference.
  static constexpr const char* kStartupHolder = "startup";
  /// @brief Holder of explicit mount() calls.
  static constexpr const char* kScriptHolder = "script";

  static package_manager_ptr instantiate(file_system_ptr files);
  package_manager(bison::dynamic&& base, file_system_ptr files);

  /**
   * @brief Attach the session's project. For a packaged project, read its
   *        catalog and mount the startup package with the permanent
   *        reference; for a source project, remember its declarations for
   *        find_package() (loose-file mode).
   * @throws std::runtime_error when the catalog cannot be read or the
   *         startup package cannot be mounted.
   */
  void configure(const project& p);

  /// @brief Whether the session reads from packages.
  bool packaged() const;
  /// @brief The catalog (packaged mode), or null.
  const package_catalog* catalog() const;

  /**
   * @brief Add one reference from @p holder to each package in @p names,
   *        mounting those not mounted (packaged mode).
   * @throws std::runtime_error naming the package when one is unknown or
   *         fails validation; nothing is acquired then.
   */
  void acquire(const std::string& holder, const std::vector<std::string>& names);
  /// @brief Drop every reference @p holder has. No-op for an unknown holder.
  void release(const std::string& holder);
  /**
   * @brief Move @p from's references to @p to, dropping what @p to held
   *        before: a scene replacing another under one name, after its
   *        packages were acquired (acquire before release). @p from may be
   *        unknown (the new holder needs nothing).
   */
  void transfer(const std::string& from, const std::string& to);
  /// @brief Drop one reference of @p holder to @p name.
  /// @return false when @p holder held no reference to it.
  bool release_one(const std::string& holder, const std::string& name);

  /**
   * @brief The packages a scene at @p path needs, from the catalog (own
   *        package first, startup package excluded). In loose-file mode
   *        its own package from the declarations: its links are only
   *        known once it is read (acquire_links()).
   * @throws std::runtime_error in packaged mode for a scene not in the
   *         catalog.
   */
  std::vector<std::string> scene_packages(const std::string& path) const;
  /// @brief acquire(holder, scene_packages(path)).
  void acquire_scene(const std::string& holder, const std::string& path);
  /**
   * @brief Loose mode: add @p holder's references to a loaded scene's linked
   *        packages @p links (declared ones, startup excluded), as the
   *        catalog does for a built scene. No-op when packaged (the catalog
   *        already lists them).
   */
  void acquire_links(const std::string& holder, const std::vector<std::string>& links);
  /// @brief Make @p holder hold exactly @p names: acquire them, then drop
  ///        what @p holder held before (acquire before release).
  void replace(const std::string& holder, const std::vector<std::string>& names);

  /// @brief Explicit mount (script/RMI): one more `script` reference.
  void mount(const std::string& name);
  /// @brief Explicit unmount. @throws std::runtime_error when no explicit
  ///        mount of @p name is outstanding (the startup reference and
  ///        scene references cannot be dropped this way).
  void unmount(const std::string& name);

  /// @brief Mounted (or, in loose mode, referenced) packages and their
  ///        reference counts, sorted by name.
  std::vector<std::pair<std::string, int>> mounted() const;
  /// @brief Reference count of @p name (0 when not referenced).
  int references(const std::string& name) const;
  /// @brief Packages at zero references waiting for process_pending().
  std::vector<std::string> pending_unmounts() const;

  /// @brief The package holding @p path (catalog, or declarations in loose
  ///        mode), or empty.
  std::string find_package(const std::string& path) const;

  /// @brief Unmount every package left at zero references. Called at the
  ///        frame boundary (`context::begin_scene_frame()`).
  void process_pending();

  // ── Declarations (editor, spec/36 section 6.6) ──────────────────────────

  /// @brief Every package name: the catalog's (packaged) or the project's
  ///        declarations (loose mode), sorted.
  std::vector<std::string> package_names() const;
  /// @brief The project's startup package (empty when none is set).
  std::string startup_package() const;
  /// @brief The packages a scene at @p scene_path with links @p linked may
  ///        use: its own package, the startup package, then @p linked.
  std::vector<std::string> visible_set_of(const std::string& scene_path, const std::vector<std::string>& linked) const;
  /// @brief Re-scan the project's declarations and the asset cache (loose
  ///        mode; after a bake or a new declaration). No-op when packaged.
  void refresh_declarations();
  /// @brief The declaration file of @p name, relative to the assets
  ///        directory (loose mode), or empty.
  std::string declaration_file(const std::string& name) const;

  /// @brief A hint for a missing file: the package that holds it, and
  ///        whether it is mounted. Empty when nothing is known.
  std::string missing_file_hint(const std::string& path) const;

  // ── Play-mode rehearsal (editor, spec/36 section 4.4) ───────────────────

  /**
   * @brief Turn the play-mode read filter on or off (loose mode only).
   *
   * While on, a read of a file whose package (from the declarations) has no
   * reference -- no loaded scene links it, no script mounted it, it is not
   * the startup package -- fails, as the player would not have it mounted;
   * the refusal is logged once per file. Files in no package are readable
   * and logged once as a warning. Engine files under `genie/` are exempt.
   */
  void set_play_filter(bool on);
  /// @brief Whether the play-mode filter is on.
  bool play_filter() const;

 private:
  struct state {
    bool packaged = false;
    std::filesystem::path packages_dir;
    std::optional<package_catalog> catalog;
    std::optional<package_lookup> lookup; ///< loose mode
    std::filesystem::path assets_dir;     ///< loose mode
    std::filesystem::path resources_dir;  ///< loose mode
    std::string startup_package;
    /// holder -> package -> count
    std::map<std::string, std::map<std::string, int>> holders;
    std::map<std::string, int> counts;
    std::set<std::string> pending;
    bool play_filter = false;
    std::set<std::string> reported; ///< files the play filter logged
  };

  /// @brief The play filter's decision for @p rel (see set_play_filter()).
  std::optional<std::string> play_filter_check(const std::string& rel);

  /// @brief Open and validate @p name against the catalog.
  std::shared_ptr<const mount_source> open_package(const state& s, const std::string& name) const;

  file_system_ptr files_;
  bison::synchronized<state> state_;
  std::weak_ptr<package_manager> self_; ///< for the play filter's callback
};

/// @brief Registers `__GeniePackageManager` and its RMI methods.
void register_package_manager();

} // namespace bdg::genie
