// MIT License © 2026 Binary Dice Games
/**
 * @file asset_manager.hpp
 * @brief genie::asset_manager -- per-session async asset loader, registered
 *        as "__GenieAssetManager" in the "genie" bison namespace.
 */
#pragma once

#include "src/assets/asset.hpp"
#include "src/assets/load_pool.hpp"

#include <context/context.hpp>

#include "src/bison/bison_object.hpp"
#include "src/bison/bison_sync.hpp"
#include "src/source_tree/source_tree.hpp"

#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace bdg::genie {

class asset_manager;
using asset_manager_ptr = std::shared_ptr<asset_manager>;

/**
 * @brief Per-session service that loads assets off the calling thread.
 *
 * Registered as `"__GenieAssetManager"` in the `"genie"` bison namespace.
 * One instance is created per session (mirrors `file_service`/`style_service`)
 * and reachable as `genie::context::asset_manager` (Step 8).
 *
 * Every call site names the asset's registered class (e.g. `"TextureAsset"_key`)
 * explicitly -- `texture_asset`, `sound_asset`, `shader_asset`, `mesh_asset`,
 * ... are independent asset kinds, each with its own cache, keyed by resolved
 * path within that kind. A path is only ever ambiguous *within* one asset
 * class; the same path requested as two different classes yields two
 * independent entries.
 *
 * `load(path, klass)` never blocks: it resolves @p path through the same
 * sandboxing `wish::file_service::resolve_path()` uses, and if this exact
 * (class, resolved path) pair hasn't been requested before, instantiates
 * @p klass via its registered factory (`dynamic::create_instance(ns, klass)`,
 * so the object comes back as its concrete registered C++ subtype), sets
 * `state = "loading"_key`, hands it back, and dispatches a background task
 * (on a `load_pool` worker) that calls the new instance's own
 * `asset::load_contents()` -- each concrete asset kind knows how to load
 * itself; `asset_manager` only orchestrates caching, scheduling, and session
 * state, never per-type decode logic. Once that call returns, the task flips
 * the asset's `state` field to `"loaded"_key`/`"failed"_key` under the
 * session's `wish::context_wlock` and marks `wish::context::dirty` so the
 * render loop wakes up and (in a later iteration) uploads decoded texture
 * pixels to the GPU.
 *
 * A previously requested (class, path) pair is served from the internal
 * cache rather than re-loaded.
 */
class asset_manager : public bison::dynamic {
 public:
  /**
   * @brief Construct a new instance (RMI methods are registered once on the
   *        prototype by `register_asset_manager()`, not here).
   * @param resource_dir  Sandboxed directory for this session's files (same
   *                      directory `file_service` uses).
   * @param session       Synchronized session wrapper, held for the manager's
   *                      lifetime; used to lock session state when a
   *                      background decode completes.
   */
  static asset_manager_ptr instantiate(std::filesystem::path resource_dir, wish::sync_context_ptr session);

  /// @brief Construct from a bison base object, a resource directory, and a
  ///        synchronized session wrapper.
  asset_manager(bison::dynamic&& base, std::filesystem::path resource_dir, wish::sync_context_ptr session);

  /// @brief Callback invoked once a `load()`-started `load_contents()` call
  ///        returns.
  /// @param loaded   The same `asset_ptr` `load()` returned.
  /// @param success  `true` if `load_contents()` returned `true` (`state` is
  ///                 now `"loaded"_key`), `false` otherwise (`"failed"_key`).
  using load_callback = std::function<void(const asset_ptr& loaded, bool success)>;

  /**
   * @brief Resolve @p path and return its (possibly still-loading) asset of
   *        class @p klass, dispatching a background `load_contents()` call
   *        if this (class, path) pair hasn't been requested before.
   * @param path        Resource-relative path, sandboxed like `texture_asset::path`.
   * @param klass       The asset's registered class in the `"genie"` namespace,
   *                    e.g. `"TextureAsset"_key`. Must name a class descending
   *                    from `asset` (the base `name`/`state` fields are required).
   * @param on_complete Optional; called exactly once, **from the background
   *                    worker** (not the calling thread, and not necessarily
   *                    before `load()` itself returns), once the asset's
   *                    `state` has settled to `"loaded"_key`/`"failed"_key`.
   *                    Since it runs on that worker, any state the callback
   *                    touches must be synchronized by the caller -- the same
   *                    way the worker itself only ever touches session state
   *                    via `context_wlock`. Only invoked for the specific
   *                    `load()` call that actually started the work: a
   *                    concurrent or later `load()` call for the same (class,
   *                    path) that instead hits the cache never has its own
   *                    `on_complete` called.
   * @throws std::runtime_error if @p path escapes the sandbox.
   */
  asset_ptr load(const std::string& path, bison::key_t klass, load_callback on_complete = nullptr);

