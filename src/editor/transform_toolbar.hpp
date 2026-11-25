// MIT License © 2026 Binary Dice Games
/**
 * @file transform_toolbar.hpp
 * @brief genie::transform_toolbar -- Unity-style Move/Rotate/Scale toolbar,
 *        registered as "TransformToolbar" in the "genie" bison namespace.
 */
#pragma once

#include "src/editor/editor_manager.hpp"

#include <ui/forms/form.hpp>
#include <ui/ui_element.hpp>

#include "src/bison/bison_object.hpp"

#include <cstdint>

namespace bdg::genie {

class context;

/**
 * @brief Four exclusive `RadioButton`s (Pan/Move/Rotate/Scale) that drive
 * `editor_manager::set_tool()`, plus a render-mode `Combo` (Normal/Wireframe/
 * Color/Normal/Depth buffer) driving `set_debug_view()` and a "Show Grid"
 * `Checkbox` driving `set_show_grid()` -- the third component of genie's
 * editor (see `spec/09_editor/DESIGN.md`).
 *
 * Built the same way `hierarchy_window`/`inspector_window` are (`wish::form`,
 * a hardcoded JSON layout imported in `on_init()`), but the simplest of the
 * three: it neither reads scene state nor subscribes to any
 * `editor_manager` event channel. `render_viewport()` reads
 * `editor_manager::current_tool()`/`current_debug_view()`/`show_grid()`
 * directly, synchronously, on every render frame -- unlike the Hierarchy/
 * Inspector windows (which only rebuild on an explicit `dispatch()`), a
 * Viewport re-derives everything it draws every single frame regardless, so
 * there is nothing for a push notification to usefully shortcut. None of
 * `set_tool()`/`set_debug_view()`/`set_show_grid()` publishes an event (see
 * `set_tool()`'s doc comment in `editor_manager.hpp`), and this window's
 * `on_event()` mutates its own widgets' fields (where applicable) and calls
 * the matching `editor_manager` setter in the same locked scope, with no
 * `dispatch()` call afterward.
 *
 * `RadioButton`'s own contract ("the server is responsible for maintaining
 * mutual exclusivity within a group") is enforced here exactly the way
 * Unity's own toolbar behaves: clicking one sets it active and every sibling
 * inactive. The render-mode `Combo` and grid `Checkbox` are ordinary,
 * non-exclusive value widgets (see `inspector_window`'s identical use of
 * both for reflected component fields) -- their `"changed"` event payload's
 * `"value"` is trusted as already applied client-side, exactly like every
 * Inspector field editor.
 */
class transform_toolbar : public wish::form {
 public:
  explicit transform_toolbar(bison::dynamic&& base);
  ~transform_toolbar() override;

 protected:
  void on_init() override;
  void on_event(bison::key_t widget_id, bison::key_t event_name, const bison::dynamic& payload) override;

 private:
  void select_tool(context& gs, transform_tool tool);
  void select_debug_view(context& gs, int32_t combo_index);

  bison::key_t window_id_;
  wish::ui_element_ptr tool_pan_ptr_;
  wish::ui_element_ptr tool_move_ptr_;
  wish::ui_element_ptr tool_rotate_ptr_;
  wish::ui_element_ptr tool_scale_ptr_;
  bison::key_t tool_pan_id_;
  bison::key_t tool_move_id_;
  bison::key_t tool_rotate_id_;
  bison::key_t tool_scale_id_;
  bison::key_t render_mode_id_;
  bison::key_t show_grid_id_;
};

/**
 * @brief Register `transform_toolbar` as `"TransformToolbar"` in the
 *        `"genie"` bison namespace.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_transform_toolbar();

} // namespace bdg::genie
