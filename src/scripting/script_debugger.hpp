// MIT License © 2026 Binary Dice Games
/**
 * @file script_debugger.hpp
 * @brief genie::script_debugger -- breakpoints, stepping and inspection of
 *        one session's script VM, driven by Debug Adapter Protocol messages
 *        (spec/58_script_debugger/DESIGN.md sections 3.3 and 4).
 *
 * Built only with `GENIE_ENABLE_SCRIPT_DEBUGGER`. Like script_vm.hpp, this
 * header exposes no PocketPy type beyond the opaque `py_Frame`.
 */
#pragma once

#include "src/scripting/script_vm.hpp"

#include <nlohmann/json.hpp>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace bdg::genie {

/**
 * @brief Maps the asset paths scripts are compiled under to what a DAP
 *        client sees (DESIGN 4.4). The default (identity_script_paths) uses
 *        asset paths as client paths.
 */
class script_debug_paths {
 public:
  virtual ~script_debug_paths() = default;
  /// @brief DAP `Source` object for @p asset_path (a `path`, or a
  ///        `sourceReference` when the source has no file).
  virtual nlohmann::json to_source(const std::string& asset_path) = 0;
  /// @brief Asset path for a client `Source`, or `nullopt` if it is not a
  ///        script of this project.
  virtual std::optional<std::string> to_asset(const nlohmann::json& source) = 0;
  /// @brief Text of a source handed out as a `sourceReference`.
  virtual std::optional<std::string> source_text(int reference) = 0;
};

/// @brief script_debug_paths that uses asset paths as client paths.
class identity_script_paths : public script_debug_paths {
 public:
  nlohmann::json to_source(const std::string& asset_path) override;
  std::optional<std::string> to_asset(const nlohmann::json& source) override;
  std::optional<std::string> source_text(int) override {
    return std::nullopt;
  }
};

/// @brief Settings of a script_debugger (`script_debug.*` config keys).
struct script_debugger_options {
  int thread_id = 1; ///< DAP thread id of this VM's session.
  int eval_ms = 100; ///< Watchdog for each evaluation while paused.
  std::size_t max_value_chars = 256; ///< `repr` truncation.
  int idle_wait_ms = 16; ///< Pause-loop wait between idle hook calls.
  std::size_t max_children = 300; ///< Children listed per variable.
};

/**
 * @brief The debug engine of one script VM.
 *
 * Construction installs it as the VM's debug hook; destruction removes it
 * (both outside any VM entry, on the VM's thread). post() may be called
 * from any thread: what needs no VM (breakpoints, exception filters,
 * `pause`) is applied at once, the rest is queued for the VM's thread --
 * drained by drain() while running, or served by the pause loop while
 * stopped. Messages (responses and events) leave through the sender, on
 * the thread that produced them.
 *
 * While stopped, the VM's thread runs the pause loop inside the trace
 * function: it waits for requests, calls the idle hook between waits, and
 * returns on `continue`/`next`/`stepIn`/`stepOut` or detach(). Limits are
 * suspended for the duration (script_vm::suspend_limits()).
 */
class script_debugger : public script_vm::debug_hook {
 public:
  using json = nlohmann::json;
  /// @brief Delivers one outgoing DAP message (no `seq`; the transport adds it).
  using sender = std::function<void(json message)>;
  /// @brief Called between waits while paused (pump platform events).
  using idle_hook = std::function<void()>;
  /// @brief Describes the engine call running the script (synthetic
  ///        bottom frame, DESIGN 4.3); empty for none.
  using entry_label = std::function<std::string()>;

  using options = script_debugger_options;

  /// @param vm The VM to debug, or null to bind() it later (requests that
  ///           need it wait in the queue until then).
  script_debugger(std::shared_ptr<script_vm> vm, sender send, options opts = {});
  ~script_debugger() override;
  script_debugger(const script_debugger&) = delete;
  script_debugger& operator=(const script_debugger&) = delete;

  /// @brief Hook into @p vm (VM thread, outside any entry). Once only.
  void bind(std::shared_ptr<script_vm> vm);
  bool bound() const {
    return vm_ != nullptr;
  }

  void set_paths(std::shared_ptr<script_debug_paths> paths);
  void set_idle_hook(idle_hook hook);
  void set_entry_label(entry_label label);

  /**
   * @brief Handle a DAP request (any thread). Supported: `setBreakpoints`,
   *        `setExceptionBreakpoints`, `pause`, `continue`, `next`, `stepIn`,
   *        `stepOut`, `stackTrace`, `scopes`, `variables`, `evaluate`,
   *        `source`, `exceptionInfo`, `disconnect`. Others get an error
   *        response. A breakpoint may carry its `id` (assigned by the
   *        caller); otherwise one is allocated.
   */
  void post(json request);

