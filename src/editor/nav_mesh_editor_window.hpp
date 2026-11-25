// MIT License © 2026 Binary Dice Games
/**
 * @file nav_mesh_editor_window.hpp
 * @brief genie::nav_mesh_editor_window -- navigation-mesh bake/test panel,
 *        registered as "NavMeshEditorWindow" in the "genie" bison
 *        namespace.
 */
#pragma once

#include "src/editor/scene_path.hpp"

#include <ui/forms/form.hpp>
#include <ui/ui_element.hpp>

#include "src/bison/bison_object.hpp"

namespace bdg::genie {

class context;

/**
 * @brief Configures and bakes a scene's navigation grid, and lets the user
 * query a test path between two typed-in points -- the fifth component of
 * genie's editor (see top-level `DESIGN.md`'s navigation section).
 *
 * Built the same way `transform_toolbar` is (`wish::form`, a hardcoded JSON
 * layout imported in `on_init()`) -- the simplest of the editor windows
 * structurally: like `hierarchy_window`, it reads a `"scene"` field (set
 * externally, e.g. by `app/demo_client.cpp`) to know which scene to operate on,
 * but like `transform_toolbar` it neither subscribes to any
 * `editor_manager` event channel nor needs one itself, since **Bake** and
 * **Find Path** are both explicit, one-shot button actions rather than
 * something that needs to stay in sync with a live event stream.
 *
 * ## Bake
 *
 * Reads every numeric/mode control's current value directly off its own
 * `wish::ui_element` (the same "trusted, already applied client-side"
 * convention `inspector_window`'s field editors use), builds a
 * `nav_bake_params`, writes those same values back into the scene's own
 * persisted `"nav_*"` fields (`scene.hpp`) so they survive a save/load and
 * repopulate this panel identically next time, then calls
 * `nav_manager::bake()`.
 *
 * ## Test Path
 *
 * Unlike a click-to-pick-two-points-in-the-Viewport flow, start/end are
 * plain typed-in world coordinates (`InputFloat` x/y pairs) -- clicking in
 * the Viewport would need to hook into its existing click-routing/gizmo
 * state machine (`spec/09_editor/DESIGN.md`), out of scope for this panel. A
 * found path's waypoints are pushed to `editor_manager::set_nav_test_path()`,
 * drawn by `render_nav_overlay()` (`src/imgui/genie_ui_renderer.cpp`)
 * whenever `editor_manager::show_nav_overlay()` is on -- a genuine
 * click-to-pick flow is a stated follow-up.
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

  bison::key_t scene_name_;

  bison::key_t window_id_;
  bison::key_t btn_bake_id_;
  bison::key_t btn_find_path_id_;
  bison::key_t show_overlay_id_;

  wish::ui_element_ptr cell_size_ptr_;
  wish::ui_element_ptr mode_ptr_;
  wish::ui_element_ptr jump_height_ptr_;
  wish::ui_element_ptr jump_distance_ptr_;
  wish::ui_element_ptr agent_radius_ptr_;
  wish::ui_element_ptr bounds_margin_ptr_;
  wish::ui_element_ptr start_x_ptr_;
  wish::ui_element_ptr start_y_ptr_;
  wish::ui_element_ptr end_x_ptr_;
  wish::ui_element_ptr end_y_ptr_;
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
