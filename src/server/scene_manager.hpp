// MIT License © 2026 Binary Dice Games
/**
 * @file scene_manager.hpp
 * @brief genie::scene_manager -- per-session scene load/unload/lookup
 *        singleton, registered as "__GenieSceneManager" in the "genie"
 *        bison namespace.
 */
#pragma once

#include "src/scene/scene.hpp"

#include "src/bison/bison_object.hpp"
#include "src/bison/bison_sync.hpp"

#include <atomic>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>

namespace bdg::genie {

class scene_manager;
using scene_manager_ptr = std::shared_ptr<scene_manager>;
class package_manager;

/**
 * @brief Per-session service centralizing all handling of loaded `scene`s.
 *
 * Registered as `"__GenieSceneManager"` in the `"genie"` bison namespace.
 * One instance is created per session (mirrors `asset_manager`) and
 * reachable as `genie::context::scene_manager` (spec/05_server/DESIGN.md's
 * "`genie::context`" section). A `scene` is never stored directly on
 * `genie::context` -- all access goes through this class, keyed by a
 * caller-supplied name rather than nested inside one another, so e.g. a menu
 * scene and a gameplay scene can be loaded at once without either being nested
 * inside the other.
 *
 * Unlike `asset_manager`, loading is synchronous: `scene::load()` is a plain
 * blocking file read + deserialize (spec/04_scene_graph/DESIGN.md's "Core
 * types" section), not a background decode.
 */
class scene_manager : public bison::dynamic {
 public:
  /**
   * @brief Construct a new instance (RMI methods are registered once on the
   *        prototype by `register_scene_manager()`, not here).
   * @param resource_dir  Sandboxed directory `scene::save`/`load` resolve
   *                      paths against (same directory `file_service` uses).
   */
  static scene_manager_ptr instantiate(std::filesystem::path resource_dir);

  /// @brief Construct from a bison base object and a resource directory.
  scene_manager(bison::dynamic&& base, std::filesystem::path resource_dir);

  /**
   * @brief Load a scene from @p path and register it under @p name for
   *        later `find()`/`unload()` calls, replacing any scene already
   *        registered under that name.
   * @param path  Resource-relative source path, sandboxed like `scene::load()`.
   * @param name  Lookup key for this scene, independent of @p path.
   * @throws std::runtime_error under the same conditions as `scene::load()`.
   */
  scene_ptr load(const std::string& path, bison::key_t name);

  /**
   * @brief Create a fresh, empty scene and register it under @p name for
   *        later `find()`/`save()`/`unload()` calls, replacing any scene
   *        already registered under that name.
   *
   * Unlike `load()`, this reads nothing from disk -- the entry point for
   * building a scene programmatically (e.g. a client or MCP tool
   * building one over RMI) and saving it once complete.
   * @param name  Lookup key for this scene, same convention as `load()`.
   * @return The newly created, empty scene.
   */
  scene_ptr create(bison::key_t name);

  /**
   * @brief Register an existing scene under @p name, replacing any scene
   *        already registered under that name.
   *
   * The entry point for a client that assembles a scene over RMI
   * (instantiate a `Scene`, `Layer`s, `Object`s and components, link them
   * with their bison methods, then `add` it). Links every layer's objects
   * and rebuilds the id index, as `load()` does.
   * @throws std::runtime_error if @p sc is null.
   */
  scene_ptr add(bison::key_t name, scene_ptr sc);

  /// @brief Remove a previously loaded scene so subsequent `find()` calls
  ///        for @p name return `nullptr`. No-op if @p name was never loaded.
  void unload(bison::key_t name);

  /// @brief Look up a previously loaded scene by the @p name passed to `load()`.
  /// @return The scene, or `nullptr` if no scene is registered under @p name.
  scene_ptr find(bison::key_t name) const;

  // ── the active scene (spec/35_async_loading/DESIGN.md section 4) ────────

  /**
   * @brief Make @p name the one scene that is simulated, from the next
   *        apply_switch() (the next frame).
   *
   * The first scene registered while none is active becomes active at once.
   * @throws std::runtime_error if no scene is registered under @p name.
   */
  void set_active(bison::key_t name);

  /// @brief Key of the active scene, or a zero key if there is none.
  bison::key_t active() const;

  /// @brief The active scene, or `nullptr` if there is none.
  scene_ptr active_scene() const;

  /// @brief Key of the last active scene that was not a loading screen, or a
  ///        zero key. Zero too once that scene is unloaded or replaced.
  bison::key_t previous() const;

  /// @brief Whether the active scene runs: false while it waits for its
  ///        assets (spec/35_async_loading section 5). Any thread.
  bool started() const { return started_.load(std::memory_order_acquire); }

  /// @brief Called by the session tick every frame.
  void set_started(bool started) { started_.store(started, std::memory_order_release); }

  /// @brief Apply a pending set_active(). Called once per frame, before any
  ///        scene is ticked.
  void apply_switch();

  /// @brief Mark @p name as a loading screen, which previous() skips.
  void mark_loading_screen(bison::key_t name);

  /**
   * @brief add() for a short-lived internal scene (e.g. a thumbnail render)
   *        that must never become the active one.
   */
  scene_ptr add_scratch(bison::key_t name, scene_ptr sc);

