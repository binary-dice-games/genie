// MIT License © 2026 Binary Dice Games
/**
 * @file prefab_commands.hpp
 * @brief Undoable editor commands for prefabs (spec/24_prefabs/DESIGN.md
 *        section 7.2): instantiate, create, apply, revert, unpack.
 *
 * Each wraps one `prefab_manager` call. Create/apply/revert/unpack all use
 * the same mechanism: the first redo() snapshots the affected instance's
 * subtree and prefab file before and after the call; later redo()/undo()
 * restore a snapshot **in place** (matching objects by id, so live objects
 * keep their identity, DESIGN decision D8), write the matching file bytes
 * back, and re-sync every loaded instance.
 */
#pragma once

#include "src/editor/editor_command.hpp"
#include "src/math/view_2d.hpp"
#include "src/server/prefab_manager.hpp"

#include <array>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>

namespace bdg::genie {

/**
 * @brief A free sandbox path `<folder>/<name>.prefab` for a new prefab
 *        (`<name> (1)`, `(2)`, ... when taken). Characters that are unsafe
 *        in a file name become `_`.
 */
std::string unique_prefab_path(
    const std::filesystem::path& resource_dir,
    const std::string& folder,
    const std::string& name);

/**
 * @brief Restore @p live's subtree to equal @p snapshot (a clone taken
 *        earlier), matching nodes by object id: fields and components are
 *        set in place, moved nodes are re-parented, missing nodes are
 *        recreated from the snapshot and extra nodes removed.
 *
 * Evicts and re-dirties the subtree in its layer's quad-tree and relinks
 * parents; the caller reindexes the scene.
 */
void restore_subtree(object& live, const object& snapshot);

/**
 * @brief Base of the snapshot-based prefab commands. Subclasses supply the
 *        manager call; the base keeps the before/after state.
 */
class prefab_snapshot_command : public editor_command {
 public:
  void redo(context& ctx) override;
  void undo(context& ctx) override;
  bool edits_locked_layer(context& ctx) const override;
  history_kind kind() const override {
    return history_kind::prefab;
  }

  /// @brief The error message if the first redo() failed (the command then
  ///        does nothing on later redo/undo); empty on success.
  const std::string& error() const {
    return error_;
  }

 protected:
  /**
   * @param root   The instance (or object) whose subtree the call changes.
   * @param file   The prefab file the call may write ("" for none).
   */
  prefab_snapshot_command(object_ref root, std::string file);

  /// @brief Perform the manager call (first redo only). May throw.
  virtual void perform(context& ctx, prefab_manager& prefabs, object& root) = 0;

  /// @brief The file to snapshot, if only known at perform() time.
  void set_file(std::string file) {
    file_ = std::move(file);
  }

  /// @brief The instance (or object) the call changes.
  const object_ref& root_ref() const {
    return root_;
  }

 private:
  struct state {
    bison::dynamic_ptr subtree{nullptr};
    std::optional<std::string> file_text;
  };

  state capture(context& ctx, object& root) const;
  void restore(context& ctx, const state& s);

  object_ref root_;
  std::string file_;
  bool done_ = false;
  std::string error_;
  state before_;
  state after_;
};

/// @brief Saves an object as a new prefab and links it (create_from_object).
class create_prefab_command : public prefab_snapshot_command {
 public:
  create_prefab_command(object_ref target, std::string path, bool overwrite);
  std::string description() const override;
  std::string describe(context& ctx) const override;

 protected:
  void perform(context& ctx, prefab_manager& prefabs, object& root) override;

 private:
  std::string path_;
  bool overwrite_;
};

/// @brief Applies an instance's overrides to its prefab (apply()).
class apply_prefab_command : public prefab_snapshot_command {
 public:
  /// @param instance_root  The outermost instance root.
  /// @param node           The object the filter's path is relative to (the
  ///                       root, or a node inside it).
  apply_prefab_command(
      object_ref instance_root,
      std::string prefab_path,
      object_ref node,
      override_filter filter);
  std::string description() const override;
  std::string describe(context& ctx) const override;
  size_t count() const {
    return count_;
  }

 protected:
  void perform(context& ctx, prefab_manager& prefabs, object& root) override;

 private:
  object_ref node_;
  override_filter filter_;
  size_t count_ = 0;
};

/// @brief Reverts an instance's overrides (revert()).
class revert_prefab_command : public prefab_snapshot_command {
 public:
  revert_prefab_command(
      object_ref instance_root,
      object_ref node,
      override_filter filter);
  std::string description() const override;
  std::string describe(context& ctx) const override;
  size_t count() const {
    return count_;
  }

 protected:
  void perform(context& ctx, prefab_manager& prefabs, object& root) override;

 private:
  object_ref node_;
  override_filter filter_;
  size_t count_ = 0;
};

/// @brief Breaks an instance's link to its prefab (unpack()).
class unpack_prefab_command : public prefab_snapshot_command {
 public:
  unpack_prefab_command(object_ref instance_root, bool completely);
  std::string description() const override;
  std::string describe(context& ctx) const override;

 protected:
  void perform(context& ctx, prefab_manager& prefabs, object& root) override;

 private:
  bool completely_;
};

/**
 * @brief Instantiates a prefab (instantiate_prefab()). The first redo()
 *        creates the instance; later redo()s re-insert the same objects, like
 *        `create_object_command`.
 */
class instantiate_prefab_command : public editor_command {
 public:
  instantiate_prefab_command(
      std::string path,
      bison::key_t scene_name,
      std::optional<bison::key_t> layer_key,
      std::optional<object_ref> parent,
      std::string name,
      std::optional<std::array<float, 2>> position);

  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override;
  std::string describe(context& ctx) const override;
  history_kind kind() const override {
    return history_kind::create;
  }
  bool edits_locked_layer(context& ctx) const override;

  /// @brief The new root's id (0 before the first redo, or if it failed).
  bison::key_t created_id() const {
    return created_id_;
  }
  const std::string& error() const {
    return error_;
  }

 private:
  std::string path_;
  bison::key_t scene_name_;
  std::optional<bison::key_t> layer_key_;
  std::optional<object_ref> parent_;
  std::string name_;
  std::optional<std::array<float, 2>> position_;
  bison::dynamic_ptr created_{nullptr};
  bison::key_t created_id_{};
  std::optional<object_location> location_;
  std::string error_;
};

/**
 * @brief Instantiates prefab @p path where it is dropped onto the Scene view
 *        of @p scene_name (spec/24_prefabs/DESIGN.md section 7.3).
 *
 * The instance becomes a child of the primary selected object when one of
 * @p scene_name is selected, else a top-level object of the editor's active
 * layer. Its root is placed under @p screen_point: the point is mapped to
 * world space with the target layer's view of @p base, then into the
 * parent's local space. One undo step (with the package link a drop may
 * need, `drop_link_scope`). The selection is left unchanged, so several
 * prefabs can be dropped under the same parent in a row.
 *
 * @param base          The Scene view's on-screen base view.
 * @param screen_point  Drop point in screen pixels.
 * @return The new root's id, or `std::nullopt` if there is no editor, no
 *         target layer, or the command failed (e.g. a locked layer).
 */
std::optional<bison::key_t> drop_prefab_at(
    context& ctx,
    bison::key_t scene_name,
    const std::string& path,
    const view_2d& base,
    vec2 screen_point);

} // namespace bdg::genie
