// MIT License © 2026 Binary Dice Games
/**
 * @file scene_loader.hpp
 * @brief genie::scene_loader -- per-session asynchronous scene loading,
 *        registered as "__GenieSceneLoader" (spec/35_async_loading).
 */
#pragma once

#include "src/assets/asset_manager.hpp"
#include "src/loading/asset_dependencies.hpp"
#include "src/events/event_manager.hpp"
#include "src/server/scene_manager.hpp"

#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace bdg::genie {

class deferred_capable_renderer;
class scene_loader;
using scene_loader_ptr = std::shared_ptr<scene_loader>;

/// @brief Name the project's loading screen (config "loading.scene") is loaded
///        under. Shown at startup and by `genie.scene.load()`.
inline constexpr const char* kLoadingScreenName = "__loading";

/// @brief Parameters of one scene_loader::load_async().
struct scene_load_request {
  std::string path; ///< Resource-relative scene file.
  std::string name; ///< scene_manager name to register it under.
  /// Scene shown while loading; empty keeps the current one running.
  std::string loading_scene;
  /// Switch to the scene when done. Default: true with a loading screen or
  /// when @ref name is the active scene, else false.
  std::optional<bool> activate;
  std::vector<std::string> preload; ///< Extra asset paths (script-only use).

  /**
   * @brief Restore jobs (spec/43_persistence section 4.3): run on the worker
   *        instead of reading @ref path. Returns the scene to hand to
   *        @ref commit (may be null) and appends further assets to preload.
   *        Must not touch session state. Throws to fail the job.
   */
  std::function<scene_ptr(std::vector<asset_dependency>& extra)> produce;

  /**
   * @brief Restore jobs: run on the render thread in place of registering
   *        the scene, with what @ref produce returned and the package holder
   *        to hand to `scene_manager::publish_*()` (empty: none). Throws to
   *        fail the job, which then changes nothing it has not changed.
   *        With @ref produce set, @ref activate is ignored.
   */
  std::function<void(scene_ptr loaded, const std::string& packages_holder)> commit;
};

enum class scene_load_state {
  queued,
  downloading, ///< waiting for the scene's packages (spec/36 section 4.5)
  reading,
  discovering,
  loading,
  finalizing,
  done,
  failed,
  cancelled
};

/// @brief Name of @p state as reported by `status`.
const char* to_string(scene_load_state state);

/// @brief A snapshot of one request.
struct scene_load_status {
  scene_load_state state = scene_load_state::queued;
  float progress = 0.0f;
  std::string name;
  std::string path;
  std::string error;
  std::vector<std::string> failed_assets;
};

/**
 * @brief Loads scenes on a worker thread and finishes them on the render
 *        thread within a per-frame budget.
 *
 * Jobs run one at a time in request order. Every public method is thread
 * safe; pump() must be called from the render thread with the session lock
 * held. Events are described in spec/35_async_loading/DESIGN.md section 6.
 */
class scene_loader : public bison::dynamic {
 public:
  static scene_loader_ptr instantiate(
      scene_manager_ptr scenes,
      asset_manager_ptr assets,
      event_manager_ptr events,
      std::filesystem::path resource_dir);

  scene_loader(
      bison::dynamic&& base,
      scene_manager_ptr scenes,
      asset_manager_ptr assets,
      event_manager_ptr events,
      std::filesystem::path resource_dir);

  /// @brief Cancels every job and joins its threads.
  ~scene_loader() override;

  /**
   * @brief Queue a load; returns at once.
   *
   * Cancels an unfinished job of the same name.
   * @return The request id.
   * @throws std::runtime_error for an empty or escaping path, an empty name,
   *         a loading_scene that is not loaded or equals the name, or
   *         `activate=false` over the active scene.
   */
  uint32_t load_async(const scene_load_request& request);

  /// @brief Cancel @p request; no-op if it is unknown or finished.
  void cancel(uint32_t request);

  /// @brief Cancel every unfinished job loading under @p name.
  void cancel_name(const std::string& name);

  /// @brief Cancel every unfinished job.
  void cancel_all();

  /// @throws std::runtime_error for an unknown request.
  scene_load_status status(uint32_t request) const;

  /// @brief Progress (0..1) of the job being loaded now (the front of the
  ///        queue), or nullopt when nothing loads. The `loading:progress`
  ///        UI binding (spec/44_game_ui section 8.2).
  std::optional<float> current_progress() const;

  /**
   * @brief Advance the active job: start it, send events, upload textures
   *        for about @p budget_ms (at least one band), register the scene.
   * @param gpu  Renderer to upload into, or null to skip uploads.
   * @return True while any job is unfinished (keep rendering frames).
   */
  bool pump(deferred_capable_renderer* gpu, float budget_ms);

  struct job;

 private:
  void start(job& j);
  /// @brief Start the worker: acquire the scene's packages and read it.
  void begin_reading(job& j);
  /// @brief Advance a job waiting for packages; false when it failed.
  bool poll_downloads(job& j);
  void finalize(job& j, deferred_capable_renderer* gpu, float budget_ms);
  void complete(job& j);
  void end_unsuccessfully(job& j, scene_load_state state);
  void send(const job& j, bison::key_t channel, bison::dynamic_ptr params);
  void report_progress(job& j);

  scene_manager_ptr scenes_;
  asset_manager_ptr assets_;
  event_manager_ptr events_;
  std::filesystem::path resource_dir_;

  mutable std::recursive_mutex mutex_;
  std::deque<std::shared_ptr<job>> queue_;
  std::vector<std::shared_ptr<job>> finished_; ///< kept for status()
  uint32_t next_id_ = 1;
};

/// @brief The loader's event channels.
const channel_set& scene_load_channels();

/// @brief Register `"__GenieSceneLoader"` in the "genie" namespace.
void register_scene_loader();

} // namespace bdg::genie