  /**
   * @brief Load @p path as @p klass on the calling thread and return it once
   *        its `state` has settled (spec/24_prefabs/DESIGN.md decision D7).
   *
   * Returns the cached instance unchanged if it is already `loaded`;
   * otherwise (new, still loading, or failed) runs `load_contents()` now,
   * under the asset's own write lock. A background load of the same asset
   * that is still in flight simply loads the same content again afterwards.
   * Safe to call while holding the session write lock: it never takes it.
   *
   * @return The asset; check `state()` for `"failed"_key`.
   * @throws std::runtime_error if @p path escapes the sandbox or @p klass is
   *         not a registered asset class.
   */
  asset_ptr load_sync(const std::string& path, bison::key_t klass);

  /**
   * @brief Remove a previously requested asset of class @p klass so
   *        subsequent `find()` calls for it return `nullptr`.
   *
   * A no-op if @p name was never loaded (as @p klass) or escapes the sandbox
   * (unlike `load()`, this never throws -- callers may unconditionally call
   * it during cleanup without first checking whether the asset was ever
   * loaded).
   */
  void unload(const std::string& name, bison::key_t klass);

  /// @brief Changes whenever `unload()` or `add()` may have replaced what a
  ///        path loads. A caller keeping an `asset_ptr` asks again then.
  uint64_t entries_epoch() const { return entries_epoch_.load(std::memory_order_acquire); }

  /**
   * @brief Register an already-built asset under @p path, replacing any
   *        asset of the same class cached there.
   *
   * For an asset whose content is its fields rather than a file -- e.g. a
   * `FontAsset` a client instantiated and filled over RMI. @p path is
   * only the lookup key (sandboxed like `load()`'s, but no file needs to
   * exist); the cache it goes into is the asset's own class. `"name"`/
   * `"path"` are set as `load()` sets them, and an `"unloaded"` asset is
   * marked `"loaded"` (there is nothing left to load). Later `find()`/
   * `load()` calls for (class, @p path) return it.
   * @throws std::runtime_error if @p a is null or @p path escapes the
   *         sandbox.
   */
  asset_ptr add(const std::string& path, asset_ptr a);

  /**
   * @brief Look up a previously requested asset of class @p klass by the
   *        same path string passed to `load()`.
   * @return The asset (in whatever state it has reached so far), or
   *         `nullptr` if never loaded as @p klass, already unloaded, or
   *         @p name escapes the sandbox.
   */
  asset_ptr find(const std::string& name, bison::key_t klass) const;

  /**
   * @brief The file @p path names inside the resource directory (sandboxed
   *        like `load()`'s), whether or not it exists yet.
   * @return The resolved path, or an empty path if @p path is empty or
   *         escapes the sandbox.
   */
  std::filesystem::path file_path(const std::string& path) const;

  /**
   * @brief Directory holding the *source* assets (`assets/`, with their
   *        `.meta` files) the sandbox's baked files are built from
   *        (spec/13_asset_toolchains/DESIGN.md). Empty (the default) when
   *        the session has none -- editor edits then write baked files
   *        directly. Set once, right after the session is created.
   */
  void set_source_dir(source_tree sources) { sources_ = std::move(sources); }

  /// @return The source-asset directory, or an empty path if unset.
  const std::filesystem::path& source_dir() const { return sources_.root(); }
  /// @brief The source assets, external folders included: resolve resource
  ///        paths to source files through this.
  const source_tree& sources() const { return sources_; }

  /**
   * @brief Makes the baked file at resource path @p path part of the project's
   *        source directory, so an editor save survives the next rebake and is
   *        committed with the project (spec/26_genie_app_and_demos/DESIGN.md
   *        section 3.4). A `.scene` is written as its JSON source with a
   *        `"scene"` `.meta`; any other file is copied and, when missing,
   *        given a `"copy"` `.meta`.
   * @return `false` (and nothing written) when no source directory is set,
   *         @p path escapes the sandbox or the baked file is missing; also
   *         `false`, with an error logged, if a write fails. Never throws.
   */
  bool write_back_copy(const std::string& path) const;

  /// @brief Path of the `genie_asset_processor` executable the editor runs
  ///        to rebuild assets (empty: rebuilding is unavailable).
  void set_processor_path(std::filesystem::path path) { processor_path_ = std::move(path); }
  const std::filesystem::path& processor_path() const { return processor_path_; }

