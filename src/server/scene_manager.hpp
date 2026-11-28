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

#include <filesystem>
#include <functional>
#include <string>
#include <unordered_map>

namespace bdg::genie {

class scene_manager;
using scene_manager_ptr = std::shared_ptr<scene_manager>;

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
   * building a scene programmatically (e.g. a host application driving
   * genie purely through its C ABI, see `spec/05_server/DESIGN.md`) and saving
   * it once complete.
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

  /**
   * @brief Invoke @p fn once for every currently loaded scene, in
   *        unspecified order.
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

 private:
  std::filesystem::path resource_dir_;
  std::function<void(scene&)> on_loaded_;

  mutable bison::synchronized<std::unordered_map<bison::key_t, scene_ptr, bison::key_t, bison::key_t>> scenes_;
};

/**
 * @brief Register `"__GenieSceneManager"` in the `"genie"` bison namespace.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_scene_manager();

} // namespace bdg::genie
