// MIT License © 2026 Binary Dice Games
/**
 * @file editor_shell.hpp
 * @brief EditorShell: the editor's single docked workspace -- menu bar,
 *        toolbar, Scene panel and default dock layout around the
 *        Layers/Hierarchy/Inspector/Assets/Navigation panels.
 *
 * See spec/21_editor_ux/DESIGN.md section 3. A client instantiates one
 * `"EditorShell"` (setting `"scene"`) instead of instantiating each panel:
 * the shell creates the panels server-side (they stay ordinary, separately
 * testable forms), owns a fullscreen `DockSpaceViewport` whose header strip
 * carries the menu bar and the main toolbar, a Scene window holding a
 * fill-mode `Viewport` plus its own overlay toolbar, and a versioned
 * `DockLayout` placing every panel on first run.
 *
 * Like every editor window it never edits the scene directly: menu and
 * toolbar actions go through `editor_manager` commands/state, and its
 * labels (undo/redo descriptions, status line, checked tools) refresh from
 * the `on_editor_scene_changed`/`on_editor_select_object` channels.
 */
#pragma once

#include "src/editor/editor_manager.hpp"
#include "src/editor/object_templates.hpp"
#include "src/editor/scene_path.hpp"
#include "src/math/rect.hpp"

#include "src/bison/bison_object.hpp"

#include <ui/forms/form.hpp>
#include <ui/ui_element.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace bdg::genie {

class layer;

class context;
class hierarchy_window;
class layers_window;
class inspector_window;
class asset_window;
class nav_mesh_editor_window;
class animation_window;
class history_window;
class world_window;
class log_window;
class performance_window;
class tile_palette_window;
class sketch_panel;
class build_window;

/// @brief Bumped whenever the default arrangement or a panel's root key
///        changes, so users with a stale imgui.ini get the new default once
///        (wish docs/dock-layout.md "Versioning and re-applying").
inline constexpr int32_t kEditorDockLayoutVersion = 14;

/// @brief The `DockSpaceViewport` id of the editor's workspace.
inline constexpr const char* kEditorDockspaceId = "genie_editor";

/**
 * @brief World-space bounding rect of the meshes of @p refs (each mesh
 *        cell's local rect through its object's `world_transform()`), or of
 *        their positions when none has a mesh. nullopt when no ref
 *        resolves.
 */
std::optional<rect> selection_world_bounds(context& ctx, const std::vector<object_ref>& refs);

/**
 * @brief Camera center and zoom framing @p bounds in a @p view_w x
 *        @p view_h viewport with a 20% margin (Frame Selected). Zoom is
 *        clamped to [0.05, 20]; a degenerate rect keeps @p current_zoom.
 */
std::pair<vec2, float> frame_camera(const rect& bounds, float view_w, float view_h, float current_zoom);

/// @brief The editor workspace form (see file comment).
class editor_shell : public wish::form {
 public:
  explicit editor_shell(bison::dynamic&& base);
  ~editor_shell() override;

  /// @brief `"__setter"` hook: a `"scene"` patch retargets the Scene
  ///        viewport and every scene-bound panel.
  bison::dynamic on_set(const bison::dynamic& patch);

  /// @brief `"__destruct"` hook body: runs each panel's own `"__destruct"`
  ///        hook while the session's object table is still intact.
  void destruct_panels();

  /// @name Panels (for tests)
  /// @{
  layers_window* layers() const {
    return layers_.get();
  }
  hierarchy_window* hierarchy() const {
    return hierarchy_.get();
  }
  inspector_window* inspector() const {
    return inspector_.get();
  }
  asset_window* assets() const {
    return assets_.get();
  }
  nav_mesh_editor_window* navigation() const {
    return navigation_.get();
  }
  log_window* log() const {
    return log_.get();
  }
  performance_window* performance() const {
    return performance_.get();
  }
  tile_palette_window* tiles() const {
    return tiles_.get();
  }

  history_window* history() const {
    return history_.get();
  }
  build_window* builder() const {
    return build_.get();
  }
  /// @}

  /// @brief Window paths (`__path__`) of every docked panel, keyed by its
  ///        short name ("scene", "hierarchy", "inspector", "assets",
  ///        "navigation").
  const std::map<std::string, std::string>& panel_paths() const {
    return panel_paths_;
  }

  /// @brief Top-level key of the shell's own `DockSpaceViewport`.
  const std::string& root_key() const {
    return internal_root_key_;
  }

 protected:
  void on_init() override;
  void on_event(bison::key_t widget_id, bison::key_t event_name, const bison::dynamic& payload) override;

