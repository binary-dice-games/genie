// MIT License © 2026 Binary Dice Games
/**
 * @file inspector_window.hpp
 * @brief genie::inspector_window -- Unity-style property inspector,
 *        registered as "InspectorWindow" in the "genie" bison namespace.
 */
#pragma once

#include "src/editor/scene_path.hpp"
#include "src/events/event.hpp"

#include <ui/forms/form.hpp>
#include <ui/ui_element.hpp>

#include "src/bison/bison_object.hpp"

#include <string>
#include <unordered_map>
#include <vector>

namespace bdg::genie {

class context;
class component;

/**
 * @brief Shows every component attached to the currently selected object
 * (see `hierarchy_window`'s `"on_editor_select_object"` channel) and every
 * field on each, lets the user edit field values, and lets them attach or
 * detach components -- the second component of genie's editor (see
 * `src/editor/DESIGN.md`).
 *
 * Built the same way `hierarchy_window` is: `wish::form`, a hardcoded JSON
 * layout imported in `on_init()`, reading `genie::context` directly
 * in-process (no client-pushed data field).
 *
 * ## Reflection, not hardcoding
 *
 * Every field row (name, description, type, current value) and the list of
 * attachable component classes are derived entirely from `bison::dynamic`'s
 * class registry and attribute system at runtime -- see
 * `refresh_from_selection()`'s implementation. No component class name or
 * field name appears anywhere in this file.
 *
 * ## Data flow
 *
 * Mirrors `hierarchy_window` exactly: subscribes to
 * `"on_editor_select_object"_key` *and* `"on_editor_scene_changed"_key`
 * (the latter so field edits/undo from elsewhere, or the selected object
 * being removed by another editor component, refresh this window too),
 * both calling `refresh_from_selection()`. Every mutating action this
 * window performs (set a field, add/remove a component) goes through
 * `editor_manager`, which only `send()`s -- never `dispatch()`s.
 * `on_event()` calls `event_manager::dispatch()` itself, after releasing
 * its own session lock -- see `hierarchy_window::on_event()`'s comment for
 * why dispatching from inside a render function would deadlock instead.
 *
 * ## Widget rebuild and automation visibility
 *
 * Component sections and field widgets are rebuilt from scratch on every
 * refresh (mirrors `hierarchy_window::rebuild_table_rows()`). Every
 * dynamically created widget gets a fresh `__wish_id` *and* a synthetic
 * `context::ui_objects` path, tracked in `dynamic_widget_ids_`/
 * `dynamic_widget_paths_` and erased before the next rebuild -- both
 * registrations are required (id for click routing, path for wish
 * automation's `get_tree()`), the exact gap discovered and fixed at the
 * end of `hierarchy_window`'s own iteration.
 *
 * ## No collapse/expand for component sections (this iteration)
 *
 * Each component section is a plain `VerticalLayout` (title `Label` +
 * "Remove Component" `Button` + field rows), always fully shown -- not a
 * `TreeNode`/`CollapsingHeader`. Both were tried; both produced a
 * self-sustaining open/close oscillation under this render pipeline
 * (`ImGui::TreeNodeEx()`/`CollapsingHeader()` reporting a spurious state
 * flip on nearly every render of a freshly-rebuilt element, confirmed via
 * direct instrumentation of `imgui_ui_renderer.cpp`), which in turn caused
 * every full-section rebuild to immediately re-trigger itself -- an
 * infinite refresh loop. Fixing the underlying instability would mean
 * changing wish's own renderer, out of scope here; showing every field
 * unconditionally sidesteps it entirely. Revisit if per-component
 * collapse/expand becomes a real requirement.
 */
class inspector_window : public wish::form {
 public:
  explicit inspector_window(bison::dynamic&& base);
  ~inspector_window() override;

 protected:
  void on_init() override;
  void on_event(bison::key_t widget_id, bison::key_t event_name, const bison::dynamic& payload) override;

 private:
  /// @brief Which (component class, field) a dynamically-created editable
  ///        widget edits.
  struct field_binding {
    bison::key_t component_class;
    bison::key_t field_name;
  };

  void refresh_from_selection(context& gs);
  wish::ui_element_ptr build_component_section(context& gs, bison::key_t component_class, component& comp,
                                                const std::unordered_map<bison::hash_t, std::string>& names);
  /// @brief Instantiate @p klass in the `"wish"` namespace, stamp it with a
  ///        fresh `__wish_id` (registered in both `ctx().objects` and
  ///        `context::ui_objects`, tracked in `dynamic_widget_ids_`/
  ///        `dynamic_widget_paths_`), and return it.
  wish::ui_element_ptr stamp_widget(context& gs, bison::key_t klass, const std::string& path);

  void on_field_changed(context& gs, bison::key_t widget_id, const bison::dynamic& payload);
  void on_asset_dropped(context& gs, bison::key_t widget_id, const bison::dynamic& payload);
  void on_remove_component_clicked(context& gs, bison::key_t widget_id);
  void on_add_component_clicked(context& gs);

  wish::ui_element_ptr header_ptr_;
  wish::ui_element_ptr sections_ptr_;
  wish::ui_element_ptr add_combo_ptr_;
  bison::key_t window_id_;
  bison::key_t btn_add_id_;

  /// See the class doc comment's "Widget rebuild and automation
  /// visibility" section; same erase-then-repopulate lifecycle as
  /// `hierarchy_window::row_wish_ids_`/`row_ui_paths_`.
  std::vector<bison::key_t> dynamic_widget_ids_;
  std::vector<std::string> dynamic_widget_paths_;

  /// Editable field widgets created by the last refresh, keyed by their
  /// `__wish_id`, so `on_event()`'s `"changed"` handler knows which
  /// component/field a fired widget edits.
  std::unordered_map<bison::key_t, field_binding, bison::key_t, bison::key_t> field_widgets_;
  /// `dynamic_ptr` field drop targets created by the last refresh, keyed by
  /// their `__wish_id` -- same shape as `field_widgets_`, but populated for
  /// an asset-reference field's drop-target `Button` instead of a `changed`
  /// editable widget (see `build_component_section()`'s
  /// `is<bison::dynamic_ptr>()` branch and `on_asset_dropped()`).
  std::unordered_map<bison::key_t, field_binding, bison::key_t, bison::key_t> drop_targets_;
  /// Each component section's "Remove Component" button, keyed by its
  /// `__wish_id`, mapped to the component class it removes.
  std::unordered_map<bison::key_t, bison::key_t, bison::key_t, bison::key_t> remove_buttons_;
  /// Index (matching `add_combo_ptr_`'s `"value"` selection) -> component
  /// class key, rebuilt every refresh from the registry (see
  /// `refresh_from_selection()`).
  std::vector<bison::key_t> add_component_choices_;

  subscription_id scene_changed_sub_{0};
  subscription_id select_sub_{0};
};

/**
 * @brief Register `inspector_window` as `"InspectorWindow"` in the
 *        `"genie"` bison namespace.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_inspector_window();

} // namespace bdg::genie
