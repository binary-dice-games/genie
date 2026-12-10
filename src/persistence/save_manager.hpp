// MIT License © 2026 Binary Dice Games
/**
 * @file save_manager.hpp
 * @brief genie::save_manager -- per-session saving and loading of game
 *        progress, registered as "__GenieSaveManager"
 *        (spec/43_persistence/DESIGN.md).
 */
#pragma once

#include "src/events/event_manager.hpp"
#include "src/loading/scene_loader.hpp"
#include "src/persistence/save_participant.hpp"
#include "src/server/scene_manager.hpp"

#include "src/bison/bison_object.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace bdg::genie {

class save_manager;
using save_manager_ptr = std::shared_ptr<save_manager>;

/// @brief Parameters of save_manager::save() (DESIGN section 6.1).
struct save_request {
  std::string slot;
  /// Ids of subtree roots in the active scene.
  std::vector<std::uint32_t> objects;
  bool scene = false; ///< save the whole active scene
  bool globals = true; ///< save the global tree
  bison::dynamic_ptr meta{nullptr}; ///< game-defined metadata (may be null)
};

/// @brief Parameters of save_manager::load() (DESIGN section 6.1).
struct load_request {
  std::string slot;
  std::string loading_scene; ///< loaded scene shown while a level loads
  bool reload_scene = false; ///< reload the level file even if it is active
  std::vector<std::string> preload; ///< extra asset paths
};

/// @brief Where a request is (DESIGN section 6.1, `status`).
enum class save_state {
  queued,
  capturing,
  writing,
  reading,
  loading,
  committing,
  done,
  failed,
  cancelled
};

/// @brief Name of @p state as reported by `status`.
const char* to_string(save_state state);

/// @brief A snapshot of one request.
struct save_status {
  save_state state = save_state::queued;
  float progress = 0.0f;
  std::string slot;
  std::string error;
  bool load = false; ///< a load (true) or a save (false)
  std::vector<std::string> failed_assets;
};

/**
 * @brief Calls into the session's scripts and per-object runtime state,
 *        installed by `genie::context` (all run on the render thread).
 */
struct save_hooks {
  /// Before a capture, with the ids of every object being saved:
  /// `on_save` callbacks and `genie.Saved` write-back.
  std::function<void(const std::vector<std::uint32_t>&)> before_capture;
  /// Before a restore detaches live objects: release their scripts and
  /// manager state, as destroying them would.
  std::function<void(const std::vector<std::uint32_t>&)> release_objects;
  /// After a commit attached restored objects (`on_restore` after their
  /// `on_start`).
  std::function<void(const std::vector<std::uint32_t>&)> restored_objects;
  /// The global tree was replaced: release its scripts.
  std::function<void()> globals_replaced;
  /// Whether this session may save and load (false on a non-host network
  /// peer); unset means always.
  std::function<bool()> may_save;
};

/**
 * @brief Saves and restores subtrees of the scene hierarchy and the global
 *        tree, without stalling frames.
 *
 * Captures (deep copies of live objects) and commits happen in pump(), on
 * the render thread with the session lock held, at the frame boundary
 * before scene switches. Serialization and file writes run on one I/O
 * worker; reads, asset preload and finalizing run as `scene_loader`
 * restore jobs. Every public method is thread safe.
 */
class save_manager : public bison::dynamic {
 public:
  /// @brief Create the session's manager.
  static save_manager_ptr instantiate(
      scene_manager_ptr scenes,
      scene_loader_ptr loader,
      event_manager_ptr events,
      std::filesystem::path resource_dir);

  save_manager(
      bison::dynamic&& base,
      scene_manager_ptr scenes,
      scene_loader_ptr loader,
      event_manager_ptr events,
      std::filesystem::path resource_dir);

  /// @brief Cancels requests and joins the I/O worker. A write in progress
  ///        finishes its temporary file; the slot file is never left broken.
  ~save_manager() override;

  // ── configuration ──────────────────────────────────────────────────────

  /// @brief Directory slot files live in (DESIGN section 5.2).
  void set_directory(std::filesystem::path dir);
  std::filesystem::path directory() const;
  /// @brief Project whose `.gitignore` gets a `.genie/` entry before the
  ///        first save is written (editor play mode); empty: none.
  void set_ignore_root(std::filesystem::path project_root);
  /// @brief Delete every slot (and backup) in the save directory; returns
  ///        how many slots were removed. The editor's "Clear Save Data".
  int clear_all();
  /// @brief Wait until queued file writes have finished (editor Stop).
  void flush_writes();

  /// @brief Scene file seeding the global tree; empty: an empty tree.
  void set_global_seed(std::string path);

  void set_hooks(save_hooks hooks);

  /// @brief Add data of a manager or extension to every save (section 6.5).
  void add_participant(
      bison::key_t name,
      std::weak_ptr<save_participant> participant);

  // ── requests ───────────────────────────────────────────────────────────

  /**
   * @brief Queue a save; captured at the next pump(), written on a worker.
   * @return The request id.
   * @throws std::runtime_error for a bad slot name, an object that is not in
   *         the active scene, nested roots, or nothing to save.
   */
  uint32_t save(const save_request& request);

