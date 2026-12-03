// MIT License © 2026 Binary Dice Games
/**
 * @file package_commands.hpp
 * @brief Undoable edits of a scene's linked packages
 *        (spec/36_asset_packages section 6.6).
 */
#pragma once

#include "src/editor/editor_command.hpp"

#include <string>
#include <vector>

namespace bdg::genie {

/**
 * @brief Replaces a scene's `"packages"` list (its linked packages). Undo
 *        restores the previous list. Duplicates and empty names are dropped
 *        (`scene::set_packages()`).
 */
class set_scene_packages_command : public editor_command {
 public:
  set_scene_packages_command(bison::key_t scene_name, std::vector<std::string> packages);

  /// @brief Link @p package to the scene's current list (no-op command when
  ///        already linked: applied() is false).
  static std::unique_ptr<set_scene_packages_command> link(
      context& ctx, bison::key_t scene_name, const std::string& package);
  /// @brief Unlink @p package from the scene's current list.
  static std::unique_ptr<set_scene_packages_command> unlink(
      context& ctx, bison::key_t scene_name, const std::string& package);

  void redo(context& ctx) override;
  void undo(context& ctx) override;
  std::string description() const override { return "Set Linked Packages"; }
  std::string describe(context& ctx) const override;
  history_kind kind() const override { return history_kind::property; }

  /// @brief The list the command sets.
  const std::vector<std::string>& packages() const { return new_; }

 private:
  bison::key_t scene_name_;
  std::vector<std::string> new_;
  std::vector<std::string> old_;
  bool captured_ = false;
};

/**
 * @brief The objects of @p sc that use a file of @p package (by spec/35
 *        dependency discovery on each object), as display names; used to
 *        warn before unlinking. Loose-file mode: files are mapped to
 *        packages through the session's declarations.
 */
std::vector<std::string> objects_using_package(context& ctx, bison::key_t scene_name, const std::string& package);

/// @brief The scene the editor's package filter follows: the editor's
///        active scene, else the scene manager's active one (id 0: none).
bison::key_t edited_scene(context& ctx);

/// @brief The visible set of loaded scene @p scene_name: own package,
///        startup package, linked packages (DESIGN section 3.4). Empty when
///        the scene is unknown or the project declares no packages.
std::vector<std::string> scene_visible_set(context& ctx, bison::key_t scene_name);

/// @brief The package of resource-relative @p asset_path (an atlas image's
///        `#<name>` suffix is ignored) when it is not in @p scene_name's
///        visible set; empty when the file is in no package or is visible.
std::string unlinked_package_of(context& ctx, bison::key_t scene_name, const std::string& asset_path);

/**
 * @brief Links the package of a dropped asset first, as one undo step with
 *        the drop (DESIGN section 6.6).
 *
 * When @p asset_path's package is outside @p scene_name's visible set, the
 * constructor opens an editor command group (unless one is open) and runs
 * the link command; the destructor closes the group, so the drop command
 * executed in between joins the same undo step. Otherwise it does nothing.
 */
class drop_link_scope {
 public:
  drop_link_scope(context& ctx, bison::key_t scene_name, const std::string& asset_path);
  ~drop_link_scope();
  drop_link_scope(const drop_link_scope&) = delete;
  drop_link_scope& operator=(const drop_link_scope&) = delete;

  /// @brief The package linked, or empty.
  const std::string& linked() const { return linked_; }

 private:
  context& ctx_;
  std::string linked_;
  bool group_ = false;
};

} // namespace bdg::genie