  /**
   * @brief Invoke @p fn once for every currently loaded scene, in
   *        unspecified order.
   *
   * Skips the global scene (`global_scene()`).
   *
   * Used by `genie::update_session()` (`src/imgui/genie_ui_renderer.cpp`) to
   * tick every session-scoped manager for every loaded scene exactly once
   * per frame, independent of how many (if any) `Viewport` widgets currently
   * display each one.
   * @param fn  Called with each scene's lookup name and a reference to the
   *            scene itself. Must not call back into `load()`/`create()`/
   *            `unload()` on this manager (would deadlock on `scenes_`'s
   *            own lock).
   */
  void for_each_scene(const std::function<void(bison::key_t, scene&)>& fn) const;

  /**
   * @brief Save a previously loaded scene to @p path.
   * @param name  Lookup key passed to `load()`.
   * @param path  Resource-relative destination path, sandboxed like `scene::save()`.
   * @throws std::runtime_error if no scene is registered under @p name, or
   *         under the same conditions as `scene::save()`.
   */
  void save(bison::key_t name, const std::string& path) const;

  /**
   * @brief Hook run on every scene load() produces, after it is registered
   *        (genie::context uses it to sync prefab instances, spec/24_prefabs).
   *        Runs on the loading thread; must not throw.
   */
  void set_on_loaded(std::function<void(scene&)> fn) {
    on_loaded_ = std::move(fn);
  }

  /// @brief Hook run when load() or unload() takes a name over, so a pending
  ///        asynchronous load of it can be cancelled. Must not throw.
  void set_on_claimed(std::function<void(bison::key_t)> fn) {
    on_claimed_ = std::move(fn);
  }

  /**
   * @brief Hook asked before the active scene is replaced: by `load()` or
   *        `publish_loaded()` under the active scene's name, or by
   *        `set_active()` naming another scene. Throws to refuse (a network
   *        session's non-host peer, spec/39_networking section 10.4).
   */
  void set_switch_guard(std::function<void(bison::key_t name)> fn) {
    switch_guard_ = std::move(fn);
  }

  /**
   * @brief Register a scene assembled elsewhere (the asynchronous loader),
   *        running the same on_loaded hook load() runs.
   * @param packages_from  Package holder whose references the scene takes
   *        over (spec/36 section 4.2), e.g. the load job's; empty: the
   *        scene holds none.
   */
  void publish_loaded(bison::key_t name, scene_ptr sc, const std::string& packages_from = {});

  /**
   * @brief publish_loaded() without the on_loaded hook: a restored save is a
   *        snapshot, so its prefab instances are not synced
   *        (spec/43_persistence section 9).
   */
  void publish_restored(bison::key_t name, scene_ptr sc, const std::string& packages_from = {});

  /// @brief Use @p pm for package references (spec/36 section 4.2): each
  ///        registered scene holds `holder_of(name)`.
  void set_package_manager(std::weak_ptr<package_manager> pm) { packages_ = std::move(pm); }
  /// @brief The package manager, or null.
  std::shared_ptr<package_manager> packages() const { return packages_.lock(); }
  /// @brief Package holder name of the scene registered under @p name.
  static std::string holder_of(bison::key_t name);

  // ── the global tree (spec/43_persistence/DESIGN.md section 3.1) ─────────

  /// @brief Readable name of the reserved global scene, `"__global"`.
  static constexpr const char* kGlobalName = "__global";

  /// @brief Key of the global scene (its name registered as readable).
  static bison::key_t global_key();

  /**
   * @brief The per-session global scene: always loaded, never active, never
   *        ticked by the per-scene managers, never released by a switch.
   *        `find(global_key())` returns it too; `for_each_scene()` skips it.
   * @return The scene, or `nullptr` before `set_global_scene()`.
   */
  scene_ptr global_scene() const;

  /**
   * @brief Install @p sc as the global scene (session setup,
   *        `save_manager`). Links and reindexes it. Not reachable over RMI:
   *        clients change the global tree through its objects only.
   */
  void set_global_scene(scene_ptr sc);

  /// @brief Directory scene paths resolve against.
  const std::filesystem::path& resource_dir() const {
    return resource_dir_;
  }

 private:
  struct switch_state {
    bison::key_t active{0U};
    std::optional<bison::key_t> pending;
    bison::key_t previous{0U};
    std::unordered_map<bison::key_t, bool, bison::key_t, bison::key_t> loading_screens;
  };

  void store(bison::key_t name, scene_ptr sc, bool may_activate, const std::string& packages_from = {});
  void publish(bison::key_t name, scene_ptr sc, const std::string& packages_from, bool run_hook);
  /// @throws std::runtime_error when @p name is the global scene's key.
  static void refuse_global(bison::key_t name, const char* what);
  mutable bison::synchronized<scene_ptr> global_;
  std::weak_ptr<package_manager> packages_;

  mutable bison::synchronized<switch_state> switch_;
  std::atomic<bool> started_{false};
  std::filesystem::path resource_dir_;
  std::function<void(scene&)> on_loaded_;
  std::function<void(bison::key_t)> on_claimed_;
  std::function<void(bison::key_t)> switch_guard_;

  mutable bison::synchronized<std::unordered_map<bison::key_t, scene_ptr, bison::key_t, bison::key_t>> scenes_;
};

/**
 * @brief Register `"__GenieSceneManager"` in the `"genie"` bison namespace.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_scene_manager();

} // namespace bdg::genie
