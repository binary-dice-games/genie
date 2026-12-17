// MIT License © 2026 Binary Dice Games
/**
 * @file hierarchy_window.hpp
 * @brief genie::hierarchy_window -- Unity/Godot-style scene hierarchy
 *        panel, registered as "HierarchyWindow" in the "genie" bison
 *        namespace.
 */
#pragma once

#include "src/editor/object_templates.hpp"

#include "src/editor/editor_ui_util.hpp"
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
 * @brief Shows a scene's layer/object tree as real ImGui tree nodes and
 * drives select/create/remove/duplicate/reparent through `editor_manager`
 * (spec/09_editor/DESIGN.md section 3, restyled by
 * spec/21_editor_ux/DESIGN.md section 5).
 *
 * ## Tree model
 *
 * `refresh_from_scene()` rebuilds the whole tree from the live scene: a
 * scene root `TreeNode` (not selectable), one `TreeNode` per layer, and one
 * nested `TreeNode` per object (icon from `object_icon()`), all with
 * `open_on_arrow` so a label click selects and only the arrow expands.
 * `rows_` is the DFS pre-order list of every *addressable* node (layers and
 * objects, collapsed or not), so a subtree is always the contiguous run of
 * rows after a node with greater depth -- the property range-select, the
 * reparent descendant guard and multi-remove's ancestor skip rely on.
 * Collapsed state lives server-side in `collapsed_` (object id or layer
 * key), written back from each node's `toggled` event; a node becoming
 * selected expands its ancestors so wish's `TreeNode` can scroll it into
 * view. A non-empty search filter shows matching objects plus their
 * ancestors, all expanded.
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
 * Frame Selected.
 *
 * ## Layer visibility and lock
 *
 * Each layer row carries two buttons at its right end (wish `TreeNode`
 * `row_buttons`): an eye toggling the layer's `"visible"` and a padlock
 * toggling its `"locked"`, each one undoable `set_layer_field_command`. A
 * locked layer's rows are neither drag sources nor drop targets and their
 * context menus keep only Frame Selected; `editor_manager::execute()` refuses
 * every other edit to the layer (spec/09_editor/DESIGN.md section 3).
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
  /// @brief One addressable tree node -- a layer or an object -- with just
  ///        enough addressing to act on it without re-walking the scene.
  struct hierarchy_row {
    bool is_layer = false;
    /// Layer rows only: a sketch layer (holds sketch elements, never objects).
    bool is_sketch = false;
    /// Layer rows only: parallax summary shown in the label (e.g. "x0.5").
    std::string parallax;
    /// This row's own layer key if `is_layer`; otherwise the owning layer's.
    bison::key_t layer_key;
    /// Collection key this row occupies in its immediate parent.
    bison::key_t own_key;
    /// Set iff `!is_layer`.
    std::optional<object_ref> target;
    /// Set iff `!is_layer` and the immediate parent is another object.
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
    /// Layer state (spec/09_editor/DESIGN.md section 3, "Layer visibility
    /// and lock"): a layer row's own `"visible"`/`"locked"`; an object row
    /// carries its layer's, so a locked layer's objects take no drag/drop
    /// and offer no editing actions.
    bool layer_visible = true;
    bool layer_locked = false;
    /// An object row's own `"visible"` (spec/37_animation_system 3.1).
    bool object_visible = true;
    /// The play-mode `Globals` root and its objects (spec/43_persistence
    /// section 8): selectable and inspectable, no structural edits.
    bool global = false;
    /// The row's TreeNode element (rebuilt every refresh).
    wish::ui_element_ptr node;
  };

  /// @brief A row's tree label.
  static std::string row_label(const hierarchy_row& row);
  /// @brief Everything rebuild_tree() shows except the row names.
  std::string tree_signature(context& gs, const std::vector<object_ref>& selected) const;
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
  /// A layer row's visibility/lock toggle button: which layer, which field.
  struct layer_toggle {
    bison::key_t layer_key;
    bison::key_t field; ///< `"visible"` or `"locked"`
    std::optional<object_ref> object; ///< Set for an object row's eye.
  };

  /// @brief Flip @p toggle's layer field through an undoable
  ///        `set_layer_field_command`.
  void toggle_layer_field(context& gs, const layer_toggle& toggle);
  /// @brief Stamps the visibility button of object row @p row at order 1.
  void add_object_buttons(context& gs, const std::string& path, const hierarchy_row& row,
                          const bison::dynamic_ptr& children);
  /// @brief Stamps the visibility and lock buttons of layer row @p row
  ///        (wish `TreeNode` `row_buttons`) into @p children at orders 1, 2.
  void add_layer_buttons(context& gs, const std::string& path, const hierarchy_row& row,
                         const bison::dynamic_ptr& children);

  /// @brief A Hierarchy prefab menu action on @p target (spec/24_prefabs).
  void run_prefab_action(context& gs, row_action action, const object_ref& target);
  /// @brief Instantiate the `.prefab` a "GenieAsset" drop @p payload names
  ///        at the top level of the scene's first layer.
  void instantiate_dropped_prefab(context& gs, const bison::dynamic& payload);
  /// @brief A layer row dropped on another row: reorder the layers.
  void on_layer_dropped(context& gs, size_t target_idx, const std::string& dragged, float rel_y);
  void refresh_from_scene(context& gs);
  void collect_rows(std::vector<hierarchy_row>& rows, object& obj, bison::key_t own_key, bison::key_t layer_key,
                    std::optional<object_ref> parent_object, int depth);
  /// @brief Append the global tree's rows under a `Globals` root (play mode).
  void collect_global_rows(context& gs, std::vector<hierarchy_row>& rows);
  void rebuild_tree(context& gs, const std::vector<object_ref>& selected);
  wish::ui_element_ptr build_context_menu(context& gs, const std::string& path, int32_t row);
  /// @brief Builds the `+` button's Menu/MenuItem children (class picker).
  void populate_create_choices(context& gs);
  /// @brief Rows matching the search filter (plus their ancestors), or
  ///        every row when the filter is empty.
  std::vector<bool> filter_mask() const;
  /// @brief True if @p row has a collapsed ancestor (hidden in the tree).
  bool hidden_by_collapse(size_t row) const;

  void select_row(context& gs, int32_t idx, bool ctrl, bool shift);
  void on_row_dropped(context& gs, int32_t target_idx, const bison::dynamic& payload);
  void create_object(context& gs, size_t choice, std::optional<int32_t> parent_row);
  void remove_selected(context& gs);
  void duplicate_selected(context& gs);
  void run_row_action(context& gs, const menu_binding& binding);

  wish::ui_element_ptr tree_ptr_;
  wish::ui_element_ptr btn_create_ptr_;
  wish::ui_element_ptr search_ptr_;
  bison::key_t window_id_;
  bison::key_t search_id_;
  /// The scene-root TreeNode, a drop target for `.prefab` assets.
  bison::key_t scene_root_id_;
  /// `+` menu items: wish id -> class key.
  std::unordered_map<bison::key_t, size_t, bison::key_t, bison::key_t> create_menu_items_;
  /// Flat Create-menu entries (JSON templates + Object subclasses); the menu
  /// items refer to them by index.
  std::vector<create_choice> create_choices_;
  std::vector<std::pair<std::string, std::vector<size_t>>> create_groups_;
  stamped_elements create_menu_elements_;
  /// Elements of the last rebuild_tree() (nodes, context menus).
  stamped_elements tree_elements_;
  /// TreeNode wish id -> rows_ index (clicked/activated/toggled/dropped).
  std::unordered_map<bison::key_t, int32_t, bison::key_t, bison::key_t> row_id_to_index_;
  /// Context-menu item wish id -> what it does.
  std::unordered_map<bison::key_t, menu_binding, bison::key_t, bison::key_t> menu_items_;
  /// Layer row button wish id -> the layer field it toggles.
  std::unordered_map<bison::key_t, layer_toggle, bison::key_t, bison::key_t> layer_toggles_;

  bison::key_t scene_name_;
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
