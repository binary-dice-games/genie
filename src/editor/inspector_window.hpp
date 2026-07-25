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

#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace bdg::genie {

class context;
class component;
class object;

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
  ///        widget edits. `component_class` unset means the field lives
  ///        directly on the selected object itself (see
  ///        `build_object_section()`), not on one of its attached
  ///        components -- matches `set_field_command`'s own
  ///        `component_class` parameter shape.
  struct field_binding {
    std::optional<bison::key_t> component_class;
    bison::key_t field_name;
  };

  /// @brief Which asset (and, optionally, which of its nested
  ///        `dynamic_ptr` sub-objects -- e.g. a `material_asset`'s
  ///        `"shader_params"`/`"shader_textures"`) a dynamically-created
  ///        editable widget edits. See `build_material_fields()` and
  ///        `set_asset_field_command`.
  struct asset_field_binding {
    bison::key_t asset_class;
    std::string asset_name;
    std::optional<bison::key_t> nested_field;
    bison::key_t field_name;
  };

  void refresh_from_selection(context& gs);
  /// @brief Builds the selected object's own top-level section: a header
  ///        showing its concrete registered class's `DisplayName` (the
  ///        "show the object class" part of the Inspector's contract) plus
  ///        every field across its full inheritance chain -- base `object`
  ///        fields (`"name"`, `"id"`) and anything a subclass adds (see
  ///        `object.hpp`'s "Subclassing for scripting/extension" doc
  ///        comment) -- editable the same way a component's own fields are.
  ///        Unlike `build_component_section()`'s single `find_class_prototype()`
  ///        lookup (which only enumerates one class node's own directly-
  ///        registered fields, confirmed by `MaterialAsset` never
  ///        re-declaring `Asset`'s inherited fields), this walks the whole
  ///        `PARENT` chain and merges every level's fields, since an
  ///        object's base fields matter here in a way a component's
  ///        (parentless) fields never need to.
  wish::ui_element_ptr build_object_section(context& gs, object& obj);
  wish::ui_element_ptr build_component_section(context& gs, bison::key_t component_class, component& comp,
                                                const std::unordered_map<bison::hash_t, std::string>& names);
  /// @brief Builds and registers the single widget for one field (editable
  ///        Checkbox/InputInt/InputFloat/InputText, a `dynamic_ptr`
  ///        drop-target Button, or a read-only Label for anything else),
  ///        plus its optional `dynamic_ptr` "Current: ..." label and
  ///        `Description` line -- appended to @p section_children
  ///        (continuing @p idx). @p target is the live instance the
  ///        field's current value is read from (`target[field_key]`);
  ///        @p component_class is forwarded into the resulting
  ///        `field_binding`/`asset_field_binding`-style routing (unset for
  ///        an object's own field). Shared by `build_component_section()`'s
  ///        `proto->forEach()` loop and `build_object_section()`'s merged
  ///        per-field-chain loop, so the exact same widget-dispatch logic
  ///        (and `field_widgets_`/`drop_targets_` routing) isn't
  ///        duplicated between the two.
  void build_field_widget(context& gs, const std::string& base_path, int32_t& field_idx, bison::key_t field_key,
                           const bison::field& proto_field, bison::dynamic& target,
                           std::optional<bison::key_t> component_class, bison::dynamic_ptr& section_children,
                           int32_t& idx);
  /// @brief Appends field rows for the resolved `material_asset` @p mat's
  ///        own fixed fields (`"texture"`/`"r"`/.../`"shader_name"`) plus
  ///        its `"shader_params"`/`"shader_textures"` instance fields, into
  ///        @p section_children (continuing @p idx) -- called from
  ///        `build_component_section()` for a `MaterialComponent` section,
  ///        drilling one level into the material it references by name
  ///        (DESIGN.md material/shader system section; closes
  ///        `src/editor/DESIGN.md`'s previously-open "Inspector never
  ///        drills into a referenced asset" gap).
  void build_material_fields(context& gs, const std::string& base_path, const std::string& material_name,
                              class material_asset& mat, bison::dynamic_ptr& section_children, int32_t& idx);
  /// @brief Resolves @p binding's target dynamic (an asset, or -- if
  ///        `nested_field` is set -- the `dynamic_ptr` sub-object found at
  ///        that field of the asset) via @p gs.asset_manager, or `nullptr`
  ///        if unresolvable. Used by `on_asset_field_changed()` to read the
  ///        *current* value/type before deciding how to interpret the
  ///        incoming payload, mirroring how `on_field_changed()` reads
  ///        `(*comp)[field_name]` first.
  bison::dynamic* resolve_asset_field_target(context& gs, const asset_field_binding& binding);
  /// @brief Instantiate @p klass in the `"wish"` namespace, stamp it with a
  ///        fresh `__wish_id` (registered in both `ctx().objects` and
  ///        `context::ui_objects`, tracked in `dynamic_widget_ids_`/
  ///        `dynamic_widget_paths_`), and return it.
  wish::ui_element_ptr stamp_widget(context& gs, bison::key_t klass, const std::string& path);

  void on_field_changed(context& gs, bison::key_t widget_id, const bison::dynamic& payload);
  void on_asset_dropped(context& gs, bison::key_t widget_id, const bison::dynamic& payload);
  void on_asset_field_changed(context& gs, bison::key_t widget_id, const bison::dynamic& payload);
  void on_asset_field_dropped(context& gs, bison::key_t widget_id, const bison::dynamic& payload);
  void on_material_shader_changed(context& gs, bison::key_t widget_id, const bison::dynamic& payload);
  void on_material_image_dropped(context& gs, bison::key_t widget_id, const bison::dynamic& payload);
  void on_animation_combo_changed(context& gs, bison::key_t widget_id, const bison::dynamic& payload);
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
  /// Editable widgets built by `build_material_fields()` for a resolved
  /// material's own (or nested `"shader_params"`/`"shader_textures"`)
  /// fields, routed through `set_asset_field_command` instead of
  /// `set_field_command` -- see `on_asset_field_changed()`.
  std::unordered_map<bison::key_t, asset_field_binding, bison::key_t, bison::key_t> asset_field_widgets_;
  /// Same shape as `drop_targets_`, for a material's own (or
  /// `"shader_textures"`) `dynamic_ptr` fields -- see
  /// `on_asset_field_dropped()`.
  std::unordered_map<bison::key_t, asset_field_binding, bison::key_t, bison::key_t> asset_drop_targets_;
  /// A material's `"shader_name"` text widget, keyed by `__wish_id`,
  /// mapped to the material's lookup name -- routed through
  /// `set_material_shader_command` (not `set_asset_field_command`): only
  /// `material_asset::set_shader_name()` invalidates the resolved-shader
  /// cache and rebuilds `"shader_params"`/`"shader_textures"` for the newly
  /// assigned shader (see `on_material_shader_changed()`).
  std::unordered_map<bison::key_t, std::string, bison::key_t, bison::key_t> material_shader_widgets_;
  /// A material's `"image"` drop-target `Button`, keyed by `__wish_id`,
  /// mapped to the material's lookup name -- routed through
  /// `set_material_image_command` (not `set_asset_field_command`): only
  /// `material_asset::set_image()` invalidates the resolved-atlas cache
  /// (see `on_material_image_dropped()`).
  std::unordered_map<bison::key_t, std::string, bison::key_t, bison::key_t> material_image_widgets_;
  /// `animated_mesh_component::"animation"`'s dropdown `Combo`, keyed by
  /// `__wish_id`, mapped to its `field_binding` -- routed through
  /// `on_animation_combo_changed()` rather than `on_field_changed()`: a
  /// `Combo`'s `"changed"` event payload is `{value: index, text: string}`
  /// (`wish::Combo`'s own doc comment), not the plain `{value: <field's
  /// type>}` shape `on_field_changed()` expects, so its `"text"` needs its
  /// own dedicated read.
  std::unordered_map<bison::key_t, field_binding, bison::key_t, bison::key_t> animation_combo_widgets_;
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
