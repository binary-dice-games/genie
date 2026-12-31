// MIT License © 2026 Binary Dice Games
/**
 * @file script_vm.hpp
 * @brief genie::script_vm -- one sandboxed PocketPy interpreter per session
 *        (spec/23_scripting/DESIGN.md sections 3.3, 5 and 10).
 *
 * This header exposes no PocketPy types: only script_vm.cpp and the
 * `*_pocketpy.cpp` sources include `pocketpy.h`.
 */
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#if GENIE_ENABLE_SCRIPT_DEBUGGER
struct py_Frame; // PocketPy's opaque frame type (pocketpy.h)
#endif

namespace bdg::genie {

/// @brief Resource limits for one VM (DESIGN 5.5). Read from
///        `genie::config` (`scripting.*`) by from_config().
struct script_limits {
  int callback_ms = 20; ///< CPU budget per VM entry.
  int frame_ms = 50; ///< Budget per frame for the whole VM.
  int load_ms = 1000; ///< Budget to load one script and what it imports.
  /// How many times over a CPU budget a script may run before it is stopped.
  /// `genie.time.left` still counts down the plain budget. Above 1 in the
  /// browser: scripts run slower there, on machines the author never sees, and
  /// a stopped script never comes back.
#ifdef __EMSCRIPTEN__
  int overrun = 10;
#else
  int overrun = 1;
#endif
  std::int64_t heap_bytes = 64ll << 20; ///< Soft heap cap.
  int max_coroutines = 64; ///< Live coroutines per instance.
  int max_subscriptions = 64; ///< Event subscriptions per instance.
  std::size_t max_source_bytes = 1u << 20; ///< Largest accepted script source.
  std::size_t storage_bytes = 1u << 20; ///< Largest genie.storage save.

  /// @brief Limits from `scripting.callback_ms`, `scripting.frame_ms`,
  ///        `scripting.load_ms`, `scripting.overrun`,
  ///        `scripting.heap_mb`, ... falling back to the defaults above.
  static script_limits from_config();
};

/// @brief Error raised for VM-level failures (no free VM slot, ...).
class script_error : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

/// @brief Outcome of one VM entry: success, or a formatted Python error.
struct script_result {
  bool ok = true;
  bool timed_out = false; ///< The CPU budget was exceeded.
  std::string error; ///< Traceback text when `!ok`.

  explicit operator bool() const {
    return ok;
  }
};

/**
 * @brief A sandboxed PocketPy VM (DESIGN 5).
 *
 * Creating one scrubs the VM to the module/built-in allowlists, installs the
 * script-asset-only import hook and the watchdog trace hook, and sets the
 * heap cap. PocketPy's current VM is process-global, so every operation
 * goes through an `entry`, which takes a process-wide recursive lock and
 * switches to this VM. In genie that is always the render thread
 * (DESIGN 10); the lock makes other callers (tests, the asset toolchain)
 * safe too.
 */
class script_vm {
 public:
  /// @brief Resolves a dotted module path (`enemies.common`) to its source,
  ///        or `nullopt` if no such script asset exists (DESIGN 5.3). A
  ///        package `pkg` is probed as `pkg.__init__`; return an empty string
  ///        to make `pkg` an (empty) package.
  using import_resolver =
      std::function<std::optional<std::string>(const std::string& dotted_path)>;
  /// @brief Receives each line a script prints (without the newline).
  using print_sink = std::function<void(std::string_view line)>;

  /**
   * @brief Create and sandbox a new VM.
   * @throws script_error if all 15 usable VM slots are taken (DESIGN 10).
   */
  static std::shared_ptr<script_vm> create(
      const script_limits& limits = {},
      import_resolver resolver = {});

  /// @brief The VM whose Python code runs now, or null outside of one. Only
  ///        inside an `entry` (engine functions called by a script).
  static script_vm* current();

  ~script_vm();
  script_vm(const script_vm&) = delete;
  script_vm& operator=(const script_vm&) = delete;

  /// @brief PocketPy VM index (1-15).
  int index() const {
    return index_;
  }
  const script_limits& limits() const {
    return limits_;
  }

