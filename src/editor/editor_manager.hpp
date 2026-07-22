// MIT License © 2026 Binary Dice Games
/**
 * @file editor_manager.hpp
 * @brief genie::editor_manager -- per-session undo/redo command queue and
 *        transient selection state, registered as "__GenieEditorManager" in
 *        the "genie" bison namespace.
 */
#pragma once

#include "src/editor/scene_path.hpp"
#include "src/events/event_manager.hpp"
#include "src/server/scene_manager.hpp"

#include "src/bison/bison_object.hpp"
#include "src/bison/bison_sync.hpp"

#include <memory>
#include <optional>
#include <vector>

namespace bdg::genie {

class context;
class editor_command;

class editor_manager;
using editor_manager_ptr = std::shared_ptr<editor_manager>;

/**
 * @brief Which transform gizmo the Viewport should draw/drive for the
 * current selection -- set by `TransformToolbar` (iteration 3), read by
 * `render_viewport()`. `none` means the toolbar's "Pan" tool is active: no
 * gizmo is drawn, and click-drag on the viewport pans/zooms the camera
 * instead (see `src/editor/DESIGN.md`).
 */
enum class transform_tool { none, move, rotate, scale };

/**
 * @brief Per-session undo/redo command queue plus transient selection state.
 *
 * Registered as `"__GenieEditorManager"` in the `"genie"` bison namespace.
 * One instance is created per session (mirrors `asset_manager`/
 * `scene_manager`/`event_manager`) and reachable as
 * `genie::context::editor_manager`.
 *
 * ## Undo/redo
 *
 * `execute()` applies an `editor_command`'s `redo()` and pushes it onto the
 * undo stack, clearing the redo stack (the standard "new action invalidates
 * any pending redo" rule). `undo()`/`redo()` pop/push the two stacks
 * symmetrically. Every scene mutation the editor makes goes through
 * `execute()` -- see `src/editor/DESIGN.md` for why the command model is
 * restricted to exactly three primitive kinds (create/remove object, set a
 * field, call a method).
 *
 * ## Selection is not undo-tracked
 *
 * `select()`/`clear_selection()`/`current_selection()` track which object is
 * currently selected in the editor UI. This is deliberately *not* pushed
 * through the undo/redo command queue -- selection is transient UI state,
 * not a scene mutation (matches how Unity treats `Selection.activeGameObject`).
 *
 * ## Multi-selection
 *
 * The selection is really an ordered set (`bison::synchronized<std::vector<object_ref>>`,
 * insertion order, no duplicates) -- `select()` replaces it wholesale with a
 * single entry (a plain click), `toggle_selection()` adds/removes one entry
 * without disturbing the rest (a ctrl-click), and `set_selection()` replaces
 * it wholesale with a caller-supplied list (a shift-click range-select, computed
 * by the Hierarchy window from its own visible row order -- `editor_manager`
 * has no notion of "rows" or their order, so it cannot compute a range itself).
 * `current_selection()` keeps its iteration-1 single-object contract for the
 * consumers that only ever care about one object regardless of how many are
 * selected (`inspector_window`'s field display, the transform gizmo, viewport
 * click-to-select): it returns the *primary* selection, defined as the most
 * recently added entry (`selected_objects().back()`) -- the same object a
 * single plain `select()` would have produced, so existing single-selection
 * consumers need no changes to keep working exactly as before this iteration.
 *
 * ## Event delivery is enqueue-only
 *
 * Every mutating call here ends with `event_manager::send()` -- never
 * `dispatch()`. Dispatching inline at the point of `send()` would risk
 * deadlock (a handler could re-enter `editor_manager`/`event_manager` while
 * a caller up the stack still expects to be mid-mutation) and couple every
 * call to however long subscribers take to run. Draining happens from
 * `render_viewport()`'s existing per-frame pump (`src/imgui/genie_ui_renderer.cpp`)
 * -- see that file's dispatch call and `src/editor/DESIGN.md` for the
 * documented limitation this implies (events only drain while a `Viewport`
 * is actively rendering in the session).
 *
 * Channels published: `"on_editor_scene_changed"_key` (payload-free; every
 * subscriber does a full refresh rather than interpreting a diff) after
 * `execute()`/`undo()`/`redo()`, and `"on_editor_select_object"_key`
 * (payload `{scene_name, object_id}`, or an absent/null payload meaning
 * "selection cleared") after `select()`/`clear_selection()`.
 *
 * Not exposed over RMI -- pure server-side C++ service, like `event_manager`.
 */
class editor_manager : public bison::dynamic {
 public:
  /**
   * @brief Construct a new instance.
   * @param scene_mgr  Session's `scene_manager`, used to resolve command
   *                    targets and drive `scene::reindex_objects()`.
   * @param event_mgr  Session's `event_manager`, used to publish
   *                    `"on_editor_*"` notifications.
   */
  static editor_manager_ptr instantiate(scene_manager_ptr scene_mgr, event_manager_ptr event_mgr);