  /// @brief Ask the Assets panel to run the stale imports when it first opens
  ///        (spec/65_import_pipeline section 8): the bake before it skipped them.
  ///        Until `end_import_on_open()`, a file that is not there is no error.
  void set_import_on_open(bool on) {
    import_on_open_ = on;
    *importing_ = on;
  }
  /// @brief Whether to run them now; false from the second call on.
  bool take_import_on_open() { return std::exchange(import_on_open_, false); }
  /// @brief Those imports have run, or cannot: a missing file is an error again.
  void end_import_on_open() { *importing_ = false; }

  /**
   * @brief Re-run `load_contents()` on every loaded asset that has a file,
   *        in place, so components holding them see files an asset rebuild
   *        rewrote. Synchronous; assets whose file is gone keep their state.
   * @param since  Only assets whose file was written at or after this time.
   * @return The number of assets reloaded.
   */
  size_t reload_all(std::optional<std::filesystem::file_time_type> since = std::nullopt);

  /// @brief Reloads every loaded asset read from @p file (after an edit).
  void reload(const std::filesystem::path& file);

  /// @brief Number of assets whose background load has been requested but not
  ///        finished (offscreen rendering waits for this to reach 0).
  size_t loading_count() const;

  /// @brief The workers `load()` runs on, shared with `scene_loader` and the
  ///        texture streaming, so all loading together is bounded (spec/66 AST-4).
  load_pool& pool() {
    return pool_;
  }

  /// @brief Number of background `load_contents()` calls started so far.
  ///        Test-only hook confirming concurrent `load()` calls for the same
  ///        (class, path) only ever start one.
  int debug_decode_count() const {
    return decode_count_->load(std::memory_order_relaxed);
  }

 private:
  std::filesystem::path resource_dir_;
  source_tree sources_;
  std::filesystem::path processor_path_;
  bool import_on_open_ = false;
  /// Shared with the background loads, like `in_flight_`.
  std::shared_ptr<std::atomic<bool>> importing_ = std::make_shared<std::atomic<bool>>(false);
  /// Weak: the session's context owns this manager, so a strong reference
  /// here would keep the session (and every manager) alive forever.
  std::weak_ptr<wish::sync_context> session_;

  /// One independent collection per asset class, each keyed by resolved
  /// sandbox path -- e.g. `assets_[TextureAsset][path]`. Kinds never share
  /// entries, even if two different classes happen to be requested for the
  /// same underlying path.
  using asset_collection = std::unordered_map<std::string, asset_ptr>;
  using asset_table = std::unordered_map<bison::key_t, asset_collection, bison::key_t, bison::key_t>;
  mutable bison::synchronized<asset_table> assets_;
  /// `assets_` entries by the path `load()` was given, so asking again for a
  /// cached asset neither resolves the path nor takes a write lock (spec/66
  /// CPU-8). Filled and cleared only while `assets_` is write locked;
  /// cleared whenever `assets_` loses or replaces an entry.
  mutable bison::synchronized<asset_table> by_path_;
  std::atomic<uint64_t> entries_epoch_{0};

  /// In-flight guard, keyed by (class, resolved sandbox path): prevents a
  /// second decode task from starting for an asset that was `unload()`-ed
  /// and immediately re-`load()`-ed (same class and path) while its first
  /// decode is still running.
  ///
  /// Held via `shared_ptr`: a load captures it, never `asset_manager` itself,
  /// so no load can be the last owner of the manager and run its destructor
  /// (which waits for every load) from a load thread.
  using in_flight_map = std::unordered_map<bison::key_t, std::unordered_set<std::string>, bison::key_t, bison::key_t>;
  std::shared_ptr<bison::synchronized<in_flight_map>> in_flight_ =
      std::make_shared<bison::synchronized<in_flight_map>>();

  /// Same independent-lifetime reasoning as `in_flight_`: the background
  /// task increments this directly, so it must not require a strong
  /// reference back to `asset_manager`.
  std::shared_ptr<std::atomic<int>> decode_count_ = std::make_shared<std::atomic<int>>(0);

  /// Runs the `load()` calls (spec/66 AST-4). Last, so that it is destroyed
  /// (and has finished every load) before the members a load reads.
  load_pool pool_;

  /// @brief Resolve @p path against `resource_dir_`, sandboxed exactly like
  ///        `wish::file_service`.
  /// @throws std::runtime_error if @p path is empty or escapes the sandbox.
  std::string resolve_or_throw(const std::string& path) const;
};

/**
 * @brief Register `"__GenieAssetManager"` in the `"genie"` bison namespace.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_asset_manager();

} // namespace bdg::genie