 private:
  /// Every menu item / button / shortcut the shell reacts to.
  enum class action {
    new_scene,
    open_scene,
    save_scene,
    save_scene_as,
    close_prefab, ///< leave prefab edit mode (spec/24_prefabs)
    undo,
    redo,
    duplicate,
    remove,
    rename,
    frame_selected,
    reset_camera,
    build,       ///< File > Build (spec/36_asset_packages)
    build_run,   ///< File > Build and Run
    clean_build, ///< File > Clean Build
    exit_application, ///< File > Exit
    play, ///< toggles Play/Stop
    pause,
    step,
    clear_save_data, ///< Edit > Clear Save Data (spec/43_persistence section 8)
    tool_pan,
    tool_move,
    tool_rotate,
    tool_scale,
    tool_bone,
    tool_rect,
    pivot_mode, ///< `action_arg_` holds the pivot_mode index
    toggle_gizmo_space, ///< toolbar Local/Global
    toggle_grid,
    toggle_snap, ///< toolbar Snap to Grid
    toggle_cull_preview, ///< View > Preview Cull Volumes (spec/67_cull_volumes)
    toggle_particle_preview, ///< View > Preview Particles (spec/73_particle_shapes)
    toggle_post_preview, ///< View > Preview Post-Processing (spec/34_post_processing)
    toggle_nav_overlay,
    toggle_physics_overlay,
    toggle_tile_tool, ///< brush on/off (spec/30_tilemaps)
    toggle_block_tool, ///< the same in Blocks mode (spec/71_block_shapes)
    toggle_tile_grid,
    toggle_sketch_mode, ///< View > Sketch Mode (K): spec/32_sketch_layer
    toggle_show_sketch, ///< View > Show Sketch
    preview_language,      ///< `action_arg_` holds the language code
    game_aspect,           ///< `action_arg_` holds the Game panel's aspect menu index
    toggle_gizmo_category, ///< `action_arg_` holds the `ViewportIcon` category
    view_direction,        ///< `action_arg_` holds the `view_heading` number
    set_view_pitch,        ///< `action_arg_` holds the `view_pitch` number (spec/55, spec/61)
    toggle_view_perspective, ///< Scene view: flat or in perspective (spec/55).
    toggle_nearer_slices,    ///< Side view: hide rows in front of the edited one.
    toggle_side_walls,
    toggle_world,
    debug_view, ///< `action_arg_` holds the viewport_debug_view index
    toggle_panel, ///< `action_arg_` holds the panel's short name
    reset_layout,
    create_object, ///< `action_arg_` holds the class key id
    create_layer,        ///< Create > Layer
    create_sketch_layer, ///< Create > Sketch Layer
    dialog_confirm,
    dialog_cancel,
    dialog_pick, ///< `action_arg_` holds the picked file path
    dialog_path_changed, ///< the path field was edited
    prompt_confirm, ///< a yes/no prompt's confirming button
    prompt_save,    ///< unsaved-changes prompt
    prompt_discard,
    prompt_cancel,
  };
  struct bound_action {
    action act;
    std::string arg;
    int32_t view = kActiveView; ///< The Scene view it makes active and acts on.
  };

  template <typename Panel>
  std::shared_ptr<Panel> make_panel(bison::key_t klass, const std::string& short_name);
  std::string build_layout_json(context& gs);
  void bind(const std::string& path, action act, std::string arg = {}, int32_t view = kActiveView);
  wish::ui_element_ptr element(const std::string& path) const;
  /// @brief The Viewport of the active Scene view.
  wish::ui_element_ptr active_viewport(context& gs) const;
  /// @brief Keeps the active Scene view one whose window is open, and starts a
  ///        view opened for the first time at the active one's camera.
  void sync_scene_views(context& gs);
  /// @brief The object of the panel @p short_name: the Scene and Game windows
  ///        belong to the shell's own tree, the others are forms.
  wish::ui_element_ptr panel(const std::string& short_name) const;

