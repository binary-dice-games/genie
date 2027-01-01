// MIT License © 2026 Binary Dice Games
/**
 * @file script_runtime.hpp
 * @brief genie::script_runtime -- the live scripting state of one session:
 *        its VM, compiled script modules, Behaviour instances, event routes,
 *        coroutines and deferred scene operations
 *        (spec/23_scripting/DESIGN.md section 8).
 *
 * Owned by `script_manager`; exposes no PocketPy types. Every public method
 * is thread-safe (one recursive mutex), but script code only ever runs on
 * the thread calling `tick()`/`late_tick()` (or the coroutine/event
 * callbacks those trigger): calls from other threads are queued.
 */
#pragma once

#include "src/config/game_time.hpp"
#include "src/perf/memory_report.hpp"
#include "src/scripting/script_vm.hpp"

#include "src/bison/bison_object.hpp"

#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bdg::genie {

class scene_manager;
class event_manager;
class asset_manager;
class coroutine_manager;
class object;
class network_manager;
class save_manager;

/// @brief Engine services a session's scripts reach (DESIGN 9).
class scene_loader;

struct script_services {
  std::shared_ptr<scene_manager> scenes;
  /// Asynchronous loading (`genie.scene.load_async`, spec/35_async_loading).
  std::shared_ptr<scene_loader> loader;
  std::shared_ptr<event_manager> events;
  std::shared_ptr<asset_manager> assets;
  std::shared_ptr<coroutine_manager> coroutines;
  bison::dynamic_ptr audio; ///< audio_manager, exposed as genie.audio
  bison::dynamic_ptr input; ///< input_manager, exposed as genie.input
  bison::dynamic_ptr cursor; ///< cursor_manager, behind genie.cursor
  bison::dynamic_ptr nav; ///< nav_manager, exposed as genie.nav
  bison::dynamic_ptr physics; ///< physics_manager, exposed as genie.physics
  bison::dynamic_ptr vision; ///< vision_manager, exposed as genie.vision
  bison::dynamic_ptr
      animation; ///< animation_manager, exposed as genie.animation
  bison::dynamic_ptr packages; ///< package_manager, exposed as genie.packages
  /// localization_manager, exposed as genie.i18n (spec/44_game_ui section 8).
  bison::dynamic_ptr localization;
  /// ui_manager, exposed as genie.ui (spec/44_game_ui section 6).
  bison::dynamic_ptr ui;
  /// The session's game time scale, `genie.time.scale` (spec/44_game_ui
  /// section 9.5). Null: scale fixed at 1.
  game_time_ptr time;
  /// settings_store, exposed as genie.settings (spec/44_game_ui 8.2).
  bison::dynamic_ptr settings;
  std::filesystem::path resource_dir; ///< session sandbox (save data)
  /// Builds an unattached linked instance of a `.prefab` (prefab_manager::
  /// make_instance(); spec/24_prefabs), for genie.scene.instantiate().
  /// Throws std::runtime_error on failure.
  std::function<std::shared_ptr<object>(const std::string& path)> make_prefab_instance;
  /// genie.app.quit(): ends the application. Empty when nothing can quit
  /// (the call is then logged and ignored).
  std::function<void()> request_quit;
  /// genie.open_url(): opens a web address (checked: http or https) in the
  /// player's browser. Returns whether that was possible. Empty: never.
  std::function<bool(const std::string& url)> open_url;
  /// The session's network manager (spec/39_networking section 12), read at
  /// each use because a session may replace it. Empty or null: offline,
  /// where every script role runs.
  std::function<std::shared_ptr<network_manager>()> network;
  /// Saving and loading progress (`genie.save`, spec/43_persistence).
  std::shared_ptr<save_manager> saves;
};

/// @brief Script-visible state of one slot (DESIGN 8.4), for status().
struct script_slot_status {
  std::string scene;
  std::uint32_t object_id = 0;
  std::string object_name;
  int32_t slot = 0;
  std::string script;
  std::string class_name;
  std::string state; ///< "ok", "disabled", "faulted", "compile_error"
  std::string error;
};

class script_runtime {
 public:
  script_runtime(script_services services, script_limits limits);
  ~script_runtime();
  script_runtime(const script_runtime&) = delete;
  script_runtime& operator=(const script_runtime&) = delete;

  /// @brief The Python heap's size (0 before the first script ran).
  int64_t heap_bytes() const;

  /// @brief Appends what scripting holds, for the performance panel's memory
  ///        report: the Python heap, the engine-side data of each script's
  ///        instances and the runtime's own tables (the last two estimated).
  ///        Objects that scripts spawned belong to their scene, not to this.
  void memory_usage(std::vector<perf::memory_item>& out) const;

