// MIT License © 2026 Binary Dice Games
/**
 * @file asset.hpp
 * @brief genie::asset -- base class for loadable resources (textures,
 *        atlases, ...), registered as "Asset" in the "genie" bison
 *        namespace.
 */
#pragma once

#include "src/bison/bison_object.hpp"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <shared_mutex>

namespace bdg::genie {

/**
 * @brief Base class for loadable resources.
 *
 * Fields (registered by `register_asset()`):
 *  - `"name"` (`key_t`) -- unique lookup name, assigned by whatever creates
 *    the asset (e.g. `asset_manager::load()` in Step 5).
 *  - `"state"` (`key_t`) -- one of `"unloaded"_key`/`"loading"_key`/
 *    `"loaded"_key`/`"failed"_key`, defaulting to `"unloaded"_key`.
 *
 * Inherits `bison::cloneable_dynamic<asset>` so `clone_ptr()` on a plain
 * `asset` instance preserves its concrete type. Subclasses (`texture_asset`,
 * `atlas_asset`) provide their own `clone_ptr()` override so cloning
 * preserves *their* concrete type too -- see `bison::cloneable_dynamic`'s
 * doc comment on multi-level hierarchies.
 *
 * ## Thread safety
 *
 * `asset_manager::load()` returns an asset immediately and populates it (via
 * `load_contents()`) on a background worker while the calling thread keeps
 * running -- by design, a caller is expected to read a just-requested
 * asset's fields (and any concrete subclass's own C++-member state, e.g.
 * `shader_asset::fragment_spv()`) before that background load finishes (see
 * `sprite_component::resolved_shader()`'s "still-loading" handling). `fields_`
 * (bison's field map, mutated even by notionally-const lookups -- see
 * `bison::dynamic::findField()`'s mutable cache) and any subclass's own
 * plain C++ members are otherwise unsynchronized, so this expected
 * read/write overlap is a genuine data race without `mutex()`: every
 * `load_contents()` override must be run under `write_lock()` (done once,
 * by `asset_manager::load()`'s background task -- individual overrides do
 * not need to lock themselves), and every accessor that can observe a
 * still-loading asset (a subclass's own field/member getters, and `state()`
 * below) must take `read_lock()` first.
 *
 * The exception is an asset whose tables are read all the time (`atlas_asset`,
 * `tileset_asset`): its content is a `published<T>` (published.hpp), replaced
 * as a whole by every load and reload, and read without a lock from any
 * thread. Its bison fields, a mirror for tools, still need one.
 */
class asset : public bison::cloneable_dynamic<asset> {
 public:
  explicit asset(bison::dynamic&& base) : cloneable_dynamic(std::move(base)) {}

  /**
   * @brief Synchronously load/validate this asset's contents from its
   *        already-resolved, sandbox-checked path.
   *
   * Called by `asset_manager` from a background worker (dispatched via
   * `std::async`) -- never from the thread that called
   * `asset_manager::load()` -- with `write_lock()` already held for the
   * duration of the call (see this class's "Thread safety" doc comment).
   * Each concrete asset kind implements whatever decode/validation work is
   * appropriate for itself here (`texture_asset` decodes the image via
   * `stb_image`; a future `sound_asset`/`shader_asset`/`mesh_asset` would
   * decode its own format) -- `asset_manager` itself has no per-type
   * loading knowledge.
   *
   * @param resolved_path  Absolute, already sandbox-resolved path to load
   *                       from (see `wish::file_service::resolve_path()`).
   * @return `true` if the contents loaded/validated successfully.
   */
  virtual bool load_contents(const std::filesystem::path& resolved_path) {
    return false;
  }

  /**
   * @brief Acquire a shared (read) lock over this asset's fields and any
   *        subclass-owned C++ members, for the duration of one read.
   *
   * Hold this for every read that must observe a consistent snapshot (e.g.
   * `rebuild_shader_bindings()`'s `state`/`param_count()`/
   * `texture_count()` sequence) -- see this class's "Thread safety" doc
   * comment.
   */
  std::shared_lock<std::shared_mutex> read_lock() const {
    return std::shared_lock<std::shared_mutex>{mutex_};
  }

  /**
   * @brief Acquire an exclusive (write) lock, held by `asset_manager::load()`'s
   *        background task for the entire `load_contents()` call (including
   *        the field writes concrete overrides make) -- see this class's
   *        "Thread safety" doc comment.
   */
  std::unique_lock<std::shared_mutex> write_lock() const {
    return std::unique_lock<std::shared_mutex>{mutex_};
  }

  /**
   * @brief How often the contents have been read: 0 before the first load,
   *        then one more after every load and reload (spec/66 AST-3).
   *
   * Whoever caches something derived from an asset compares this to know when
   * to make it again.
   */
  uint64_t content_generation() const {
    return content_generation_.load(std::memory_order_acquire);
  }

  /// @brief Count a load. Called after `load_contents()`, under `write_lock()`.
  void mark_content_changed() {
    content_generation_.fetch_add(1, std::memory_order_acq_rel);
  }

  /// @brief Read the `"state"` field under `read_lock()` -- see this
  ///        class's "Thread safety" doc comment. Prefer this over reading
  ///        `"state"_key` directly whenever the asset may still be loading.
  bison::key_t state() const {
    auto lk = read_lock();
    return get_as<bison::key_t>(bison::key_t{"state"}, bison::key_t{0U});
  }

 private:
  mutable std::shared_mutex mutex_;
  std::atomic<uint64_t> content_generation_{0};
};

/// @brief Convenience alias, mirroring `file_service_ptr`/`style_service_ptr`.
using asset_ptr = std::shared_ptr<asset>;

/**
 * @brief Register `asset` as `"Asset"` in the `"genie"` bison namespace.
 *
 * Safe to call more than once: `bison::dynamic::addClass` returns `false`
 * on a duplicate registration instead of throwing.
 */
void register_asset();

} // namespace bdg::genie