  /**
   * @brief Queue a load. A missing or corrupt file fails the request
   *        (`game_load_failed`); it does not throw. Cancels an unfinished load.
   * @throws std::runtime_error for a bad slot name.
   */
  uint32_t load(const load_request& request);

  /// @brief Cancel @p request; no-op if unknown or finished. A save already
  ///        captured still finishes writing.
  void cancel(uint32_t request);

  /// @brief Cancel every request (editor Stop).
  void cancel_all();

  /// @throws std::runtime_error for an unknown request.
  save_status status(uint32_t request) const;

  /// @brief Whether any request is unfinished.
  bool busy() const;

  // ── slots (synchronous, small files) ─────────────────────────────────

  /// @brief One SaveInfo per slot plus `"slot"`, `"size"` (and `"error"` for
  ///        an unreadable file), newest first.
  std::vector<bison::dynamic_ptr> list() const;

  /// @throws std::runtime_error if the slot does not exist or is unreadable.
  bison::dynamic_ptr info(const std::string& slot) const;

  bool exists(const std::string& slot) const;

  /// @brief Delete a slot and its backup; no-op if absent.
  void remove(const std::string& slot);

  // ── the global tree ──────────────────────────────────────────────────

  /// @brief Re-seed the global tree at the next pump() (new game).
  void reset_globals();

  /// @brief Re-seed the global tree now (session start, editor Play/Stop).
  void reset_globals_now();

  // ── stash (DESIGN section 7) ─────────────────────────────────────────

  /// @brief Copy subtrees of the active scene into the global tree's
  ///        `"__stash"` layer under @p key, at the next pump().
  void stash(const std::string& key, const std::vector<std::uint32_t>& objects);

  /// @brief Restore a stash into the active scene (asynchronously, like a
  ///        load). @return The request id.
  /// @throws std::runtime_error if there is no such stash.
  uint32_t unstash(const std::string& key);

  bool has_stash(const std::string& key) const;

  /// @brief Drop one stash, or every stash when @p key is empty.
  void clear_stash(const std::string& key);

  // ── frame ────────────────────────────────────────────────────────────

  /**
   * @brief Capture queued saves and stashes, start loads, report finished
   *        requests. Render thread, session lock held, before
   *        `begin_scene_frame()`. Restore commits run in scene_loader::pump().
   * @param simulating  The simulation ran this frame: the time since the
   *        last pump() counts as play time.
   * @return True while any request is unfinished.
   */
  bool pump(bool simulating = false);

  /// @brief Seconds of play since the global tree was seeded (a participant).
  double play_time() const;

  /// @brief Advance play_time() (called with each simulated frame's dt).
  void add_play_time(double seconds);

  // ── synchronous variants for tests and tools ─────────────────────────

  /// @brief save() with every stage on the calling thread (session lock held).
  /// @throws std::runtime_error on any failure.
  void save_now(const save_request& request);

  /// @brief load() with every stage on the calling thread (session lock
  ///        held): no loading screen, no asset preload, the saved level
  ///        loaded synchronously when needed.
  /// @throws std::runtime_error on any failure; nothing changes then.
  void load_now(const load_request& request);

  struct request;

 private:
  struct io_worker;

  void capture(request& r);
  void capture_stash(request& r);
  void start_restore(request& r);
  void commit(request& r, scene_ptr loaded, const std::string& holder);
  void finish(request& r, save_state state);
  void send(const request& r, bison::key_t channel, bison::dynamic_ptr params);
  void reseed();
  scene_ptr ensure_stash_layer_scene();
  bison::dynamic_ptr make_info(const save_request& sr) const;
  /// @throws std::runtime_error when hooks say this peer may not save.
  void require_host() const;

  scene_manager_ptr scenes_;
  scene_loader_ptr loader_;
  event_manager_ptr events_;
  std::filesystem::path resource_dir_;

  mutable std::recursive_mutex mutex_;
  std::filesystem::path dir_;
  std::filesystem::path ignore_root_;
  std::string global_seed_;
  save_hooks hooks_;
  std::vector<std::pair<bison::key_t, std::weak_ptr<save_participant>>>
      participants_;
  std::deque<std::shared_ptr<request>> queue_;
  std::vector<std::shared_ptr<request>> active_; ///< writing or restoring
  std::vector<std::shared_ptr<request>> finished_; ///< kept for status()
  uint32_t next_id_ = 1;
  bool reset_pending_ = false;
  std::atomic<double> play_time_{0.0};
  std::weak_ptr<save_manager> self_;
  std::chrono::steady_clock::time_point last_pump_{};
  bool has_last_pump_ = false;
  std::unique_ptr<io_worker> io_;
};

/// @brief The manager's event channels (DESIGN section 6.2).
const channel_set& save_channels();

/// @brief Register `"__GenieSaveManager"`, `"SaveInfo"`, `"SaveGame"` and
///        `"SaveEntry"` in the "genie" namespace.
void register_save_manager();

/// @brief Default save directory of a session (DESIGN section 5.2):
///        `persistence.dir` if set, otherwise @p fallback.
std::filesystem::path default_save_directory(
    const std::filesystem::path& fallback);

} // namespace bdg::genie