  /// @brief Serve queued requests while running. VM thread, outside any
  ///        VM entry (start of the script tick).
  void drain();

  /// @brief Stop at the next script line run (`stopOnEntry`, reason `entry`).
  void stop_on_next_line(std::string reason = "entry");

  /**
   * @brief Forget every breakpoint and step, and resume if paused. Any
   *        thread; the pause loop returns within one idle wait.
   */
  void detach();

  /// @brief True while the VM's thread is in the pause loop.
  bool paused() const {
    return paused_.load();
  }
  /// @brief Where the last stop happened (asset path, line, reason).
  struct stop_info {
    std::string file;
    int line = 0;
    std::string reason;
  };
  stop_info last_stop() const;

  /// @brief Send an `output` event (`stdout`, `stderr`, `console`).
  void output(std::string_view category, std::string_view text);

  // script_vm::debug_hook
  void on_trace(py_Frame* frame, int event) override;

 private:
  struct breakpoint {
    int id = 0;
    int line = 0;
    std::string condition;
    std::string hit_condition;
    std::string log_message;
    int hits = 0;
  };
  struct frame_entry {
    py_Frame* frame = nullptr;
    int line = -1;
  };
  /// One frame of the stopped call stack (DAP frame id = index + 1).
  struct stack_frame {
    py_Frame* frame = nullptr; ///< nullptr: unwound or synthetic.
    std::string name;
    std::string file;
    int line = 0;
    bool label = false; ///< Synthetic engine-entry frame.
  };
  /// A DAP variablesReference (id = index + 1) over a Python value kept
  /// alive in the debugger's register list.
  struct var_node {
    int value_index = -1;
    bool globals = false; ///< A module namespace: hide modules/functions.
  };
  enum class step_mode { none, in, over, out };

  json response(const json& request, bool success, json body = json::object(),
                const std::string& message = {});
  void send(json message);
  bool handle_now(const json& request);
  void handle_queued(const json& request, bool stopped);
  json set_breakpoints(const json& request);

  // VM thread only.
  void sync_breakpoints();
  void resync_frames(py_Frame* top);
  bool check_breakpoint(py_Frame* frame, const std::string& file, int line,
                        std::vector<int>& hit_ids);
  void stop(py_Frame* frame, const std::string& reason, json extra = json::object());
  void pause_loop();
  void clear_stop_state();

  // Python helpers (inside an entry, interpreter state saved).
  bool ensure_helpers();
  bool eval_in(py_Frame* frame, const std::string& expr, bool allow_exec,
               std::string& error);
  json describe(int value_index, const std::string& name, bool globals_child);
  int keep(void* value); ///< py_Ref -> index in the register list.
  json variables_of(const var_node& node);
  int new_var(int value_index, bool globals);
  std::string format_log(py_Frame* frame, const std::string& message);
  bool truthy_in(py_Frame* frame, const std::string& expr, std::string& error);

  std::shared_ptr<script_vm> vm_;
  sender send_;
  options opts_;
  std::shared_ptr<script_debug_paths> paths_;
  idle_hook idle_;
  entry_label entry_label_;

  // Shared with other threads.
  mutable std::mutex mutex_;
  std::condition_variable cv_;
  std::deque<json> queue_;
  std::map<std::string, std::vector<breakpoint>> pending_breakpoints_;
  std::atomic<std::uint64_t> breakpoint_generation_{0};
  std::atomic<bool> break_raised_{false};
  std::atomic<bool> break_uncaught_{true};
  std::atomic<bool> pause_requested_{false};
  std::string pause_reason_ = "pause"; ///< Guarded by mutex_.
  std::atomic<bool> detach_requested_{false};
  std::atomic<bool> paused_{false};
  stop_info last_stop_; ///< Guarded by mutex_.
  int next_breakpoint_id_ = 1; ///< Guarded by mutex_.

  // VM thread only.
  std::map<std::string, std::vector<breakpoint>> breakpoints_;
  std::uint64_t seen_generation_ = ~0ull;
  const char* cached_file_ = nullptr;
  std::vector<breakpoint>* cached_breakpoints_ = nullptr;
  std::vector<frame_entry> frames_;
  step_mode step_ = step_mode::none;
  std::size_t step_depth_ = 0;
  const void* last_raised_ = nullptr;
  const void* last_uncaught_ = nullptr;
  bool evaluating_ = false;
  bool resume_ = false;
  std::vector<stack_frame> stack_;
  std::vector<var_node> vars_;
  json exception_info_;
  bool helpers_ready_ = false;
};

} // namespace bdg::genie