  /// @brief The time limit of an outermost VM entry.
  enum class budget {
    callback, ///< `callback_ms`, within what is left of `frame_ms`.
    /// `load_ms`, not taken from the frame's: compiling a script and its
    /// imports. Cut short it would leave modules half filled for every
    /// script that imports them.
    load,
  };

  void set_print_sink(print_sink sink);

  /**
   * @brief Execute @p source in module @p module (created on first use).
   * @param filename Shown in tracebacks.
   * @param b         Which time limit applies.
   */
  script_result exec(
      std::string_view source,
      std::string_view filename,
      std::string_view module = "__main__",
      budget b = budget::callback);

  /**
   * @brief Execute @p source as the whole new content of @p module (created
   *        on first use), within the load budget.
   *
   * The module stays the same object: scripts that imported it see the new
   * content. What it held before is gone, or is put back when the source
   * fails to compile or run. A new module that fails does not exist
   * afterwards.
   */
  script_result reload(
      std::string_view source,
      std::string_view filename,
      std::string_view module);

  /// @brief Whether @p module is loaded. An import that failed leaves none.
  bool has_module(std::string_view module);

  /**
   * @brief Evaluate @p expr in @p module and return `str()` of the result
   *        in @p out. Mostly a test helper.
   */
  script_result eval_str(
      std::string_view expr,
      std::string& out,
      std::string_view module = "__main__");

  /**
   * @brief Compile @p source without running it (syntax check, used by the
   *        `"script"` asset toolchain).
   */
  script_result compile_check(
      std::string_view source,
      std::string_view filename);

  /// @brief Bytes currently allocated by this VM.
  std::int64_t heap_bytes() const;
  /// @brief heap_bytes() plus the allocator's block headers.
  std::int64_t heap_footprint() const;
  /// @brief True once the heap cap was exceeded (sticky until
  /// reset_heap_flag()).
  bool heap_cap_hit() const;
  /// @brief Collect garbage and re-arm the heap cap after a breach.
  void reset_heap_flag();
  /// @brief Run a whole garbage collection at once; returns objects freed.
  int collect_garbage();
  /**
   * @brief One frame's share of garbage collection. Call once per frame.
   *
   * Starts a collection once the heap has grown by half of what survived the
   * last one, at least kMinGcGrowth; PocketPy by itself waits for up to
   * 160000 new objects. Starting one finds the garbage, which cannot be
   * interrupted. The following calls free it, each for about @p budget_ms, or
   * all of it at once when the heap is past half of its cap.
   * @return Whether a collection has work left.
   */
  bool step_garbage_collection(double budget_ms = kGcFrameMs);
  /// @brief Default time per frame for freeing garbage.
  static constexpr double kGcFrameMs = 0.5;
  /// @brief Heap growth below which step_garbage_collection() starts nothing.
  static constexpr std::int64_t kMinGcGrowth = 1ll << 20;

  /// @brief Reset the per-frame CPU budget. Called once per tick.
  void begin_frame();
  /// @brief Milliseconds left before the frame's scripts are stopped
  ///        (`frame_ms` times `overrun`).
  double frame_budget_remaining_ms() const;
  /// @brief Milliseconds left of the running callback's budget, not counting
  ///        the allowed overrun; 0 when none runs.
  double callback_remaining_ms() const;
  bool frame_budget_exhausted() const {
    return frame_budget_remaining_ms() <= 0.0;
  }

  /// @brief Sorted names of every built-in (sandbox snapshot test).
  std::vector<std::string> builtin_names();
  /// @brief Sorted paths of every registered module, with "(empty)" appended
  ///        to the ones the scrub emptied (sandbox snapshot test).
  std::vector<std::string> module_names();

  /// @brief Whether `import` can name @p path: identifier characters and
  ///        dots, at most 63.
  static bool valid_module_name(std::string_view path);
  /// @brief Module allowlist (DESIGN 5.2).
  static const std::vector<std::string>& allowed_modules();

#if GENIE_ENABLE_SCRIPT_DEBUGGER
  /**
   * @brief Receives PocketPy trace events while a script debugger is
   *        attached (spec/58_script_debugger/DESIGN.md section 3.4).
   *        Called on the thread running the VM, inside an entry.
   */
  class debug_hook {
   public:
    virtual ~debug_hook() = default;
    /// @param event 0 = new line, 1 = frame pushed, 2 = frame popped
    ///        (PocketPy's `py_TraceEvent`).
    virtual void on_trace(py_Frame* frame, int event) = 0;
  };

