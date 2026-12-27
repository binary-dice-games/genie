// MIT License © 2026 Binary Dice Games
/**
 * @file hierarchy_window.hpp
 * @brief genie::hierarchy_window -- Unity/Godot-style scene hierarchy
 *        panel, registered as "HierarchyWindow" in the "genie" bison
 *        namespace.
 */
#pragma once

#include "src/editor/asset_drop.hpp"
#include "src/editor/object_templates.hpp"

#include "src/editor/editor_ui_util.hpp"
#include "src/editor/scene_edits.hpp"
#include "src/editor/scene_path.hpp"
#include "src/events/event.hpp"

#include <ui/forms/form.hpp>
#include <ui/ui_element.hpp>

#include "src/bison/bison_object.hpp"

#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace bdg::genie {

class context;

/**
 * @brief Shows the active layer's objects as real ImGui tree nodes and
 * drives select/create/remove/duplicate/reparent through `editor_manager`
 * (spec/09_editor/DESIGN.md section 3, restyled by
 * spec/21_editor_ux/DESIGN.md section 5). `layers_window` lists the scene and
 * its layers.
 *
 * ## Tree model
 *
 * `refresh_from_scene()` reads the rows from the live scene and rebuilds the
 * widgets if anything but names and the selection changed (those are written
 * to the existing nodes, `refresh_selection()`): one
 * nested `TreeNode` per object of `editor_manager::active_layer()` (icon from
 * `object_icon()`), all with `open_on_arrow` so a label click selects and only
 * the arrow expands. Selecting an object anywhere makes its layer active, so
 * the tree always holds the primary selection. `rows_` is the DFS pre-order
 * list of every node, collapsed or not, so a subtree is always the contiguous
 * run of rows after a node with greater depth. Collapsed state lives
 * server-side in `collapsed_` (object ids), written back from each node's
 * `toggled` event; a node becoming selected expands its ancestors so wish's
 * `TreeNode` can scroll it into view. A non-empty search filter shows matching
 * objects of the layer plus their ancestors, all expanded.
 *
 * ## Events
 *
 * Every refresh goes through `editor_manager`'s channels
 * (`on_editor_scene_changed`/`on_editor_select_object`): `on_event()`
 * mutates through `editor_manager` under the session lock, then dispatches
 * after releasing it. A node's `clicked` (with `ctrl`/`shift`) selects,
 * `activated` (double click) selects and asks the Scene view to frame it
 * (`editor_manager::request_frame()`), `dropped` reparents, and each object
 * node's `ContextMenu` offers Create Child, Rename, Duplicate, Delete and
 * Frame Selected. The menus are `lazy`: a row's items are only built when the
 * user opens its menu (`opening`), since every row has the whole Create list.
 *
 * ## Visibility and locked layers
 *
 * Each object row carries an eye toggling its `"visible"` at its right end
 * (wish `TreeNode` `row_buttons`). A locked layer's rows are neither drag
 * sources nor drop targets and their context menus keep only Frame Selected;
 * `editor_manager::execute()` refuses every other edit to the layer
 * (spec/09_editor/DESIGN.md section 3).
 */
class hierarchy_window : public wish::form {
 public:
  explicit hierarchy_window(bison::dynamic&& base);
  ~hierarchy_window() override;

  /// @brief Called from the `"__setter"_key` prototype method for every
  ///        `set()` call. Intercepts `"scene"` to switch which scene this
  ///        window visualizes and immediately refresh.
  bison::dynamic on_set(const bison::dynamic& patch);

 protected:
  void on_init() override;
  void on_event(bison::key_t widget_id, bison::key_t event_name, const bison::dynamic& payload) override;

 private:
  /// @brief One tree node -- an object, or the play-mode `Globals` heading --
  ///        with just enough addressing to act on it without re-walking the
  ///        scene.
  struct hierarchy_row {
    /// The `Globals` heading: no object.
    bool heading = false;
    /// The owning layer's key.
    bison::key_t layer_key;
    /// Collection key this row occupies in its immediate parent.
    bison::key_t own_key;
    /// Set iff `!heading`.
    std::optional<object_ref> target;
    /// Set iff the immediate parent is another object.
    std::optional<object_ref> parent_object;
    int depth = 0;
    bool has_children = false;
    std::string name;
    std::string icon;
    /// Prefab link (spec/24_prefabs): the `.prefab` path if this row is an
    /// instance root, and whether it is a locked node of an instance.
    std::string prefab_path;
    bool prefab_locked = false;
    /// Agent metadata (spec/31): the object's description (tooltip) and whether
    /// it is ReadOnly for AI agents (shown as a marker).
    std::string agent_description;
    bool agent_read_only = false;
    /// Its layer's `"locked"`: no drag/drop and no editing actions.
    bool layer_locked = false;
    /// An object row's own `"visible"` (spec/37_animation_system 3.1).
    bool object_visible = true;
    /// The play-mode `Globals` root and its objects (spec/43_persistence
    /// section 8): selectable and inspectable, no structural edits.
    bool global = false;
    /// The row's TreeNode element and its context menu (null: none), kept
    /// until the tree is rebuilt.
    wish::ui_element_ptr node;
    wish::ui_element_ptr menu;

    /// @brief What `collapsed_` knows this row by.
    bison::key_t key() const { return target ? target->object_id : own_key; }
  };

  /// @brief A row's tree label.
  static std::string row_label(const hierarchy_row& row);
  /// @brief Everything rebuild_tree() shows except the row names and the
  /// selection, which change on the existing nodes.
  std::string tree_signature() const;
  std::string built_signature_; ///< tree_signature() of the built tree.

