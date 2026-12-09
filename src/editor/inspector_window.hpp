// MIT License © 2026 Binary Dice Games
/**
 * @file inspector_window.hpp
 * @brief genie::inspector_window -- Unity-style property inspector,
 *        registered as "InspectorWindow" in the "genie" bison namespace.
 */
#pragma once

#include "src/editor/editor_ui_util.hpp"
#include "src/editor/scene_path.hpp"
#include "src/events/event.hpp"

#include <ui/forms/form.hpp>
#include <ui/ui_element.hpp>
#include <ui/ui_elements/object_inspector.hpp>

#include "src/bison/bison_object.hpp"

#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace bdg::genie {

class context;
class component;
class object;
class material_asset;
class animated_mesh_component;
class mesh_component;
class particle_emitter_component;
class script_component;
class camera_component;

/**
 * @brief Shows every component attached to the currently selected object
 * (see `hierarchy_window`'s `"on_editor_select_object"` channel) and every
 * field on each, lets the user edit field values, and lets them attach or
 * detach components -- the second component of genie's editor (see
 * `spec/09_editor/DESIGN.md`).
 *
 * Built the same way `hierarchy_window` is: `wish::form`, a hardcoded JSON
 * layout imported in `on_init()`, reading `genie::context` directly
 * in-process (no client-pushed data field).
 *
 * ## Reflection, not hardcoding
 *
 * Every field row (name, description, type, current value) is now built by
 * `wish::object_inspector` (`extern/wish/src/ui/ui_elements/
 * object_inspector.hpp`) -- a reusable, wish-side reflection-driven
 * field-table widget added specifically because this file used to hand-roll
 * one `Label` + editor pair per field with no column alignment or per-field
 * description panel (a wish limitation, not a genie bug -- see
 * `object_inspector.hpp`'s own doc comment). This file's job shrinks to:
 * decide *which sections* exist (the object's own fields, one per attached
 * component, plus the material drill-down), stamp one `object_inspector`
 * per section, and route the `field_edit`/`field_drop` results it hands
 * back through genie's own undo/redo commands (`editor_command.hpp`) and
 * asset-manager resolution -- the parts that are genuinely genie's own
 * policy, not generic reflection.
 *
 * A handful of fields need a genuinely bespoke widget `object_inspector`'s
 * generic dispatch can't produce (their populate/commit contract doesn't
 * fit "one value in, one value out") -- these are tagged `attr<Hidden>()`
 * on their field declarations so `object_inspector` skips them, and this
 * file appends its own hand-built row for each, exactly as it always did:
 * `AnimatedMeshComponent::"animation"` (atlas-driven `Combo`,
 * `build_animation_combo_row()`), `particle_emitter_component::
 * "frame_curve"`/`"tint_curve"` (`ParticleCurve` -> `CurveEditor`,
 * `build_particle_curve_row()`), and `MaterialAsset::"image"` (asset
 * drag-drop, `build_material_image_row()`).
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
 * dynamically created widget -- including each section's `object_inspector`
 * instance itself -- gets a fresh `__wish_id` *and* a synthetic
 * `context::ui_objects` path, tracked in `dynamic_widget_ids_`/
 * `dynamic_widget_paths_` and erased before the next rebuild, same as
 * before. An `object_inspector` instance additionally owns its *own*
 * built children (the `Table`/rows/description `Label` it constructs) --
 * `object_inspector::release()` is called explicitly on every outgoing
 * instance before it's dropped, since that cleanup is deliberately not
 * automatic on destruction (see `object_inspector.hpp`'s `release()` doc
 * comment for why).
 *
 * ## No collapse/expand for component sections (this iteration)
 *
 * Each component section is a plain `VerticalLayout` (title `Label` +
 * "Remove Component" `Button` + an `object_inspector`), always fully shown
 * -- not a `TreeNode`/`CollapsingHeader`. Both were tried; both produced a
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
  /// @brief Moves keyboard focus to the selected object's name field (the
  ///        editor's Rename / F2); a no-op with nothing selected.
  void focus_name_field(context& gs);

  explicit inspector_window(bison::dynamic&& base);
  ~inspector_window() override;

  /**
   * @brief Erase every nested `object_inspector`'s widgets from the
   *        session (its object table and `ui_objects`) and drop them.
   *
   * Called by the registered `"__destruct"` hook -- before bison removes
   * this window from the session's object table, while that table is still
   * intact -- and, for whatever is left, by the destructor. Idempotent.
   */
  void release_nested_inspectors(context& gs);

 protected:
  void on_init() override;
  void on_event(bison::key_t widget_id, bison::key_t event_name, const bison::dynamic& payload) override;

 private:
  /// @brief One `object_inspector`-backed section for the object's own
  ///        fields (`component_class` unset) or one attached component's
  ///        fields (`component_class` set) -- edits/drops route through
  ///        `set_field_command`/a plain asset load, with `component_class`
  ///        forwarded, matching `set_field_command`'s own contract.
  struct inspector_section {
    std::optional<bison::key_t> component_class;
    std::shared_ptr<wish::object_inspector> inspector;
  };

  /// @brief The material drill-down section (`build_material_section()`),
  ///        at most one at a time -- edits/drops route through
  ///        `set_asset_field_command` addressed by `(asset_class, asset_name)`
  ///        rather than `object_ref`.
  struct material_section {
    bison::key_t asset_class;
    std::string asset_name;
    std::shared_ptr<wish::object_inspector> inspector;
  };

  /// @brief `AnimationComponent::"animation"` as a combo of the asset's
  ///        animations (spec/37_animation_system).
  void build_clip_combo_row(context& gs, const std::string& base_path, int32_t& field_idx,
      bison::key_t component_class, component& comp, bison::dynamic_ptr& section_children, int32_t& idx);

  /// @brief A "caption | dropdown" row laid out like the property rows.
  ///        @return The Combo widget.
  wish::ui_element_ptr build_combo_row(context& gs, const std::string& field_path, const std::string& caption,
      const std::string& items, int32_t selected, bison::dynamic_ptr& section_children, int32_t& idx);
  void refresh_from_selection(context& gs);
  /// @brief Builds the selected object's own top-level section: a header
  ///        showing its concrete registered class's `DisplayName` (the
  ///        "show the object class" part of the Inspector's contract) plus
  ///        an `object_inspector` reflecting over every field across its
  ///        full inheritance chain -- base `object` fields (`"name"`,
  ///        `"id"`) and anything a subclass adds (see `object.hpp`'s
  ///        "Subclassing for scripting/extension" doc comment).
  wish::ui_element_ptr build_object_section(context& gs, object& obj);
  wish::ui_element_ptr build_component_section(context& gs, bison::key_t component_class, component& comp);
  /// @brief Appends the material drill-down section's own row (a separator
  ///        `Label` plus an `object_inspector` over the resolved material's
  ///        fixed fields) to @p section_children, plus the hand-built
  ///        `"image"`/`"shader_params"`/`"shader_textures"` rows
  ///        `object_inspector` can't produce generically -- called from
  ///        `build_component_section()` for a `MaterialComponent` section,
  ///        drilling one level into the material it references by name.
  void build_material_section(context& gs, const std::string& base_path, const std::string& material_name,
                               material_asset& mat, bison::dynamic_ptr& section_children, int32_t& idx);
  /// @brief `AnimatedMeshComponent::"animation"`'s hand-built row: a
  ///        dropdown of the animations actually available in the
  ///        referenced atlas image (spec/14_animation/DESIGN.md's "Editor
  ///        integration" section), instead of the plain
  ///        `InputText` the generic string dispatch would otherwise give
  ///        it. `object_inspector` skips this field (tagged `Hidden`) since
  ///        the choice list depends on which atlas is *currently*
  ///        referenced elsewhere on the object -- not statically knowable
  ///        from the field's attributes.
  void build_animation_combo_row(context& gs, const std::string& base_path, int32_t& field_idx,
                                  bison::key_t component_class, animated_mesh_component& comp,
                                  bison::dynamic_ptr& section_children, int32_t& idx);
  /// @brief One `ParticleCurve`-tagged field's hand-built `CurveEditor` row
  ///        (milestone (g), `spec/19_particles/DESIGN.md`). `object_inspector`
  ///        skips these fields (tagged `Hidden`) since `CurveEditor`'s
  ///        populate contract (`value_components`/`domain_max`/...) comes
  ///        from the `ParticleCurve` attribute directly, not a generic
  ///        "one value in, one value out" shape. Commits directly via
  ///        `render_curve_editor()` (`genie_ui_renderer.cpp`), not through
  ///        `on_event()` -- this file only needs to build it once, correctly.
  void build_particle_curve_row(context& gs, const std::string& base_path, int32_t& field_idx,
                                 bison::key_t field_key, bison::key_t component_class,
                                 particle_emitter_component& comp, bison::dynamic_ptr& section_children,
                                 int32_t& idx);
  /// @brief `MaterialAsset::"image"`'s hand-built drop-target row: a
  ///        `"<atlas path>#<image name>"` reference should be drag-assigned
  ///        from the Asset window's atlas-image tiles (drag_class
  ///        "AtlasImage"), not hand-typed. `object_inspector` skips this
  ///        field (tagged `Hidden`) since it's a plain `std::string`, not a
  ///        `dynamic_ptr` -- its generic `DropTarget` dispatch only covers
  ///        `dynamic_ptr` fields. Routed through
  ///        `set_material_image_command` (`on_material_image_dropped()`),
  ///        not a generic field set: only `material_asset::set_image()`
  ///        invalidates the resolved-atlas cache.
  void build_material_image_row(context& gs, const std::string& base_path, int32_t& field_idx,
                                 const std::string& material_name, material_asset& mat,
                                 bison::dynamic_ptr& section_children, int32_t& idx);
  /// @brief Append a captioned asset drop slot (a framed `Selectable` target
  ///        showing @p current, or a "None - drop @p kind here" hint) to
  ///        @p section_children; shared by the material image row and the
  ///        shader texture rows.
  /// @param actions Icon buttons added on the same line, after the open button.
  /// @return The drop-target widget, for the caller to register for routing.
  wish::ui_element_ptr build_asset_slot(context& gs, const std::string& field_path, const std::string& caption,
                                        const std::string& current, const std::string& kind,
                                        bison::dynamic_ptr& section_children, int32_t& idx,
                                        const std::string& open_class = {},
                                        const std::vector<wish::ui_element_ptr>& actions = {});
  /// @brief Info section for a picked asset with no editable parameters
  ///        (its type, file and the source files/toolchain from its `.meta`).
  void build_asset_info_section(context& gs, const std::string& asset_class, const std::string& path,
                                bison::dynamic_ptr& section_children, int32_t& idx);
  /// @brief The "Prefab" section of an object in a prefab instance: its
  ///        prefab, override counts and Open / Apply All / Revert All /
  ///        Unpack buttons (spec/24_prefabs/DESIGN.md section 7.3).
  void build_prefab_section(context& gs, object& obj, bison::dynamic_ptr& section_children, int32_t& idx);
  /// @brief Run a prefab section button.
  void on_prefab_button(context& gs, const std::string& action);
  /// @brief The `object_inspector` decorator marking the fields of @p obj
  ///        (its own, or component @p component_class's) that its prefab
  ///        instance overrides, with Revert / Apply to Prefab row menus; null
  ///        if @p obj is not in an instance (spec/24_prefabs section 7.3).
  wish::object_inspector::field_decorator prefab_field_decorator(object& obj, bison::key_t component_class);
  /// @brief Revert or apply (@p action "revert"/"apply") prefab overrides of
  ///        the selected object: one field, or with no @p field the whole
  ///        component @p component_class (0 = the object's own fields).
  /// @brief Route a field row-menu click to run_prefab_override_action().
  /// @return Whether @p widget_id was one of the row-menu items.
  bool prefab_field_menu_clicked(context& gs, bison::key_t widget_id);
  void run_prefab_override_action(
      context& gs, const std::string& action, bison::key_t component_class, std::optional<bison::key_t> field);
  /// @brief Instantiate @p klass in the `"wish"` namespace, stamp it with a
  ///        fresh `__wish_id` (registered in both `ctx().objects` and
  ///        `context::ui_objects`, tracked in `dynamic_widget_ids_`/
  ///        `dynamic_widget_paths_`), and return it.
  wish::ui_element_ptr stamp_widget(context& gs, bison::key_t klass, const std::string& path);
  /// @brief Same contract as `stamp_widget()`, but for an `ObjectInspector`
  ///        specifically: constructs the typed `wish::object_inspector` C++
  ///        object directly (bypassing RMI's `__construct` dance, matching
  ///        `stamp_widget()`'s own "server-authored, no RMI ceremony"
  ///        convention) and injects session context via `init()` -- the
  ///        step `wish::server::on_create_object()` would otherwise do for
  ///        an RMI-instantiated instance.
  std::shared_ptr<wish::object_inspector> stamp_object_inspector(context& gs, const std::string& path);

  void on_field_changed(
      context& gs, const wish::object_inspector::field_edit& edit, std::optional<bison::key_t> component_class);
  void on_field_dropped(
      context& gs, const wish::object_inspector::field_drop& drop, std::optional<bison::key_t> component_class);
  void on_material_field_changed(
      context& gs, const std::string& material_name, const wish::object_inspector::field_edit& edit);
  void on_material_field_dropped(
      context& gs, const std::string& material_name, const wish::object_inspector::field_drop& drop);
  void on_material_image_dropped(context& gs, bison::key_t widget_id, const bison::dynamic& payload);
  /// @brief A shader tile dropped on the material's Shader slot: loads it and
  ///        assigns it through `set_material_shader_command` (only
  ///        `material_asset::set_shader_name()` invalidates the resolved-shader
  ///        cache). Other asset kinds are ignored.
  void on_material_shader_dropped(context& gs, bison::key_t widget_id, const bison::dynamic& payload);
  /// @brief An Assets-panel tile dropped on a component's `AssetRef` slot
  ///        (font, sound, video, material, atlas image...): assigns it as an
  ///        undoable edit -- through the field's setter method when it
  ///        declares one. Tiles of another asset kind are ignored.
  void on_asset_ref_dropped(context& gs, bison::key_t widget_id, const bison::dynamic& payload);
  void on_shader_param_changed(context& gs, bison::key_t widget_id, const bison::dynamic& payload);
  void on_shader_texture_dropped(context& gs, bison::key_t widget_id, const bison::dynamic& payload);
  void on_animation_combo_changed(context& gs, bison::key_t widget_id, const bison::dynamic& payload);
  void on_remove_component_clicked(context& gs, bison::key_t widget_id);

  // ── Linked packages (spec/36_asset_packages section 6.6) ──────────────────
  /// @brief The scene section's package rows: own and startup package
  ///        (fixed, dimmed), the linked packages as drop slots with remove
  ///        buttons, an "Add Package" slot, and an unlink confirmation.
  void build_packages_rows(context& gs, bison::key_t scene_name, const std::string& base_path,
                           bison::dynamic_ptr& section_children, size_t& idx);
  /// @brief Handles the package rows' clicks and drops, and swallows package
  ///        drops on other widgets; false when the event is neither.
  bool on_package_event(context& gs, bison::key_t widget_id, bison::key_t event_name, const bison::dynamic& payload);
  /// @brief Link @p package from a drop on slot @p index (-1: "Add Package";
  ///        otherwise it replaces that entry). Packages that are unknown or
  ///        already visible to the scene are ignored.
  void on_package_dropped(context& gs, int32_t index, const std::string& package);
  /// @brief Unlink @p name (or swap it for @p replacement), asking for
  ///        confirmation first if the scene still uses it.
  void request_unlink_package(
      context& gs, bison::key_t scene_name, const std::string& name, const std::string& replacement);
  /// @brief request_unlink_package() without the confirmation; one undo step.
  void unlink_package(context& gs, bison::key_t scene_name, const std::string& name, const std::string& replacement);
  void on_add_component_clicked(context& gs, bison::key_t widget_id);
  void on_name_changed(context& gs, const bison::dynamic& payload);
  void on_object_menu(context& gs, bison::key_t widget_id);

  wish::ui_element_ptr header_ptr_; ///< dim "Class | #id" line (or placeholder)
  wish::ui_element_ptr sections_ptr_;
  wish::ui_element_ptr title_ptr_; ///< icon + name + object menu row
  wish::ui_element_ptr title_icon_ptr_;
  wish::ui_element_ptr name_ptr_;
  wish::ui_element_ptr visible_ptr_;
  wish::ui_element_ptr copy_id_ptr_;
  wish::ui_element_ptr add_ptr_; ///< "Add Component" MenuButton
  bison::key_t window_id_;
  bison::key_t name_id_;
  bison::key_t visible_id_;
  bison::key_t duplicate_id_;
  bison::key_t delete_id_;
  uint64_t rename_requests_seen_ = 0;
  /// Section header wish id -> the class it shows (component, object
  /// subclass, or "MaterialAsset"), for its "toggled" event.
  std::unordered_map<bison::key_t, bison::key_t, bison::key_t, bison::key_t> section_headers_;
  /// Classes whose section the user collapsed (kept across rebuilds).
  std::unordered_set<bison::key_t, bison::key_t, bison::key_t> collapsed_sections_;
  /// "Add Component" menu item wish id -> component class.
  std::unordered_map<bison::key_t, bison::key_t, bison::key_t, bison::key_t> add_menu_items_;

  /// See the class doc comment's "Widget rebuild and automation
  /// visibility" section; same erase-then-repopulate lifecycle as
  /// `hierarchy_window::row_wish_ids_`/`row_ui_paths_`.
  std::vector<bison::key_t> dynamic_widget_ids_;
  std::vector<std::string> dynamic_widget_paths_;

  /// Every `object_inspector` instance stamped by the last refresh --
  /// released (`object_inspector::release()`) and cleared before the next
  /// one, in addition to being torn down via `dynamic_widget_ids_`/
  /// `dynamic_widget_paths_` like any other widget (see the class doc
  /// comment's "Widget rebuild" section).
  std::vector<inspector_section> sections_;
  std::optional<material_section> material_;

  /// `animated_mesh_component::"animation"`'s dropdown `Combo`, keyed by
  /// `__wish_id`, mapped to which (component, field) it edits -- routed
  /// through `on_animation_combo_changed()` rather than the generic
  /// `object_inspector` edit path: a `Combo`'s `"changed"` event payload is
  /// `{value: index, text: string}`, and the item list itself is rebuilt
  /// per-refresh from the currently-resolved atlas.
  struct field_binding {
    std::optional<bison::key_t> component_class;
    bison::key_t field_name;
  };
  std::unordered_map<bison::key_t, field_binding, bison::key_t, bison::key_t> animation_combo_widgets_;
  /// A material's `"image"` drop-target `Button`, keyed by `__wish_id`,
  /// mapped to the material's lookup name -- routed through
  /// `set_material_image_command` (see `build_material_image_row()`'s doc
  /// comment).
  std::unordered_map<bison::key_t, std::string, bison::key_t, bison::key_t> material_image_widgets_;
  /// The material Shader drop slot and its clear button, keyed by `__wish_id`,
  /// each mapped to the material it edits.
  std::unordered_map<bison::key_t, std::string, bison::key_t, bison::key_t> material_shader_widgets_;
  std::unordered_map<bison::key_t, std::string, bison::key_t, bison::key_t> material_shader_clear_widgets_;
  /// One component `AssetRef` drop slot: what it assigns and how.
  struct asset_ref_binding {
    bison::key_t component_class;
    bison::key_t field_name;
    std::string drag_class; ///< accepted tile class
    std::string setter;     ///< component method taking "name", or empty
  };
  /// Every `AssetRef` slot of the last rebuild, keyed by `__wish_id`.
  std::unordered_map<bison::key_t, asset_ref_binding, bison::key_t, bison::key_t> asset_ref_widgets_;
  /// One hand-built row of a `MeshComponent`'s sprite shader
  /// (spec/42_sprite_surface/DESIGN.md section 3.1): which slot of
  /// `"shader_params"`/`"shader_textures"` it edits. Both fields are
  /// `Hidden` (the shader decides their shape), so no `object_inspector`
  /// shows them.
  struct mesh_shader_slot {
    bison::key_t nested_field; ///< `"shader_params"_key` or `"shader_textures"_key`.
    bison::key_t slot;
  };
  /// Shader parameter `InputText` rows of the selected mesh, keyed by `__wish_id`.
  std::unordered_map<bison::key_t, mesh_shader_slot, bison::key_t, bison::key_t> mesh_param_widgets_;
  /// Shader texture drop slots of the selected mesh, keyed by `__wish_id`.
  std::unordered_map<bison::key_t, mesh_shader_slot, bison::key_t, bison::key_t> mesh_texture_widgets_;

  /// @brief Rows for the selected mesh's sprite shader parameters and extra
  ///        textures, appended to its component section.
  void build_mesh_shader_rows(context& gs, const std::string& base_path, mesh_component& mesh,
                              bison::dynamic_ptr& section_children, int32_t& idx);
  /// @brief Commits one shader slot of the selected mesh: copies its
  ///        @p slot.nested_field object with @p value set and assigns it
  ///        through `set_field_command` (undoable, a prefab override of the
  ///        whole field).
  void commit_mesh_shader_slot(context& gs, const mesh_shader_slot& slot, const bison::field& value);

  /// @brief One script slot's parameter table (spec/23_scripting/DESIGN.md
  ///        section 11): an `object_inspector` over a view built from the
  ///        script's declared parameter schema overlaid with the slot's
  ///        saved values, plus its "enabled"/"class_name" fields. Edits
  ///        commit as one `set_field_command` replacing `"slots"`.
  struct script_slot_section {
    int32_t slot = 0;
    std::shared_ptr<wish::object_inspector> inspector;
  };
  std::vector<script_slot_section> script_sections_;
  // ── Asset lists ──
  /// @brief A component field holding an ordered list of asset entries
  ///        (children "0".."n-1", each with a path and an "enabled" flag):
  ///        script slots and camera effects. `build_asset_list_row()` gives
  ///        every one the same add / replace / enable / reorder / remove UI.
  struct asset_list {
    bison::key_t component_class;
    bison::key_t field_name; ///< The component field holding the entries.
    bison::key_t path_key;   ///< The entry field holding the asset path.
    std::string drag_class;  ///< Accepted Assets-panel tiles.
    std::function<bison::dynamic_ptr(component&)> clone; ///< Deep copy of the entries.
    std::function<void(bison::dynamic& entry)> init;     ///< Other fields of a new entry.
    std::function<void(bison::dynamic& entry)> replaced; ///< After another asset is dropped on one.
  };
  /// One widget of a list: its drop target or a button.
  struct asset_list_binding {
    size_t list = 0;
    int32_t index = -1; ///< -1: the "add" slot.
    std::string action; ///< "toggle", "up", "down", "remove"; empty for a drop target.
  };
  std::vector<asset_list> asset_lists_;
  std::unordered_map<bison::key_t, asset_list_binding, bison::key_t, bison::key_t> list_drop_widgets_;
  std::unordered_map<bison::key_t, asset_list_binding, bison::key_t, bison::key_t> list_button_widgets_;
  /// @brief Entry @p index of list @p list: caption, drop target and the
  ///        open / enable / up / down / remove icon buttons on one line.
  void build_asset_list_row(context& gs, const std::string& field_path, const std::string& row_path, size_t list,
                            int32_t index, int32_t count, const std::string& caption, const std::string& current,
                            bool enabled, const std::string& kind, bison::dynamic_ptr& section_children, int32_t& idx);
  /// @brief The "Add <kind>" drop target below list @p list.
  void build_asset_list_add(context& gs, const std::string& field_path, size_t list, const std::string& kind,
                            bison::dynamic_ptr& section_children, int32_t& idx);
  /// @brief Apply @p binding's action, or a drop of @p path, as one undoable edit.
  void edit_asset_list(context& gs, const asset_list_binding& binding, const std::string& path);
  void build_script_slots(context& gs, const std::string& base_path, script_component& comp,
                          bison::dynamic_ptr& section_children, int32_t& idx, bison::dynamic_ptr& menu_items,
                          int32_t& menu_idx);
  /// @brief Commit @p mutate applied to a copy of the selected object's
  ///        script slots, as one undoable edit.
  void commit_script_slots(context& gs, const std::function<void(bison::dynamic& slots)>& mutate);
  void on_script_param_changed(context& gs, int32_t slot, const wish::object_inspector::field_edit& edit);

  /// "Solo Up To" effect menu item wish id -> slot index.
  std::unordered_map<bison::key_t, int32_t, bison::key_t, bison::key_t> solo_widgets_;
  /// @brief The camera's effect stack: add (drop), enable, reorder, remove.
  ///        An effect's parameters are edited on the asset itself.
  void build_post_effect_slots(context& gs, const std::string& base_path, camera_component& cam,
                               bison::dynamic_ptr& section_children, int32_t& idx, bison::dynamic_ptr& menu_items,
                               int32_t& menu_idx);

  // ── Selected asset settings ──
  /// @brief The selected effect's parameters and textures.
  void build_effect_asset_section(
      context& gs, const std::string& path, bison::dynamic_ptr& section_children, int32_t& idx);
  /// @brief The `.meta` settings of a selected texture atlas or shader.
  void build_meta_settings_section(
      context& gs, const std::string& path, bison::dynamic_ptr& section_children, int32_t& idx);
  void on_asset_setting_changed(context& gs, const wish::object_inspector::field_edit& edit);
  /// What `asset_settings_` edits.
  struct asset_settings_section {
    std::string path;
    std::string toolchain; ///< "postfx", "texture_atlas" or "shader".
    std::shared_ptr<wish::object_inspector> inspector;
  };
  std::optional<asset_settings_section> asset_settings_;
  /// Effect texture drop slot wish id -> texture name.
  std::unordered_map<bison::key_t, std::string, bison::key_t, bison::key_t> effect_texture_widgets_;
  /// The "open in Inspector" button beside each assigned asset slot, keyed by
  /// `__wish_id`: (asset class, asset path) to `editor_manager::select_asset()`.
  std::unordered_map<bison::key_t, std::pair<std::string, std::string>, bison::key_t, bison::key_t>
      asset_open_buttons_;
  /// Prefab section buttons, keyed by `__wish_id`: "open", "apply",
  /// "revert", "unpack".
  std::unordered_map<bison::key_t, std::string, bison::key_t, bison::key_t> prefab_buttons_;
  /// Agent Info fields of the selected asset, keyed by `__wish_id`: field name
  /// (`description`, `tags`, `notes`, `license`) -> applied on Enter (spec/31).
  std::unordered_map<bison::key_t, std::string, bison::key_t, bison::key_t> info_fields_;
  std::string info_asset_path_; ///< The asset those fields edit.
  /// @brief Writes one `.info` field of the selected asset (undoable).
  void build_agent_info_section(context& gs, const std::string& path, bison::dynamic_ptr& section_children, int32_t& idx);
  void on_asset_info_changed(context& gs, const std::string& field, const std::string& value);
  /// Component header menu items for an added prefab-instance component:
  /// widget -> (component class, "revert"/"apply").
  std::unordered_map<bison::key_t, std::pair<bison::key_t, std::string>, bison::key_t, bison::key_t>
      prefab_component_items_;
  /// Set by this window's own generic field edits: the scene-changed event
  /// they raise must not rebuild the widgets, or the edited text box loses
  /// keyboard focus after every keystroke.
  bool suppress_refresh_ = false;
  /// The shown object (or layer) is in a locked layer
  /// (spec/09_editor/DESIGN.md section 3): every `object_inspector` this
  /// rebuild stamps is `read_only` and Add Component is hidden.
  bool read_only_ = false;
  /// Which material + nested sub-object field a hand-built
  /// `"shader_params"`/`"shader_textures"` widget (see
  /// `build_material_section()`) edits -- these are per-instance fields
  /// (not declared on `MaterialAsset`'s own prototype), so they're outside
  /// anything an `object_inspector` could ever discover via reflection.
  struct nested_asset_field_binding {
    std::string asset_name;
    bison::key_t nested_field; ///< `"shader_params"_key` or `"shader_textures"_key`.
    bison::key_t field_name;
  };
  std::unordered_map<bison::key_t, nested_asset_field_binding, bison::key_t, bison::key_t> shader_param_widgets_;
  std::unordered_map<bison::key_t, nested_asset_field_binding, bison::key_t, bison::key_t>
      shader_texture_drop_widgets_;
  /// Each component section's "Remove Component" button, keyed by its
  /// `__wish_id`, mapped to the component class it removes.
  std::unordered_map<bison::key_t, bison::key_t, bison::key_t, bison::key_t> remove_buttons_;
  /// Package rows: unlink button id -> package name.
  std::unordered_map<bison::key_t, std::string, bison::key_t, bison::key_t> package_unlink_buttons_;
  /// Package drop slot id -> linked entry index (-1: "Add Package").
  std::unordered_map<bison::key_t, int32_t, bison::key_t, bison::key_t> package_drop_widgets_;
  bison::key_t package_confirm_button_{0U};    ///< "Unlink anyway"
  std::string pending_unlink_; ///< package whose unlink waits for confirmation
  std::string pending_replacement_; ///< package replacing it, or empty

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
