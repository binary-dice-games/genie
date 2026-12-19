// MIT License © 2026 Binary Dice Games
/**
 * @file prefab_manager.hpp
 * @brief genie::prefab_manager -- per-session prefab service: instantiate,
 *        create, sync, apply, revert, unpack (spec/24_prefabs/DESIGN.md).
 *        Registered as "__GeniePrefabManager".
 */
#pragma once

#include "src/assets/asset_manager.hpp"
#include "src/assets/prefab_asset.hpp"
#include "src/events/event_manager.hpp"
#include "src/scene/object.hpp"
#include "src/scene/prefab_instance_component.hpp"
#include "src/server/scene_manager.hpp"

#include "src/bison/bison_object.hpp"

#include <array>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

namespace bdg::genie {

class prefab_manager;
using prefab_manager_ptr = std::shared_ptr<prefab_manager>;

/// @brief Which override records an apply/revert covers. Unset members
///        match everything.
struct override_filter {
  /// Only records at or under this node path (relative to the outermost
  /// instance root).
  std::optional<std::vector<bison::key_t>> path;
  /// Only records of this component class (0 = the object's own fields).
  std::optional<bison::key_t> component;
  /// Only field records of this field.
  std::optional<bison::key_t> field;
  /// With `path`: only records of exactly that node, not of its descendants
  /// (the Inspector's per-field Revert/Apply).
  bool exact_path = false;
};

/**
 * @brief Per-session prefab service.
 *
 * Every method must run with the session write lock held (inside an RMI
 * dispatch or an editor command) and never takes it itself. Failures throw
 * `std::runtime_error`. Nothing here is undoable by itself; the editor's
 * prefab commands wrap these calls.
 */
class prefab_manager : public bison::dynamic {
 public:
  /// @brief A prefab expanded with its nested instances up to date.
  struct expanded {
    std::shared_ptr<object> root; ///< Fresh subtree, object ids 0.
    std::string
        revision; ///< Combined revision of the prefab and every nested prefab.
    std::unordered_set<bison::hash_t> root_nodes; ///< Node ids the root owns.
  };

  static prefab_manager_ptr instantiate(
      std::filesystem::path resource_dir,
      asset_manager_ptr assets,
      scene_manager_ptr scenes,
      event_manager_ptr events);

  prefab_manager(
      bison::dynamic&& base,
      std::filesystem::path resource_dir,
      asset_manager_ptr assets,
      scene_manager_ptr scenes,
      event_manager_ptr events);

  /**
   * @brief Load @p path (synchronously) and expand it.
   * @throws std::runtime_error if it or a nested prefab cannot be loaded,
   *         or the nesting is cyclic or deeper than 16.
   */
  expanded expand(const std::string& path) const;

  /**
   * @brief Build a linked instance of @p path that is not attached to any
   *        scene yet: fresh object ids, the root's link component set up.
   *        The caller attaches it (game scripts do, to register its scripts).
   * @throws std::runtime_error if the prefab cannot be expanded.
   */
  std::shared_ptr<object> make_instance(const std::string& path) const;

  /**
   * @brief Create a linked instance of @p path in a loaded scene.
   *
   * @param scene_name  Loaded scene to add it to.
   * @param layer_key   Layer for a top-level instance; ignored when
   *                    @p parent is set. Unset: the scene's first layer.
   * @param parent      Object to add it under, or null.
   * @param name        Root name; empty keeps the prefab root's name.
   * @param position    Root position (x, y, z; z is the height in world
   *                    units). A PoseComponent is added if needed.
   * @return The new root object (owned by the scene).
   * @throws std::runtime_error on a load/expand failure or a missing
   *         scene/layer.
   */
  std::shared_ptr<object> instantiate_prefab(
      const std::string& path,
      bison::key_t scene_name,
      std::optional<bison::key_t> layer_key,
      object* parent,
      const std::string& name,
      std::optional<std::array<float, 3>> position);