  /// What a context-menu item does.
  enum class row_action {
    create_child,
    rename,
    duplicate,
    remove,
    frame,
    create_prefab,
    open_prefab,
    apply_prefab,
    revert_prefab,
    unpack_prefab,
    unpack_prefab_completely,
    add_occluder, ///< Adds an OccluderComponent to a sprite (spec/50_light_occlusion).
  };
  struct menu_binding {
    row_action action;
    int32_t row = -1;
    size_t choice = 0; ///< index into `create_choices_` for create_child
  };
  /// @brief Flip an object's `"visible"` undoably.
  void toggle_visible(context& gs, const object_ref& target);
  /// @brief Stamps the visibility button of object row @p row at order 1.
  void add_object_buttons(context& gs, const std::string& path, const hierarchy_row& row,
                          const bison::dynamic_ptr& children);

  /// @brief A Hierarchy prefab menu action on @p target (spec/24_prefabs).
  void run_prefab_action(context& gs, row_action action, const object_ref& target);
  void refresh_from_scene(context& gs);
  /// @brief After a selection change: marks the rows, without reading the
  /// scene again when it cannot have changed what they show.
  void refresh_selection(context& gs);
  /// @brief Which of `rows_` are selected; expands the ancestors of those.
  /// @return Whether the tree must be read again: that opened a collapsed row,
  /// or a selected object has no row (it may be new).
  bool reveal_selection(const context& gs, std::vector<bool>& selected);
  /// @brief Writes `selected` to the nodes whose state differs.
  void mark_selected(const std::vector<bool>& selected);
  void collect_rows(std::vector<hierarchy_row>& rows, object& obj, bison::key_t own_key, bison::key_t layer_key,
                    std::optional<object_ref> parent_object, int depth);
  /// @brief Append the global tree's rows under a `Globals` root (play mode).
  void collect_global_rows(context& gs, std::vector<hierarchy_row>& rows);
  void rebuild_tree(context& gs, const std::vector<bool>& selected);
  /// @brief Fills row @p row's context menu, which was just asked for, and
  /// empties the one filled before.
  void fill_context_menu(context& gs, int32_t row);
  /// @brief Builds the `+` button's Menu/MenuItem children (class picker).
  void populate_create_choices(context& gs);
  /// @brief Rows matching the search filter (plus their ancestors), or
  ///        every row when the filter is empty.
  std::vector<bool> filter_mask() const;
  /// @brief True if @p row has a collapsed ancestor (hidden in the tree).
  bool hidden_by_collapse(size_t row) const;

  void select_row(context& gs, int32_t idx, bool ctrl, bool shift);
  void on_row_dropped(context& gs, int32_t target_idx, const bison::dynamic& payload);
  void create_child(context& gs, size_t choice, const hierarchy_row& parent);
  /// Creates the object of a dropped Assets-panel tile at @p at, moves it
  /// @p beside a row when set, and selects it. @return Whether it was made.
  bool create_from_dropped_asset(context& gs, const asset_drop_target& at, const bison::dynamic& payload,
      const std::optional<object_drop>& beside = std::nullopt);
  void run_row_action(context& gs, const menu_binding& binding);

  wish::ui_element_ptr tree_ptr_;
  bison::key_t tree_id_{}; ///< The row list: assets dropped below the rows.
  wish::ui_element_ptr btn_create_ptr_;
  wish::ui_element_ptr search_ptr_;
  bison::key_t window_id_;
  bison::key_t search_id_;
  /// `+` menu items: wish id -> class key.
  std::unordered_map<bison::key_t, size_t, bison::key_t, bison::key_t> create_menu_items_;
  /// Flat Create-menu entries (JSON templates + Object subclasses); the menu
  /// items refer to them by index.
  std::vector<create_choice> create_choices_;
  std::vector<std::pair<std::string, std::vector<size_t>>> create_groups_;
  stamped_elements create_menu_elements_;
  /// Elements of the last rebuild_tree() (nodes, empty context menus).
  stamped_elements tree_elements_;
  /// Items of the one filled context menu, and that menu.
  stamped_elements menu_elements_;
  wish::ui_element_ptr filled_menu_;
  bison::key_t filled_menu_row_{}; ///< hierarchy_row::key() it belongs to.
  /// TreeNode wish id -> rows_ index (clicked/activated/toggled/dropped).
  std::unordered_map<bison::key_t, int32_t, bison::key_t, bison::key_t> row_id_to_index_;
  /// Context menu wish id -> rows_ index ("opening").
  std::unordered_map<bison::key_t, int32_t, bison::key_t, bison::key_t> menu_id_to_row_;
  /// Context-menu item wish id -> what it does.
  std::unordered_map<bison::key_t, menu_binding, bison::key_t, bison::key_t> menu_items_;
  /// Object row eye button wish id -> its object.
  std::unordered_map<bison::key_t, object_ref, bison::key_t, bison::key_t> visibility_buttons_;

  bison::key_t scene_name_;
  bison::key_t shown_layer_{0U}; ///< The layer the rows were built from.
  /// Scene the rows being collected belong to (scene_name_, or the global
  /// tree while collect_global_rows() runs).
  bison::key_t rows_scene_;
  std::string filter_;
  std::vector<hierarchy_row> rows_;
  std::unordered_set<bison::key_t, bison::key_t, bison::key_t> collapsed_;
  /// Anchor row for shift-click range-select (-1: none yet).
  int32_t last_selected_row_ = -1;

  subscription_id scene_changed_sub_{0};
  subscription_id select_sub_{0};
};

/**
 * @brief Register `hierarchy_window` as `"HierarchyWindow"` in the
 *        `"genie"` bison namespace.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_hierarchy_window();

} // namespace bdg::genie
