// MIT License © 2026 Binary Dice Games
/**
 * @file genie_server.hpp
 * @brief genie::server -- genie's engine server, built on wish::server.
 */
#pragma once

#include "src/source_tree/source_tree.hpp"
#include "src/extensions/extension.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/mcp/mcp_service.hpp"
#endif // GENIE_PLAYER_ONLY
#include "src/server/genie_context.hpp"
#include "src/server/project.hpp"

#include <server/server.hpp>

#include "src/bison/bison_sync.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace bdg::genie {

class deferred_capable_renderer;

/// @brief The render rate cap `set_max_fps()` gets for `render.fps` = @p fps:
///        0 (and below) means uncapped, which wish expresses as a rate too
///        high to hold any frame back (it raises values below 1 to 1).
constexpr int effective_fps_cap(int fps) {
  return fps <= 0 ? 1000000 : fps;
}

/**
 * @brief Hosts genie sessions behind a bison RMI transport, on top of
 *        `wish::server`.
 *
 * The server half of every genie application
 * (spec/01_core_architecture/DESIGN.md's "Architectural decisions" section): it
 * owns the renderer, the per-session `genie::context` (scene graph plus one
 * manager per gameplay subsystem) and every registered genie class. Application
 * logic lives in a `genie::client` connected over any bison transport -- the
 * `genie` app uses an in-process `memory_server_transport`, the same layout
 * wish's own single-binary apps use (`examples/common/example_app.cpp`).
 *
 * On top of `wish::server` this adds:
 *  - genie class registration (`register_engine_classes()`) in `start()`;
 *  - a `genie::context` per session, with its managers attached in
 *    `on_session_created()`;
 *  - `on_create_object()` special-casing of the manager classes
 *    (`"__GenieSceneManager"`, ...), so a client instantiating one gets the
 *    session's existing instance;
 *  - an editor event pump thread (see `pump_editor_events()`).
 *
 * ## Usage
 *
 * ```cpp
 * bison::rmi::transport::memory_server_transport transport;
 * genie::server srv{transport,
 * std::make_unique<genie::sdl3_gpu_renderer>(...)}; srv.start(); my_game_client
 * client{transport.connect()}; client.run(); // blocks in on_session()
 * srv.stop();
 * ```
 *
 * A subclass overriding `on_session_created()` must call
 * `genie::server::on_session_created(s)` first to keep the manager
 * attachment.
 *
 * @note Call `stop()` before destroying the server (same rule as
 *       `wish::server`).
 */
class server : public wish::server {
 public:
  using wish::server::server;

  ~server();

  /// @brief Directory of source assets (`assets/`) the editor rewrites and
  ///        rebakes when a baked asset is edited (see
  ///        `asset_manager::set_source_dir()`). Call before sessions start.
  void set_assets_dir(source_tree sources, std::filesystem::path processor = {}) {
    assets_ = std::move(sources);
    processor_path_ = std::move(processor);
  }

  /**
   * @brief Run every session directly on @p p's files: each session's
   *        `resource_dir` becomes `p.resources_dir` (kept on disk, never
   *        deleted with the session; `wish::context::
   *        adopt_persistent_resource_dir()`), so nothing is uploaded, and
   *        `p.assets_dir` becomes the source directory editor edits write
   *        back to (`set_assets_dir()`). Call before `start()`.
   *        spec/26_genie_app_and_demos/DESIGN.md section 3.4.
   * @param processor  `genie_asset_processor` for the editor's Rebuild.
   */
  void set_project(project p, std::filesystem::path processor = {});

  /// @brief What a script's `genie.app.quit()` runs (e.g. close the
  ///        renderer's window). Call before `start()`. Without one, quit
  ///        requests are logged and ignored.
  void set_quit_handler(std::function<void()> handler) { quit_handler_ = std::move(handler); }

  /// @brief What a script's `genie.open_url()` runs: opens a web address in
  ///        the player's browser and returns whether it could. Call before
  ///        `start()`. Without one, the calls are logged and ignored.
  void set_url_handler(std::function<bool(const std::string& url)> handler) { url_handler_ = std::move(handler); }

  /// @brief @p poll returns true once per attempt to close the window; it is
  ///        polled by `pump_editor_events()`, which asks each session's editor
  ///        (`context::on_close_requested`) and quits at once if none has one.
  ///        Call before `start()`.
  void set_close_request_poll(std::function<bool()> poll) { close_poll_ = std::move(poll); }

  /**
   * @brief Allow Perfetto captures, written into @p dir
   *        (spec/38_performance_panel/DESIGN.md section 5.5). Call before
   *        `start()`; without it `start_capture` is an error.
   */
  void enable_trace_capture(std::filesystem::path dir);

  /// @brief The window sessions take screenshots of: the renderer this server
  ///        was given, when it can capture frames (MCP `get_screenshot`).
  ///        Not owned. Call before `start()`.
  void set_frame_source(deferred_capable_renderer* source) { frame_source_ = source; }

  /// @brief Tell extensions the editor workspace runs here
  ///        (`extension_app_info::editor`), and start sessions in edit mode
  ///        (nothing simulates until Play). Call before `start()`.
  void set_editor_mode(bool editor) { editor_mode_ = editor; }

  /// @brief Whether the editor runs the project's stale imports once it is
  ///        open (`asset_manager::set_import_on_open()`). Call before `start()`.
  void set_import_on_open(bool on) { import_on_open_ = on; }

  /// @brief The project set by `set_project()`, if any.
  const std::optional<genie::project>& current_project() const { return project_; }