  void run(context& gs, const bound_action& a);
  /// The Performance panel collects only while it is shown.
  void sync_performance_collection(context& gs);
  /// @brief Call after showing or hiding panels: some only work while visible.
  void on_panel_visibility_changed(context& gs);
  void refresh_chrome(context& gs);
  void create_object(context& gs, size_t choice);
  void frame_selection(context& gs);
  /// @brief Centre and fit the Scene view on @p refs, objects drawn in
  ///        @p lyr (null: the reference plane).
  void frame_objects(context& gs, const std::vector<object_ref>& refs, layer* lyr);
  /// @brief Apply an editor_manager::request_view() (MCP set_scene_view).
  void apply_view_request(context& gs, const view_request& request);
  void new_scene(context& gs);
  bool save_scene(context& gs, const std::string& path);
  /// @brief Replace the edited scene with the one in the file @p path, under
  ///        the file's name. On failure the edited scene stays.
  bool open_scene(context& gs, const std::string& path);
  void show_dialog(context& gs, bool save);
  void close_dialog();
  /// @brief Highlights only the listed file matching the path field, and shows
  ///        that scene's thumbnail and `.info` description beside the list.
  void sync_dialog_selection(context& gs);
  /// @brief Whether the edited scene (or prefab) differs from its file.
  bool has_unsaved_changes(context& gs) const;
  /// @brief Run @p next now, or after a Save / Don't Save / Cancel prompt
  ///        when there are unsaved changes (Cancel drops it).
  void guard_unsaved(context& gs, std::function<void(context&)> next);
  void show_prompt();
  /// @brief Shows the modal Window @p json, binding its buttons to actions.
  void open_prompt(const std::string& json, const std::vector<std::pair<std::string, action>>& bindings);
  void close_prompt();
  /// @brief The application window was asked to close: quit, asking first.
  void request_application_close(context& gs);
  void retarget_scene(context& gs, bison::key_t scene);
  /// @brief File > Build / Build and Run / Clean Build.
  void start_build(context& gs, bool clean, bool run);

  bison::key_t scene_name_;
  std::string scene_path_; ///< sandbox-relative path last saved/opened
  /// scene_path_ of the scenes the shell moved away from, by scene name; only
  /// good for the same scene instance.
  std::map<uint64_t, std::pair<std::weak_ptr<scene>, std::string>> left_paths_;
  std::shared_ptr<layers_window> layers_;
  std::shared_ptr<hierarchy_window> hierarchy_;
  std::shared_ptr<inspector_window> inspector_;
  std::shared_ptr<asset_window> assets_;
  std::shared_ptr<nav_mesh_editor_window> navigation_;
  std::shared_ptr<log_window> log_;
  std::shared_ptr<performance_window> performance_; ///< Hidden until opened.
  std::shared_ptr<tile_palette_window> tiles_;
  std::shared_ptr<sketch_panel> sketch_;
  std::shared_ptr<history_window> history_;
  std::shared_ptr<world_window> world_;
  std::shared_ptr<animation_window> animation_;
  std::shared_ptr<build_window> build_;
  std::map<std::string, std::string> panel_paths_;
  std::vector<create_choice> create_choices_; ///< Create menu entries by flat index.
  /// `ViewportIcon` categories listed in the Scene bar's "Icons" menu.
  std::vector<std::string> gizmo_categories_;
  /// Language codes listed in the Scene bar's "Language" preview menu
  /// (spec/44_game_ui/DESIGN.md section 11): the shipped ones, then `qps`.
  std::vector<std::string> preview_languages_;
  size_t game_aspect_ = 0; ///< Entry of the Game panel's aspect menu; 0 is the project's resolution.
  std::map<uint64_t, bound_action> actions_; ///< wish id -> action
  std::map<std::string, uint64_t> path_ids_; ///< relative path -> wish id
  std::string dialog_root_; ///< top-level key of the open file dialog, if any
  bool dialog_save_ = false;
  std::vector<std::string> dialog_files_; ///< scene files the dialog lists
  std::vector<std::string> dialog_ids_; ///< dynamic dialog element ids
  std::string prompt_root_; ///< top-level key of the unsaved-changes prompt, if open
  std::vector<uint64_t> prompt_ids_;
  std::function<void(context&)> pending_;     ///< what the prompt is guarding
  std::function<void(context&)> after_save_;  ///< runs once Save As succeeds
  std::function<void(context&)> after_close_; ///< runs once the closing modal is gone
  uint64_t frame_requests_seen_ = 0; ///< editor_manager::frame_requests() handled
  uint64_t panel_requests_seen_ = 0; ///< editor_manager::panel_request() handled
  uint64_t view_requests_seen_ = 0;  ///< editor_manager::scene_view_request() handled
  uint64_t scene_changed_sub_ = 0;
  uint64_t select_sub_ = 0;
  uint64_t history_sub_ = 0;
  /// `editor_manager::open_scene_request()` last handled.
  uint64_t open_requests_seen_ = 0;
  /// Scene file the shown world was last chosen for.
  std::string world_followed_;
  uint64_t view_sub_ = 0;
  /// Scene views opened so far: each keeps its camera from then on.
  std::array<bool, kMaxSceneViews> views_opened_{true};
};

/// @brief Registers `"EditorShell"` in the `"genie"` namespace.
void register_editor_shell();

} // namespace bdg::genie