  /**
   * @brief Save @p obj's subtree as prefab @p path and link @p obj to it.
   *
   * An instance root is unpacked first, so the new prefab is an original.
   * @throws std::runtime_error if @p obj is a locked prefab node, @p path
   *         exists and @p overwrite is false, or the result is cyclic (the
   *         previous file content is restored).
   */
  std::shared_ptr<prefab_asset>
  create_from_object(object& obj, const std::string& path, bool overwrite);

  /**
   * @brief Write the matching overrides (and, unless the filter names a
   *        component or field, the added objects) of the outermost instance
   *        containing @p node into its prefab, save it, and sync every
   *        loaded instance.
   * @return Number of records/objects applied.
   * @throws std::runtime_error if @p node is not in an instance or the
   *         prefab cannot be loaded or written.
   */
  size_t apply(object& node, const override_filter& filter);

  /**
   * @brief Drop the matching overrides (and, unless the filter names a
   *        component or field, the added objects) and restore prefab values.
   * @return Number of records/objects reverted.
   */
  size_t revert(object& node, const override_filter& filter);

  /**
   * @brief Break the link of outermost instance @p root: remove its
   *        component and clear the node ids it owns. Its overrides of
   *        nested instances move to those instances. With @p completely,
   *        nested instances are unpacked too.
   * @throws std::runtime_error if @p root is not an outermost instance root.
   */
  void unpack(object& root, bool completely);

  /**
   * @brief Bring outermost instance @p root up to date with its prefab.
   * @param force  Sync even if `"synced_revision"` already matches.
   * @return Whether anything was synced.
   * @throws std::runtime_error if the prefab cannot be expanded.
   */
  bool sync_instance(object& root, bool force = false);

  /// @brief Sync every out-of-date outermost instance in @p sc (a failing
  ///        one is logged and left as is). @return Instances synced.
  size_t sync_scene(scene& sc, bool force = false);

  /// @brief sync_scene() for every loaded scene; sends
  ///        `"on_editor_scene_changed"` if anything changed.
  size_t sync_all(bool force = false);

  /**
   * @brief Check that saving @p tree as prefab @p path keeps nesting
   *        acyclic and every nested prefab loadable.
   * @throws std::runtime_error naming the cycle or the failing prefab.
   */
  void check_nesting(const std::string& path, object& tree) const;

  /// @brief Every loaded instance root (outermost or nested) of @p path.
  std::vector<object*> find_instances(const std::string& path) const;

  /// @brief A sandboxed baked prefab as JSON source text. @return nullopt
  ///        if it does not exist or is not a current baked prefab.
  std::optional<std::string> read_file(const std::string& path) const;

  /**
   * @brief Save prefab JSON source @p text: bake it into the sandbox file
   *        @p path (the encoder the `prefab` toolchain uses), write the
   *        source and its `"prefab"` `.meta` into the project's source tree
   *        when there is one, and update the cached asset.
   * @throws std::runtime_error if @p text is not a valid prefab or a file
   *         cannot be written.
   */
  void write_prefab(const std::string& path, const std::string& text);

  /// @brief Remove a sandboxed prefab file and its cached asset; with a
  ///        source directory, also its JSON source and `"prefab"` `.meta`.
  void delete_prefab(const std::string& path);

  /// @brief The scene holding @p obj, or null.
  scene* scene_of(const object& obj) const;

 private:
  std::filesystem::path resource_dir_;
  asset_manager_ptr assets_;
  scene_manager_ptr scenes_;
  event_manager_ptr events_;

  std::shared_ptr<prefab_asset> load_prefab(const std::string& path) const;
  expanded expand_impl(const std::string& path, std::vector<std::string>& stack)
      const;
  std::filesystem::path resolve(const std::string& path) const;
};

/// @brief Assign deterministic `"prefab_node"` ids to every node of @p root's
///        subtree lacking one (derived from the parent's id and the child's
///        collection key), so a hand-edited prefab still matches across loads.
void assign_missing_prefab_ids(object& root);

/// @brief Every outermost instance root in @p sc.
std::vector<object*> outermost_instances(scene& sc);

void register_prefab_manager();

} // namespace bdg::genie