  /// @brief Construct from a bison base object plus its two dependencies.
  editor_manager(bison::dynamic&& base, scene_manager_ptr scene_mgr, event_manager_ptr event_mgr);

  /// @brief Declared out-of-line (defined where `editor_command` is a
  ///        complete type) so this header doesn't need to include
  ///        `editor_command.hpp` just to destroy the command stacks.
  ~editor_manager();

  /**
   * @brief Apply @p cmd's forward action, push it onto the undo stack, and
   *        clear the redo stack.
   * @param ctx  Per-session context, passed through to `cmd->redo(ctx)`.
   *             Not stored -- see the class threading note in `DESIGN.md`
   *             on why session state is never held as a long-lived member.
   * @param cmd  Command to execute; ownership transfers to the undo stack.
   */
  void execute(context& ctx, std::unique_ptr<editor_command> cmd);

  /// @brief Pop the undo stack, call its `undo(ctx)`, and push it onto the
  ///        redo stack.
  /// @return `false` if the undo stack was empty (no-op).
  bool undo(context& ctx);

  /// @brief Pop the redo stack, call its `redo(ctx)`, and push it onto the
  ///        undo stack.
  /// @return `false` if the redo stack was empty (no-op).
  bool redo(context& ctx);

  /// @return `true` if `undo()` would do something.
  bool can_undo() const;

  /// @return `true` if `redo()` would do something.
  bool can_redo() const;

  /// @brief Replace the whole selection with just @p ref (a plain click).
  ///        Publishes `"on_editor_select_object"_key` with @p ref's fields
  ///        as payload.
  void select(object_ref ref);

  /// @brief Toggle @p ref's membership in the selection without disturbing
  ///        the rest (a ctrl-click): adds it if absent, removes it if
  ///        present. Publishes `"on_editor_select_object"_key` (payload
  ///        reflects the primary selection after the toggle, or null if the
  ///        selection is now empty).
  void toggle_selection(object_ref ref);

  /// @brief Replace the whole selection with @p refs verbatim (a
  ///        shift-click range-select, computed by the caller -- see the
  ///        class doc comment's "Multi-selection" section for why
  ///        `editor_manager` doesn't compute the range itself). Duplicate
  ///        entries in @p refs are not deduplicated by this call; pass a
  ///        pre-deduplicated list if that matters to the caller.
  ///        Publishes `"on_editor_select_object"_key`.
  void set_selection(std::vector<object_ref> refs);

  /// @brief Clear the current selection. Publishes
  ///        `"on_editor_select_object"_key` with a null payload.
  void clear_selection();

  /// @return The *primary* selection (the most recently added entry, i.e.
  ///         `selected_objects().back()`), or `std::nullopt` if nothing is
  ///         selected. Single-object consumers (Inspector, gizmo, viewport
  ///         click-to-select) use this and never need to know the selection
  ///         can hold more than one object.
  std::optional<object_ref> current_selection() const;

  /// @return Every currently selected object, in the order each was added
  ///         (last entry == `current_selection()`'s primary).
  std::vector<object_ref> selected_objects() const;

  /// @return `true` if @p ref is currently part of the selection.
  bool is_selected(const object_ref& ref) const;

  /**
   * @brief Set the transient current transform tool (not undo-tracked, same
   *        rationale as selection). Unlike `select()`/`clear_selection()`,
   *        this publishes no event: `render_viewport()` reads
   *        `current_tool()` synchronously on every render frame regardless
   *        (it already does the same for `current_selection()`), so there is
   *        no dispatch-driven refresh for any subscriber to miss -- see
   *        `TransformToolbar` in `src/editor/DESIGN.md`.
   */
  void set_tool(transform_tool tool);

  /// @return The current transform tool (`transform_tool::none` initially).
  transform_tool current_tool() const;

 private:
  scene_manager_ptr scene_manager_;
  event_manager_ptr event_manager_;

  bison::synchronized<std::vector<std::unique_ptr<editor_command>>> undo_stack_;
  bison::synchronized<std::vector<std::unique_ptr<editor_command>>> redo_stack_;
  /// Ordered set, insertion order, no duplicates -- see the class doc
  /// comment's "Multi-selection" section. The back() (if non-empty) is the
  /// "primary" selection `current_selection()` returns.
  bison::synchronized<std::vector<object_ref>> selection_;
  /// Default-constructed to `transform_tool::none` (its zero value) --
  /// mirrors `selection_`'s reliance on `std::optional`'s empty default
  /// rather than an explicit `synchronized<T>` initializer.
  bison::synchronized<transform_tool> tool_;
};

/**
 * @brief Register `"__GenieEditorManager"` in the `"genie"` bison namespace.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_editor_manager();

} // namespace bdg::genie
