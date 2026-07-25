// MIT License © 2026 Binary Dice Games
/**
 * @file hierarchy_window.hpp
 * @brief genie::hierarchy_window -- Unity/Godot-style scene hierarchy
 *        window, registered as "HierarchyWindow" in the "genie" bison
 *        namespace.
 */
#pragma once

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
 * @brief Visualizes a scene's layer/object tree, lets the user select a
 * node, and create/remove objects -- the first component of genie's editor
 * (see `src/editor/DESIGN.md`).
 *
 * Built the same way `FileDialog` builds its UI (`wish::form`, a hardcoded
 * JSON layout imported in `on_init()`), but unlike `FileDialog` it does not
 * receive its data via a client-visible field pushed from outside -- it
 * reads `genie::context::scene_manager` directly in-process, since genie's
 * app runs `genie::standalone` (no RMI transport).
 *
 * ## Data flow: everything goes through editor_manager's events
 *
 * `refresh_from_scene()` rebuilds every row from the live scene. It is
 * called from exactly two places: once, directly, at the end of `on_init()`
 * (dispatch context), and from the `"on_editor_scene_changed"`/
 * `"on_editor_select_object"` subscriptions registered there. Every
 * mutating action this window itself performs (create, remove, select)
 * goes through `editor_manager`, which only `send()`s -- never
 * `dispatch()`s. `on_event()` calls `event_manager::dispatch()` itself,
 * *after* releasing its own session lock, so the subscribed handler's
 * `refresh_from_scene()` call runs in a safe, lock-free context (mirroring
 * exactly where `FileDialog`'s own handlers mutate `ui_objects` -- see
 * `on_event()`'s implementation comment for why dispatching from inside a
 * render function, e.g. `render_viewport()`, would deadlock instead).
 * There is deliberately no "I just mutated, let me refresh inline" branch
 * anywhere -- every refresh, whether triggered by this window's own action
 * or (in the future) some other component's, goes through the same
 * subscription.
 *
 * ## Row addressing and expand/collapse
 *
 * Each visible row is either a layer (top-level, addressed by its own
 * `scene::"layers"` collection key) or an object (addressed by its stable
 * `"id"`, via `object_ref` -- see `scene_path.hpp`). `Table`'s per-row hit
 * test is a single invisible `Selectable` spanning the whole row (see
 * `render_table()`), so a *separate* interactive expand/collapse widget
 * layered into the same row cannot be relied on to receive its own
 * independent click distinctly from the row's -- this window instead uses
 * `Table`'s already-reliable single/double-click distinction: single-click
 * (`"row_selected"`) selects, double-click (`"row_activated"`) toggles
 * expand/collapse on a non-leaf row. Collapsed state is server-side only
 * (`collapsed_`, keyed by object id or layer key), never a client-visible
 * field.
 *
 * ## Multi-selection
 *
 * `row_selected`'s payload now carries `ctrl`/`shift` (wish's `Table`, see
 * its own DESIGN.md-adjacent doc comment). A plain click calls
 * `editor_manager::select()` (replace-with-one, as before); ctrl-click calls
 * `toggle_selection()`; shift-click range-selects from `last_selected_row_`
 * (the last row acted on by a plain or ctrl click -- not moved by a
 * shift-click itself, matching Explorer/Finder's own anchor convention) to
 * the clicked row, via `set_selection()` -- `editor_manager` has no notion
 * of row order, so only this window (which owns `rows_`) can compute the
 * range. `rebuild_table_rows()` marks every currently-selected row
 * (`editor_manager::is_selected()`), not just the primary one.
 *
 * ## Reparenting via drag-and-drop
 *
 * Every object row is a drag source (`drag_type`/`drag_payload` carrying its
 * `object_ref::object_id` as a decimal string -- `scene_name_` is already
 * fixed for this window, so it doesn't need to ride along); every row
 * (object or layer) is a drop target (`drop_type`) -- dropping onto an
 * object row nests the dragged object under it, dropping onto a layer row
 * makes it a top-level object of that layer. `row_id_to_index_` maps each
 * row's own `__wish_id` to its `rows_` index so `on_event()`'s `"dropped"_key`
 * branch can find the target row by widget id (the *only* widget-id-driven
 * event this window routes to a *dynamic* set of ids, unlike the fixed
 * `window_id_`/`table_id_`/button ids). `on_row_dropped()` rejects a
 * self-drop and a drop onto the dragged object's own descendant (`rows_` is
 * a DFS pre-order walk, so a subtree is always a contiguous index range) and
 * is a no-op if the drop wouldn't actually change the object's parent,
 * before building a `reparent_object_command`.
 *
 * ## Create-by-class picker
 *
 * `btn_create` is a `MenuButton` (`extern/wish`'s button that opens a popup
 * menu on click, added alongside this feature): clicking it shows a
 * category-grouped menu of every registered `genie::object` descendant
 * (see `object.hpp`'s "Subclassing for scripting/extension" doc comment
 * for how a subclass registers), and picking one creates that concrete
 * type. `populate_create_choices()` (called once from `on_init()` -- the
 * class registry is fully populated by `register_engine_classes()` before
 * any window exists and never changes afterward, unlike the Inspector's
 * own per-refresh "Add Component" combo, which also depends on which
 * classes are already attached to the current selection) reflects
 * `dynamic::getRegistry()`'s `"genie"` namespace, walking each class's
 * `PARENT` chain *transitively* (`class_inherits_from_object()`, not the
 * one-level check `inspector_window.cpp` uses for direct `Component`
 * subclasses -- an `object` descendant may itself be subclassed further)
 * to find every class that is `"Object"_key` or descends from it, and
 * builds one `Menu` child per distinct `Category` (sorted), each holding
 * one `MenuItem` per class in that category (labeled by `DisplayName`,
 * also sorted) -- directly under `btn_create`'s own `"children"` field,
 * the same "dynamically build a subtree, stamp fresh `__wish_id`s and
 * `context::ui_objects` paths" idiom `rebuild_table_rows()` uses for table
 * rows. Each `MenuItem`'s own `__wish_id` maps to its class key in
 * `create_menu_items_`, so `on_event()` routes a `MenuItem`'s `"clicked"`
 * straight to `on_create_menu_item_clicked()` by that specific widget's id
 * -- there is no shared "selected index" state to read back, unlike a
 * `Combo`.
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
  /// @brief One visible row -- either a layer or an object -- with just
  ///        enough addressing to act on it (select/create/remove) without
  ///        re-deriving anything from `object_parent` userdata.
  struct hierarchy_row {
    bool is_layer = false;
    /// This row's own layer key if `is_layer`; otherwise the *owning*
    /// layer's key (needed to resolve_layer() for create/remove).
    bison::key_t layer_key;
    /// Collection key this row occupies in its immediate parent (this
    /// layer's key within `scene::"layers"` for a layer row; the
    /// `"objects"`/`"children"` key within its parent for an object row).
    /// Only meaningful for object rows in this iteration (used by
    /// `remove_object_command`'s `removed_key`) -- layers are never
    /// removed here.
    bison::key_t own_key;
    /// Set iff `!is_layer`.
    std::optional<object_ref> target;
    /// Set iff `!is_layer` and this object's immediate parent is another
    /// object (as opposed to being a top-level object of `layer_key`).
    std::optional<object_ref> parent_object;
    int depth = 0;
    bool has_children = false;
    bool collapsed = false;
    /// Precomputed indent + expand-glyph + name, used directly as the
    /// row's `Label` text.
    std::string label;
  };

  void refresh_from_scene(context& gs);
  void append_object_rows(std::vector<hierarchy_row>& rows, object& obj, bison::key_t own_key,
                           bison::key_t layer_key, std::optional<object_ref> parent_object, int depth);
  void rebuild_table_rows(context& gs, const std::vector<object_ref>& selected);
  /// @brief Builds `btn_create_ptr_`'s Menu/MenuItem children and
  ///        `create_menu_items_` -- see the class doc comment's
  ///        "Create-by-class picker" section.
  void populate_create_choices(context& gs);

  void on_row_selected(context& gs, const bison::dynamic& payload);
  void on_row_activated(context& gs, const bison::dynamic& payload);
  void on_row_dropped(context& gs, bison::key_t target_widget_id, const bison::dynamic& payload);
  void on_create_menu_item_clicked(context& gs, bison::key_t widget_id);
  void on_btn_remove_clicked(context& gs);

  wish::ui_element_ptr table_ptr_;
  wish::ui_element_ptr btn_create_ptr_;
  bison::key_t window_id_;
  bison::key_t table_id_;
  bison::key_t btn_remove_id_;
  /// Every MenuItem `__wish_id` built by `populate_create_choices()`,
  /// mapped to the (registered object-descendant class key, its
  /// DisplayName) that item creates -- see `on_create_menu_item_clicked()`.
  std::unordered_map<bison::key_t, std::pair<bison::key_t, std::string>, bison::key_t, bison::key_t>
      create_menu_items_;
  /// Every `__wish_id` handed out to a row/label element by the last
  /// `rebuild_table_rows()` call, so the next call can erase them from
  /// `ctx().objects` before creating fresh ones -- an element needs a
  /// registered `__wish_id` to be observable at all through wish's
  /// automation module (it correlates hit-test entries by that id, not by
  /// tree position), but nothing else ever destroys these on our behalf
  /// since dynamically-rebuilt rows aren't part of `on_init()`'s one-time
  /// registration.
  std::vector<bison::key_t> row_wish_ids_;
  /// Synthetic dot-paths handed out alongside `row_wish_ids_`, registered
  /// into `context::ui_objects` so dynamically-rebuilt rows are also
  /// visible to `automation::build_tree_snapshot()` (which walks
  /// `ui_objects` by path -- see its doc comment -- not `ctx().objects`,
  /// so the `__wish_id` stamp alone does not make a row observable via
  /// `get_tree()`/`get_widget()`). Erased and repopulated every rebuild,
  /// same lifecycle as `row_wish_ids_`.
  std::vector<std::string> row_ui_paths_;
  /// Maps each row's own `TableRow` `__wish_id` (from `row_wish_ids_`) to its
  /// index in `rows_`, so `on_event()`'s `"dropped"_key` branch can resolve
  /// the drop's target row -- see the class doc comment's "Reparenting via
  /// drag-and-drop" section. Erased and repopulated every rebuild, same
  /// lifecycle as `row_wish_ids_`.
  std::unordered_map<bison::key_t, int32_t, bison::key_t, bison::key_t> row_id_to_index_;

  bison::key_t scene_name_;
  std::vector<hierarchy_row> rows_;
  std::unordered_set<bison::key_t, bison::key_t, bison::key_t> collapsed_;
  /// Anchor row for shift-click range-select -- the last row acted on by a
  /// plain or ctrl click (never moved by a shift-click itself). `-1` means
  /// no anchor yet (a shift-click before any other click is treated as a
  /// plain select of just the clicked row).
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