  /**
   * @brief Register every genie class, start the editor event pump, then
   *        delegate to `wish::server::start()`.
   *
   * Hides (rather than overrides -- it isn't virtual) `wish::server::start()`.
   * @throws std::runtime_error under the same conditions as
   *         `wish::server::start()`; the event pump is stopped again first.
   */
  void start(
      bison::rmi::auth_module_ptr auth_module = nullptr,
      bison::dynamic listen_params = bison::dynamic{});

  /**
   * @brief Stop the editor event pump, then `wish::server::stop()`.
   *
   * Hides `wish::server::stop()`. Safe to call more than once.
   */
  void stop();

  /**
   * @brief Deliver every session's pending `editor_manager` events
   *        (`"on_editor_scene_changed"`/`"on_editor_select_object"`).
   *
   * `editor_manager` only *enqueues* events; a widget's own `on_event()`
   * normally dispatches them right after. A change made outside any editor
   * widget event -- e.g. `Viewport` click-to-select, which runs on the render
   * thread -- has no such follow-up, so the server calls this every
   * `kEditorPumpInterval` from its own thread. Each session's write lock is
   * held only long enough to read its `event_manager`; `dispatch()` runs
   * after it is released, since subscribers (e.g.
   * `hierarchy_window::refresh_from_scene()`) take that lock themselves.
   *
   * Safe to call from any thread that holds no session lock.
   */
  void pump_editor_events();

  /**
   * @brief Turn the automatic editor event pump thread on (the default) or
   *        off. Must be called before `start()`.
   *
   * With it off, editor events are only delivered when something calls
   * `pump_editor_events()` -- for tests that need to observe an event as
   * not-yet-delivered, or that read session state without its lock.
   */
  void set_editor_event_pump(bool enabled) {
    pump_enabled_ = enabled;
  }

#ifndef GENIE_PLAYER_ONLY
  /**
   * @brief Start the MCP server (spec/22_mcp_server/DESIGN.md) on its own
   *        localhost HTTP port; AI agents then inspect and edit the editor
   *        session that has the editor UI attached (else the first session).
   *
   * Call after `start()`. @throws std::runtime_error if it cannot bind.
   */
  void start_mcp(mcp::mcp_config config);

  /// @brief The running MCP server, or null if `start_mcp()` was not called.
  mcp::mcp_service* mcp() const {
    return mcp_.get();
  }

#endif // GENIE_PLAYER_ONLY
  /**
   * @brief Mark every session dirty so the render loop draws a few more
   *        frames even though no RMI call changed anything.
   *
   * For callers that queue work for the render thread outside RMI dispatch
   * (e.g. the app's `--screenshot` capture, which talks to the renderer's
   * automation backend directly) and need an otherwise idle loop to run a
   * frame. Safe to call from any thread holding no session lock.
   */
  void request_render();

  /// @brief How often the event pump thread calls `pump_editor_events()`.
  static constexpr std::chrono::milliseconds kEditorPumpInterval{16};

  /// @brief Minimum time between `"on_editor_log"` events, so a burst of
  ///        log output costs the Log panel one rebuild per interval.
  static constexpr std::chrono::milliseconds kLogRefreshInterval{100};

  /// @brief Minimum time between `"on_editor_perf"` events.
  static constexpr std::chrono::milliseconds kPerfRefreshInterval{250};

 protected:
  /**
   * @brief Returns the session's manager instance for genie's manager
   *        classes (`genie::context::find_manager()`); falls back to
   *        `wish::server::on_create_object()` for every other class.
   */
  bison::dynamic_ptr on_create_object(
      bison::rmi::context& ctx,
      bison::key_t ns,
      bison::key_t klass) override;

  /// Attaches the session's managers (`genie::context::attach_managers()`).
  void on_session_created(wish::context& s) override;

  /// Releases the session's performance collection reference.
  void on_session_destroyed(wish::context& s) override;

 private:
  source_tree assets_;
  std::filesystem::path processor_path_;
  bool import_on_open_ = false;
  std::optional<genie::project> project_;
  std::function<void()> quit_handler_;
  std::function<bool(const std::string& url)> url_handler_;
  std::function<bool()> close_poll_;
  deferred_capable_renderer* frame_source_{nullptr};
  std::string start_trace_capture(const std::string& label);
  std::string stop_trace_capture();
  std::filesystem::path trace_dir_;
  std::filesystem::path capture_path_;
  std::mutex capture_mtx_;

  // Factory hook: construct genie::context instead of wish::context.
  std::unique_ptr<bison::rmi::context> on_create_context(
      bison::key_t session_id) override;

  void stop_event_pump();

  /// Extensions' on_app_init / on_app_close (spec/41).
  void init_extensions();
  void close_extensions();
  /// Extensions whose on_app_init succeeded and are not yet closed.
  std::vector<std::shared_ptr<extension>> open_extensions_;
  bool editor_mode_{false};

#ifndef GENIE_PLAYER_ONLY
  /// The session MCP tools operate on (see `start_mcp()`); null if none.
  wish::sync_context_ptr mcp_session();

  std::unique_ptr<mcp::mcp_service> mcp_;

#endif // GENIE_PLAYER_ONLY
  std::thread pump_thread_;
  std::mutex pump_mtx_;
  std::condition_variable pump_cv_;
  bool pump_stop_{false};
  bool pump_enabled_{true};
  /// Pump-thread only: last log sequence announced to the Log panels.
  std::uint64_t last_log_seq_sent_{0};
  std::chrono::steady_clock::time_point last_log_event_{};
  std::uint64_t last_perf_seq_sent_ = 0;
  std::chrono::steady_clock::time_point last_perf_event_{};
};

} // namespace bdg::genie