  /// @brief Install (or, with nullptr, remove) the debug hook. Call outside
  ///        any VM entry.
  void set_debug_hook(debug_hook* hook);
  debug_hook* get_debug_hook() const {
    return debug_hook_;
  }

  /**
   * @brief Suspend the watchdog and CPU budgets while the debugger holds the
   *        VM paused (DESIGN 4.2). Call inside an entry; pair with
   *        resume_limits(), which re-arms the remaining callback budget and
   *        excludes the paused time from the frame budget.
   */
  void suspend_limits();
  /// @brief See suspend_limits().
  void resume_limits();
  /**
   * @brief Arm a fresh watchdog of @p ms for code the debugger runs while
   *        paused (watches, `repr`). Pair with end_debug_budget().
   */
  void begin_debug_budget(int ms);
  /// @brief Disarm the debug budget; true if it ran out.
  bool end_debug_budget();
  /// @brief Nanoseconds spent paused since the last call (frame `dt`
  ///        excludes them).
  std::int64_t take_paused_ns();
#endif

  /**
   * @brief RAII VM entry: process-wide lock, VM switch, and (for the
   *        outermost entry) the watchdog deadline -- the smaller of the
   *        per-callback budget and the remaining frame budget, or the load
   *        budget.
   *
   * Code inside an entry may call the PocketPy C API directly. Nested
   * entries share the outer deadline.
   */
  class entry {
   public:
    explicit entry(script_vm& vm, budget b = budget::callback);
    ~entry();
    entry(const entry&) = delete;
    entry& operator=(const entry&) = delete;

    script_vm& vm() {
      return vm_;
    }
    /**
     * @brief Convert the pending Python exception into a failed result and
     *        clear it. Call right after a PocketPy call returned false.
     */
    script_result take_error();

   private:
    script_vm& vm_;
    int previous_vm_;
    bool outermost_;
    budget budget_;
  };

  /**
   * @brief RAII: stops the script limits' clocks while the engine does slow
   *        work a script asked for (opening a network session, name
   *        lookups). The limits are there to stop runaway scripts, so that
   *        time counts neither for the callback nor for the frame budget.
   *
   * Use inside an entry, around engine code only: no Python runs in between.
   */
  class limits_pause {
   public:
    explicit limits_pause(script_vm& vm);
    ~limits_pause();
    limits_pause(const limits_pause&) = delete;
    limits_pause& operator=(const limits_pause&) = delete;

   private:
    script_vm& vm_;
    std::int64_t started_ns_ = 0;
    std::int64_t remaining_ns_ = 0; ///< 0: nothing was paused.
  };

 private:
  script_vm(int index, const script_limits& limits);
  void initialize();

  int index_;
  script_limits limits_;
  std::int64_t heap_after_gc_ = 0; ///< heap_bytes() when the last collection ended.
  bool gc_started_ = false; ///< The collection step_garbage_collection() started is not finished.
  import_resolver resolver_;
  print_sink print_;
  std::string print_buffer_;
  /// Imported modules whose code has not ended well: it runs, or it failed.
  /// The outermost entry forgets the failed ones when it ends.
  std::set<std::string, std::less<>> unfinished_imports_;
  double frame_used_ms_ = 0.0;
  int depth_ = 0;
  std::int64_t entry_start_ns_ = 0;
  std::int64_t overrun_ns_ = 0; ///< The part of the running entry's deadline beyond its budget.
#if GENIE_ENABLE_SCRIPT_DEBUGGER
  debug_hook* debug_hook_ = nullptr;
  std::int64_t paused_at_ns_ = 0;
  std::int64_t paused_remaining_ns_ = 0;
  std::int64_t paused_total_ns_ = 0;
#endif

  friend struct script_vm_hooks;
};

} // namespace bdg::genie
