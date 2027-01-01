// MIT License © 2026 Binary Dice Games
/**
 * @file genie_context.hpp
 * @brief genie::context -- per-session state for a genie session, built on
 *        wish::context.
 */
#pragma once

// Managers are only held by pointer here, so they are forward-declared: this
// header is included by most of the engine, and including their headers would
// recompile all of it on any manager change. A .cpp that uses a manager
// includes that manager's header itself
// (spec/05_server/DESIGN.md's "`genie::context`" section).
#include "src/config/game_time.hpp"
#include "src/input/input_injector.hpp"
#include "src/loading/scene_start.hpp"
#include "src/render/frame_capture.hpp"
#include "src/server/capture_hooks.hpp"

#include <context/context.hpp>

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace bdg::genie {

class animation_manager;
class animation_session;
class asset_manager;
class audio_manager;
class coroutine_manager;
class cull_volume_fader;
class editor_manager;
class event_manager;
class extension_host;
class file_system;
class input_manager;
class cursor_manager;
class localization_manager;
class nav_manager;
class vision_manager;
class net_driver;
class network_manager;
class package_manager;
class particle_manager;
class performance_manager;
class physics_manager;
class prefab_manager;
class property_animation_manager;
class path_mover;
class save_manager;
class save_participant;
class scene;
class scene_loader;
class scene_manager;
class script_manager;
class settings_store;
class thumbnail_generator;
class scene_preview_cache;
class ui_manager;
class video_manager;
class video_settings_state;

using animation_manager_ptr = std::shared_ptr<animation_manager>;
using asset_manager_ptr = std::shared_ptr<asset_manager>;
using audio_manager_ptr = std::shared_ptr<audio_manager>;
using coroutine_manager_ptr = std::shared_ptr<coroutine_manager>;
using editor_manager_ptr = std::shared_ptr<editor_manager>;
using event_manager_ptr = std::shared_ptr<event_manager>;
using file_system_ptr = std::shared_ptr<file_system>;
using input_manager_ptr = std::shared_ptr<input_manager>;
using cursor_manager_ptr = std::shared_ptr<cursor_manager>;
using localization_manager_ptr = std::shared_ptr<localization_manager>;
using nav_manager_ptr = std::shared_ptr<nav_manager>;
using vision_manager_ptr = std::shared_ptr<vision_manager>;
using cull_volume_fader_ptr = std::shared_ptr<cull_volume_fader>;
using network_manager_ptr = std::shared_ptr<network_manager>;
using package_manager_ptr = std::shared_ptr<package_manager>;
using particle_manager_ptr = std::shared_ptr<particle_manager>;
using performance_manager_ptr = std::shared_ptr<performance_manager>;
using physics_manager_ptr = std::shared_ptr<physics_manager>;
using prefab_manager_ptr = std::shared_ptr<prefab_manager>;
using property_animation_manager_ptr = std::shared_ptr<property_animation_manager>;
using save_manager_ptr = std::shared_ptr<save_manager>;
using scene_ptr = std::shared_ptr<scene>;
using scene_loader_ptr = std::shared_ptr<scene_loader>;
using scene_manager_ptr = std::shared_ptr<scene_manager>;
using script_manager_ptr = std::shared_ptr<script_manager>;
using settings_store_ptr = std::shared_ptr<settings_store>;
using ui_manager_ptr = std::shared_ptr<ui_manager>;
using video_manager_ptr = std::shared_ptr<video_manager>;

/**
 * @brief Holds genie's session-scoped singleton services, on top of
 * everything `wish::context` already provides.
 *
 * Constructed by `genie::server::on_create_context()`; its managers are
 * attached by `attach_managers()`, called from the owner's
 * `on_session_created()` once the session exists (spec/05_server/DESIGN.md's
 * "`genie::context`" section). A `Viewport` is an ordinary `wish::ui_element`
 * living in `wish::context::ui_objects`/`top_level_objects` like any other
 * widget -- it does not need its own registry entry here. It just holds a
 * `"scene"` field naming which scene (looked up via `scene_manager`) to render.
 */
/**
 * @brief Apply one engine-owned player setting (spec/44_game_ui section
 *        8.2): `audio.master_volume`/`music_volume`/`sfx_volume` set the
 *        audio buses, `locale.language` the game language, `ui.scale` and
 *        `ui.text_scale` the UI and text scales, `video.fullscreen`,
 *        `video.vsync` (bools), `video.resolution` (`"WxH"`) and
 *        `video.display_mode` (`"WxH@R"`) the window, through @p video.
 *        Other keys are left to the game's scripts. A null manager skips its
 *        keys; a value of the wrong type logs a warning.
 */
void apply_engine_setting(const std::string& key, const bison::field& value, audio_manager* audio,
                          localization_manager* localization, ui_manager* ui,
                          video_settings_state* video = nullptr);

/**
 * @brief The engine's current value of a well-known player setting, for an
 *        unset key (settings_store::set_default_provider()): the bus
 *        volumes, the language in use, the UI and text scales, and the
 *        window the app opened with (`video.*` config). Nullopt for other
 *        keys or a null manager.
 */
std::optional<bison::field> engine_setting_default(const std::string& key, const audio_manager* audio,
                                                   const localization_manager* localization,
                                                   const ui_manager* ui);

class context : public wish::context {
 public:
  using wish::context::context;

  /**
   * @brief Create and attach every session-scoped manager below.
   *
   * Called once per session by `genie::server::on_session_created()`.
   * @param sync_ctx  This session's synchronized wrapper; `asset_manager`
   *                  locks it from its background decode threads.
   */
  void attach_managers(const wish::sync_context_ptr& sync_ctx);

  /**
   * @brief Return the manager registered under @p klass (e.g.
   *        `"__GenieSceneManager"_key`), or `nullptr` for any other class.
   *
   * Used by `on_create_object()` overrides so that instantiating a manager
   * class over RMI yields the session's one existing instance instead of a
   * new, unattached object -- the same special-casing wish applies to
   * `file_service`/`style_service`.
   */
  bison::dynamic_ptr find_manager(bison::key_t klass) const;

  /// Session-scoped singleton: asynchronous scene loading
  /// (spec/35_async_loading).
  scene_loader_ptr scene_loader;

  /// Session-scoped singleton: saving and loading game progress and the
  /// global tree (spec/43_persistence).
  save_manager_ptr save_manager;
  /// Where this session's saves, `storage.json` and `settings.json` live
  /// (save_directory_for()). The owner sets it before attach_managers();
  /// empty: the save manager's default, inside `resource_dir`.
  std::filesystem::path save_dir;
  /// Saves the music track (spec/43_persistence section 6.5); kept alive
  /// here, `save_manager` holds it weakly.
  std::shared_ptr<save_participant> music_participant;

  /// Per-session virtual file system over `resource_dir`: every engine
  /// reader of session content goes through it (spec/36_asset_packages
  /// section 3.5). Created and registered first in `attach_managers()`.
  file_system_ptr files;

  /// Session-scoped singleton, mirrors `file_service`/`style_service`.
  /// Centralizes all handling of scenes -- loading, unloading, lookup by
  /// name -- so scenes are not stored directly on the context. Multiple
  /// scenes may be loaded at once (e.g. a menu scene and a gameplay scene);
  /// they are isolated from each other and looked up by name, not nested
  /// inside one another.
  scene_manager_ptr scene_manager;

  /// Session-scoped singleton, mirrors `file_service`/`style_service`.
  asset_manager_ptr asset_manager;

  /// Session-scoped singleton, mirrors `asset_manager`/`scene_manager`.
  /// Pub/sub notification hub decoupling publishers from subscribers --
  /// see spec/08_events/DESIGN.md.
  event_manager_ptr event_manager;

  /// Session-scoped singleton, mirrors `asset_manager`/`scene_manager`/
  /// `event_manager`. Undo/redo command queue and transient selection
  /// state for the editor -- see spec/09_editor/DESIGN.md.
  editor_manager_ptr editor_manager;

  /// Session-scoped singleton, mirrors `asset_manager`/`scene_manager`/
  /// `event_manager`/`editor_manager`. Owns the session's miniaudio engine
  /// and drives all audio playback -- see spec/10_audio/DESIGN.md.
  audio_manager_ptr audio_manager;

  /// Session-scoped singleton, mirrors `asset_manager`/`scene_manager`/
  /// `event_manager`/`editor_manager`/`audio_manager`. Steps every scene's
  /// Box2D world and syncs `rigidbody_component` bodies with their owning
  /// objects' `pose_component` -- see spec/11_physics/DESIGN.md.
  physics_manager_ptr physics_manager;

  /// Session-scoped singleton, mirrors `asset_manager`/`scene_manager`/
  /// `event_manager`/`editor_manager`/`audio_manager`/`physics_manager`.
  /// Bakes and queries a navigation grid per scene from Static
  /// RigidbodyComponent/NavTerrainComponent geometry, keeping it in sync
  /// with NavBlockingComponent dynamic obstacles every tick -- see
  /// spec/17_navigation/DESIGN.md.
  nav_manager_ptr nav_manager;

  /// Session-scoped sight service: what viewers see, vision maps and tracked
  /// objects -- see spec/52_visibility/DESIGN.md.
  vision_manager_ptr vision_manager;

  /// Fades cull volumes in and out -- see spec/67_cull_volumes/DESIGN.md
  /// section 4. No bison service: scripts use the component.
  cull_volume_fader_ptr cull_volume_fader;

  /// Session-scoped singleton, mirrors `asset_manager`/`scene_manager`/
  /// `event_manager`/`editor_manager`/`audio_manager`/`physics_manager`/
  /// `nav_manager`. Resolves device input into named actions, fanned out
  /// through `event_manager` -- see spec/12_input/DESIGN.md.
  input_manager_ptr input_manager;

  /// Session-scoped singleton, mirrors `asset_manager`/`scene_manager`/
  /// `event_manager`/`editor_manager`/`audio_manager`/`physics_manager`/
  /// `nav_manager`/`input_manager`. Advances every `animated_sprite_component`'s
  /// playback state -- see spec/14_animation/DESIGN.md.
  animation_manager_ptr animation_manager;

  /// Drives every `animation_component` (spec/37_animation_system section
  /// 6). Render-thread only; holds all playback state.
  property_animation_manager_ptr property_animation_manager;
  /// Moves the objects with a PathFollowerComponent (spec/74_shapes).
  std::shared_ptr<genie::path_mover> path_mover;
  /// What the editor is animating (preview and record mode, spec/37).
  std::shared_ptr<class animation_session> animation_session;

  /// Session-scoped singleton, mirrors `asset_manager`/`scene_manager`/
  /// `event_manager`/`editor_manager`/`audio_manager`/`physics_manager`/
  /// `nav_manager`/`input_manager`/`animation_manager`. Spawns and
  /// simulates every `particle_emitter_component`'s live particle pool --
  /// see `spec/19_particles/DESIGN.md`.
  particle_manager_ptr particle_manager;

  /// Session-scoped singleton, mirrors `asset_manager`/`scene_manager`/
  /// `event_manager`/`editor_manager`/`audio_manager`/`physics_manager`/
  /// `nav_manager`/`input_manager`/`animation_manager`. Decodes every
  /// `video_component`'s video file and plays its audio track through
  /// `audio_manager` -- see spec/16_video/DESIGN.md.
  video_manager_ptr video_manager;

  /// Session-scoped singleton, mirrors `asset_manager`/`scene_manager`/
  /// `event_manager`/`editor_manager`/`audio_manager`/`physics_manager`/
  /// `nav_manager`/`input_manager`/`animation_manager`. Resumes every
  /// running `genie::coroutine` -- see spec/15_coroutines/DESIGN.md.
  coroutine_manager_ptr coroutine_manager;

  /// Session-scoped singleton: runs every `ScriptComponent` slot's
  /// sandboxed Python script -- see spec/23_scripting/DESIGN.md.
  script_manager_ptr script_manager;

  /// @brief What `genie.app.quit()` does in this session (set by
  ///        `genie::server` from `set_quit_handler()` before the managers
  ///        attach). Scripts' quit requests are ignored while an editor UI
  ///        is attached (play mode inside the editor).
  std::function<void()> on_quit_requested;
  /// @brief What `genie.open_url()` does (set by `genie::server` from
  ///        `set_url_handler()` before the managers attach): opens a web
  ///        address in the player's browser, returns whether it could.
  std::function<bool(const std::string& url)> on_open_url;
  /// Set by the editor shell: the application window was asked to close, and
  /// the shell quits (through `on_quit_requested`) once it may. Called with
  /// the session write lock held. Empty without an editor.
  std::function<void(context&)> on_close_requested;
  /// Directory holding the project's `genie.project`; empty without a
  /// project. Set by `genie::server` before the managers attach.
  std::filesystem::path project_dir;
  /// The project's `project::resolution()`: the screen the editor's Game panel
  /// shows the game on. Not config `video.*`, which in the editor sizes the
  /// editor's own window. Set with `project_dir`.
  std::pair<int32_t, int32_t> project_resolution{1280, 720};
  /// Prefabs (spec/24_prefabs): instantiate, sync, apply, revert.
  prefab_manager_ptr prefab_manager;

  /// Mounts packages into `files` with reference counts
  /// (spec/36_asset_packages section 3.7). Configured by the server once
  /// the project is known; loose-file mode until then.
  package_manager_ptr package_manager;

  /// How `__GeniePerformance` reaches the server's trace capture; set by
  /// `genie::server` before the managers attach.
  capture_hooks capture;
  /// Screenshots of the server's window (MCP `get_screenshot`); empty without
  /// one. Set by `genie::server`.
  screen_capture_hooks screen_capture;
  /// Input played into the server's window (MCP `send_input`); null without
  /// one. Set by `genie::server`.
  std::shared_ptr<input_injector> injected_input;
  /// Performance statistics and capture (spec/38_performance_panel).
  performance_manager_ptr performance_manager;

  /// Extensions' per-session state and scene/tick dispatch
  /// (spec/41_project_extensions). Set by attach_managers().
  std::shared_ptr<extension_host> extensions;

  /// Multiplayer sessions and replication (spec/39_networking).
  network_manager_ptr network_manager;

  /// The mouse cursor the game shows (spec/12_input "Mouse cursors").
  cursor_manager_ptr cursor_manager;
  /// Game language and string tables (spec/44_game_ui section 7.3).
  localization_manager_ptr localization_manager;
  /// Game UI layout, input and focus (spec/44_game_ui section 4).
  ui_manager_ptr ui_manager;
  /// The player's settings (`genie.settings`, `settings:` bindings;
  /// spec/44_game_ui section 8.2).
  settings_store_ptr settings_store;
  /// Player video settings waiting for the renderer, and the display's
  /// modes (spec/44_game_ui section 8.2).
  std::shared_ptr<video_settings_state> video_settings;
  /// Set by GameShell (the player): its game view is the whole window, so
  /// video settings and the window's safe area apply to it. Never set in
  /// the editor, whose window the game must not resize.
  bool owns_window = false;

  /// @brief The player's overlay menu bar window (`game_shell`, F12). The
  ///        renderer sizes it to the window width and one menu bar's height
  ///        every frame. Null outside the player.
  wish::ui_element_ptr overlay_bar;
  /// @brief The player's game window (`game_shell`): an undocked window the
  ///        renderer sizes to the whole window every frame. Null outside the
  ///        player.
  wish::ui_element_ptr player_window;
  /// @brief Size in pixels of the player's game view as last drawn (0 until
  ///        the first frame); the overlay panels use it for their default
  ///        placement. Written by the renderer.
  mutable std::atomic<int32_t> game_view_width{0};
  mutable std::atomic<int32_t> game_view_height{0};
  /// The game time scale (`genie.time.scale`; spec/44_game_ui section 9.5),
  /// shared by every simulation manager's clock. Reset to 1 by Stop.
  game_time_ptr game_time = std::make_shared<genie::game_time>();
  /// Creates the network driver; set before attach_managers() to replace
  /// the default (the UDP driver in GENIE_ENABLE_NET builds).
  std::function<std::unique_ptr<net_driver>()> make_net_driver;

  /// Renders scene/prefab thumbnails for the asset panel on demand; created by
  /// the first request (`thumbnails_of()`; spec/13_asset_toolchains/DESIGN.md
  /// "Thumbnails"). Null in a game with no editor.
  std::shared_ptr<thumbnail_generator> thumbnails;

  /// Textures of the scene previews in the World panel and the Scene view
  /// (src/imgui/scene_preview_cache.hpp); created when one is first drawn.
  std::shared_ptr<scene_preview_cache> scene_previews;

  /// The Inspector's live picture of an effect or shader
  /// (src/imgui/asset_preview.hpp); created when one is first shown.
  std::shared_ptr<class asset_preview> asset_preview;

  /// The Inspector's font, sound and video previews
  /// (src/imgui/media_preview.hpp); created when one is first shown.
  std::shared_ptr<class media_preview> media_preview;

  /// The Inspector's editor of localization strings
  /// (src/imgui/string_table_editor.hpp); created when it is first shown.
  std::shared_ptr<class string_table_editor> string_table_editor;

  /// @brief Whether the per-frame simulation (input, coroutines, animation,
  ///        particles, video, physics, navigation) advances -- editor play
  ///        mode (spec/21_editor_ux/DESIGN.md section 11). Rendering and
  ///        audio always run.
  enum class simulation_state : int32_t {
    running, ///< the default: a game, or the editor while playing
    paused, ///< editor play mode, paused (Step advances one frame)
    stopped, ///< editor edit mode: the scene is being edited, not played
  };

  /// @brief Current simulation_state; written by editor_manager's play
  ///        controls, read by the render thread every frame.
  std::atomic<int32_t> simulation{static_cast<int32_t>(simulation_state::running)};
  /// @brief Frames to advance while not running (editor Step).
  std::atomic<int32_t> pending_steps{0};
  /// @brief Set on every state change: the render thread restarts the
  ///        managers' frame clocks before the next tick.
  std::atomic<bool> simulation_clock_reset{false};

  /// @brief The scene instance ticked last frame; when the active one differs
  ///        the managers' runtime state is released. Held until then, so a
  ///        replaced or unloaded scene's scripts still have their objects in
  ///        `on_disable`/`on_destroy`. Render thread only.
  scene_ptr ticked_scene;
  bool has_ticked_scene = false;
  /// @brief Holds a scene's start until its assets are loaded. Render thread only.
  scene_start start_gate;
  /// @brief The active scene is not loaded far enough to start: nothing is
  ///        simulated, and the game view keeps showing `ticked_scene`. Render
  ///        thread only.
  bool scene_waiting = false;
  /// @brief What a view of the active scene draws: the scene simulated this
  ///        frame, so one that has not started is never shown. Null: nothing yet.
  scene_ptr shown_scene() const;
  /// @brief Whether the simulation was stopped last frame (the performance
  ///        history restarts on Play/Stop). Render thread only.
  std::optional<bool> perf_was_stopped;

  /**
   * @brief Apply a pending scene switch and, if the active scene instance
   *        changed (switch, replace or unload), release every manager's
   *        runtime state for the old one (spec/35_async_loading section 4).
   *
   * While the simulation runs, a scene that has not started yet waits for its
   * assets (`start_gate`): the old one keeps its state, unsimulated, until then.
   * @param gpu Receives the images the scene waits for; may be null.
   * @return The scene to tick this frame; `nullptr` if there is none or it waits.
   */
  scene_ptr begin_scene_frame(deferred_capable_renderer* gpu = nullptr);
#ifndef GENIE_PLAYER_ONLY
  /// @brief After a package build: reloads the loaded assets it baked anew, so
  ///        the editor shows them, and brings the loaded scenes' instances of
  ///        a changed prefab up to date, after Stop if the game is playing.
  ///        No-op until the next build ends. Needs the session write lock.
  void reload_built_assets();
  /// @brief Assets were built since the instances were last synced.
  bool prefabs_built = false;
#endif // GENIE_PLAYER_ONLY

  /// @brief Typed view of `simulation`.
  simulation_state simulation_now() const {
    return static_cast<simulation_state>(simulation.load(std::memory_order_acquire));
  }
};

} // namespace bdg::genie
