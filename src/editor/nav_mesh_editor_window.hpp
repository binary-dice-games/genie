// MIT License © 2026 Binary Dice Games
/**
 * @file nav_mesh_editor_window.hpp
 * @brief genie::nav_mesh_editor_window -- navigation-mesh bake/test panel,
 *        registered as "NavMeshEditorWindow" in the "genie" bison
 *        namespace.
 */
#pragma once

#include "src/editor/object_ref_field.hpp"
#include "src/editor/scene_path.hpp"
#include "src/events/event.hpp"

#include <ui/forms/form.hpp>
#include <ui/ui_element.hpp>
#include <ui/ui_elements/object_inspector.hpp>

#include "src/bison/bison_object.hpp"

#include <memory>

namespace bdg::genie {

class context;

/**
 * @brief Bakes a scene's navigation grid and lets the user query a test
 * path between two of its objects -- the fifth component of genie's editor
 * (see `spec/17_navigation/DESIGN.md`).
 *
 * Built as a `wish::form` with a hardcoded JSON
 * layout imported in `on_init()`) -- the simplest of the editor windows
 * structurally: like `hierarchy_window`, it reads a `"scene"` field (set
 * externally, e.g. by the EditorShell) to know which scene to operate on,
 * and it follows the editor's scene-changed channel to keep the bake settings
 * in step with edits made elsewhere (Inspector, undo).
 *
 * ## Bake
 *
 * The settings are the scene's own `"nav_*"` fields (`scene.hpp`), shown here
 * and edited through the same undoable `set_scene_field_command` as the
 * Inspector's scene section; this panel holds no copy of its own.
 *
 * ## Test Path
 *
 * Start and end are `object_ref_field`s filled by dragging objects from the
 * Hierarchy; the path runs between their pivots. A found path's waypoints
 * are pushed to `editor_manager::set_nav_test_path()`, drawn by
 * `render_nav_overlay()` (`src/imgui/genie_ui_renderer.cpp`) whenever
 * `editor_manager::show_nav_overlay()` is on.
 */
class nav_mesh_editor_window : public wish::form {
 public:
  explicit nav_mesh_editor_window(bison::dynamic&& base);
  ~nav_mesh_editor_window() override;

  /// @brief Called from the `"__setter"_key` prototype method for every
  ///        `set()` call. Intercepts `"scene"` to switch which scene this
  ///        window operates on -- see `hierarchy_window::on_set()`'s
  ///        identical contract.
  bison::dynamic on_set(const bison::dynamic& patch);

 protected:
  void on_init() override;
  void on_event(bison::key_t widget_id, bison::key_t event_name, const bison::dynamic& payload) override;

 private:
  void on_bake_clicked(context& gs);
  void on_find_path_clicked(context& gs);
  void set_status(const std::string& text);
  /// @brief Show the scene's current navigation fields in the Bake section.
  void show_settings(context& gs);
  /// @brief Buttons, drops and the overlay toggle; the session is locked.
  void handle_event(context& gs, bison::key_t widget_id, bison::key_t event_name, const bison::dynamic& payload);

  std::shared_ptr<wish::object_inspector> settings_;
  subscription_id scene_changed_sub_{0};
  bool suppress_refresh_ = false; ///< the change came from these widgets

  bison::key_t scene_name_;

  bison::key_t window_id_;
  bison::key_t btn_bake_id_;
  bison::key_t btn_find_path_id_;
  bison::key_t show_overlay_id_;

  object_ref_field start_;
  object_ref_field end_;
  wish::ui_element_ptr allow_flight_ptr_;
  wish::ui_element_ptr status_ptr_;
};

/**
 * @brief Register `nav_mesh_editor_window` as `"NavMeshEditorWindow"` in
 *        the `"genie"` bison namespace.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_nav_mesh_editor_window();

} // namespace bdg::genie