  /// @brief Reconcile instances with the scene tree, then on_start/on_tick.
  void tick(float dt);
  /// @brief This frame's wall-clock delta before the game time scale
  ///        (`genie.time.unscaled_dt`); call before tick().
  void set_unscaled_dt(float dt);
  /// @brief on_late_tick, queued messages/calls, script-published channels,
  ///        and deferred destroy/load operations.
  void late_tick(float dt);
  /// @brief Removes an object with its children in this frame's
  ///        `late_tick()`, as `genie.destroy()` does.
  void destroy_later(std::uint32_t object_id);
  /// @brief Destroy every instance (on_disable/on_destroy), e.g. on Stop.
  void clear();

  /// @brief Destroy the instances of every scene but the global tree (the
  ///        active scene changed, spec/43_persistence section 6.4).
  void clear_scene_instances();

  /// @brief Destroy the global tree's instances (it was replaced).
  void clear_global_instances();

  // ── saves (spec/43_persistence) ───────────────────────────────────────

  /// @brief on_save and genie.Saved write-back for these objects' scripts.
  void prepare_save(const std::vector<std::uint32_t>& object_ids);

  /// @brief Destroy these objects' instances now (a restore replaces them).
  void release_objects(const std::vector<std::uint32_t>& object_ids);

  /// @brief Call on_restore on these objects' instances after their on_start.
  void mark_restored(const std::vector<std::uint32_t>& object_ids);

  /// @brief Queue `genie.send(object, name, **params)` from C++/RMI.
  void queue_message(
      std::uint32_t object_id,
      std::string name,
      bison::dynamic_ptr params);
  /// @brief Queue a call of @p method on one slot's instance.
  void queue_call(
      std::uint32_t object_id,
      int32_t slot,
      std::string method,
      bison::dynamic_ptr params);

  std::vector<script_slot_status> status();

  /// @brief The `genie.storage` value of @p key as a field (bool, int,
  ///        float or str), or nullopt when unset, of another type, or the VM
  ///        is not running. The `storage:` UI binding (spec/44_game_ui 8.2).
  std::optional<bison::field> storage_value(const std::string& key);
  /// @brief Number of live Behaviour instances.
  std::size_t instance_count();

  /// @brief How often the active and global scenes were walked for scripts:
  ///        only after their objects or components changed. For tests.
  std::uint64_t scene_walks();
  /// @brief Public primitive attributes of a slot's instance as of the last
  ///        tick (DESIGN 7.6), plus `"net"`: the object's NetVars
  ///        (spec/39_networking section 12.3); null if no such instance.
  bison::dynamic_ptr script_state(std::uint32_t object_id, int32_t slot);
  /**
   * @brief Declared parameters of @p script's class: one field per param
   *        holding its default, with its Inspector attributes (DisplayName,
   *        Order and those of its `Param(...)`) and a `"__kind"` sub-object
   *        mapping param name to kind (float/int/bool/str/vec2/vec3/sound/
   *        scene/script/asset). Compiles the script if needed.
   * @param error  Set to the compile or declaration error when the result is null.
   */
  bison::dynamic_ptr param_schema(
      const std::string& script,
      const std::string& class_name,
      std::string* error);
  /// @brief Recompile @p script (or every script when empty) next tick.
  void reload(const std::string& script);

  /// @brief Whether any live script defines on_click/on_pointer_enter/
  ///        on_pointer_exit (so the Viewport needs to pick at all).
  bool any_pointer_listeners();
  /// @brief Whether a script on object @p object_id defines a pointer
  ///        callback (pointer picking candidates, DESIGN 8.6).
  bool wants_pointer_events(std::uint32_t object_id);

  /// @brief The session VM, or null before scripts first ran.
  std::shared_ptr<script_vm> vm();

#if GENIE_ENABLE_SCRIPT_DEBUGGER
  /// @brief Script debugger hooks (spec/58_script_debugger section 4.1).
  struct debug_hooks {
    /// The VM exists and no entry is active (each tick, VM thread).
    std::function<void(const std::shared_ptr<script_vm>&)> vm_ready;
    /// Script output: category `stdout` (print) or `stderr` (faults).
    std::function<void(std::string_view category, std::string_view text)> output;
  };
  void set_debug_hooks(debug_hooks hooks);
  /// @brief Which engine call is running a script, e.g. `on_tick — Player
  ///        on 'hero' (slot 0)`; empty when none (VM thread).
  std::string debug_entry_label();
#endif

  struct impl;

 private:
  std::shared_ptr<impl> impl_;
};

} // namespace bdg::genie
