// MIT License © 2026 Binary Dice Games
/**
 * @file script_debug_service.hpp
 * @brief genie::script_debug_service -- the process-level script debugger
 *        endpoint: owns the DAP transport, answers session-independent
 *        requests, maps DAP threads to sessions and asset paths to files
 *        (spec/58_script_debugger/DESIGN.md sections 3.2, 4.1 and 4.4).
 *
 * Built only with `GENIE_ENABLE_SCRIPT_DEBUGGER`.
 */
#pragma once

#include "src/script_debug/dap_transport.hpp"
#include "src/script_debug/script_paths.hpp"
#include "src/scripting/script_debugger.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>

namespace bdg::genie {

class script_vm;

/**
 * @brief The script debugger's DAP endpoint (a process singleton).
 *
 * Sessions with scripts register their runtime (script_manager does it);
 * each is one DAP thread. A client attaching gets one script_debugger per
 * session, bound to the session's VM on the VM thread (on_vm_ready()).
 * Breakpoints and exception filters are kept here and sent to every
 * session, including ones registered later.
 */
class script_debug_service {
 public:
  using json = nlohmann::json;

  static script_debug_service& instance();

  /// @brief Listen for a DAP client. @return false (logged) on failure.
  bool listen(const std::string& bind_address, int port);
  /// @brief Disconnect the client (resuming every session) and stop listening.
  void stop();
  /**
   * @brief Resume every session and drop the client, but keep listening.
   *        Safe from the idle hook (the app quitting while paused).
   */
  void disconnect_client();
  bool listening() const {
    return transport_.listening();
  }
  int port() const {
    return transport_.port();
  }

  /**
   * @brief `{listening, port, attached, sessions: [{thread_id, name,
   *        paused, file, line, reason}]}`.
   */
  json status();

  /// @brief True while any session is paused in the debugger (MCP fails
  ///        fast then, DESIGN 4.7).
  bool any_paused();

  /// @brief Block the first script of every session until a client sent
  ///        `configurationDone` (`--script_debug_wait`).
  void set_wait_for_client(bool wait) {
    wait_for_client_ = wait;
  }
  /// @brief Pumps platform events while a session is paused or waiting.
  void set_idle_hook(std::function<void()> hook);
  /// @brief Ends the application (`terminate`, `terminateDebuggee`).
  void set_quit_hook(std::function<void()> hook);

  // ── Sessions (VM thread unless noted) ─────────────────────────────────

  /// @brief Session description handed over at registration.
  struct session_info {
    std::string name;
    std::shared_ptr<project_script_paths> paths;
    /// Describes the engine call running a script (synthetic frame).
    std::function<std::string()> entry_label;
  };
  /// @brief Register a scripted session (any thread); returns its DAP thread id.
  int register_session(session_info info);
  /// @brief Forget a session (any thread, not while it is paused).
  void unregister_session(int thread_id);
  /**
   * @brief The session's VM exists and no entry is active: bind or drop
   *        its debugger, serve queued requests, and honor
   *        `--script_debug_wait`. Call at VM creation and each script tick.
   */
  void on_vm_ready(int thread_id, const std::shared_ptr<script_vm>& vm);
  /// @brief Forward script output (`stdout`/`stderr`) to the client.
  void output(int thread_id, std::string_view category, std::string_view text);

 private:
  struct session {
    int thread_id = 0;
    session_info info;
    std::shared_ptr<script_debugger> current; ///< for the attached client
    std::shared_ptr<script_debugger> bound; ///< hooked into the VM
  };

  script_debug_service();
  void on_message(json message);
  void on_connection(bool connected);
  void handle_service_request(const json& request);
  void send(json message);
  json response(const json& request, bool success, json body = json::object(),
                const std::string& message = {});
  std::shared_ptr<script_debugger> make_debugger(session& s);
  std::shared_ptr<script_debugger> route(const json& request);
  void detach_all();
  json capabilities() const;

  dap_transport transport_;
  std::mutex mutex_;
  std::condition_variable configured_cv_;
  std::map<int, session> sessions_;
  int next_thread_id_ = 1;
  int next_breakpoint_id_ = 1;
  bool attached_ = false; ///< A client sent attach/launch.
  bool configured_ = false; ///< configurationDone received.
  bool stop_on_entry_ = false;
  bool launched_ = false; ///< `launch` (terminate quits genie).
  std::filesystem::path client_root_;
  std::map<std::string, json> breakpoint_requests_; ///< by source key
  json exception_request_;
  std::atomic<bool> wait_for_client_{false};
  std::function<void()> idle_;
  std::function<void()> quit_;
  std::atomic<int> internal_seq_{-1};
};

} // namespace bdg::genie
