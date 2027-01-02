// MIT License © 2026 Binary Dice Games
/**
 * @file perf_monitor.hpp
 * @brief Process-wide per-frame performance collector
 *        (spec/38_performance_panel/DESIGN.md section 5.1).
 *
 * The renderer delimits frames with `begin_frame()`/`end_frame()`; engine
 * code marks work with `GENIE_PERF_SCOPE` and reports counters. While nobody
 * holds a collection reference every scope costs one relaxed atomic load.
 */
#pragma once

#include "src/perf/perf_ids.hpp"

#include "src/rmi/shared/profiling.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace bdg::genie::perf {

/// Frames kept in history.
inline constexpr size_t kHistoryCapacity = 1800;
/// Viewports measured separately in one frame.
inline constexpr size_t kMaxViews = 4;
/// View keys: the editor's Scene view and a game view.
inline constexpr uint64_t kSceneViewKey = 1;
inline constexpr uint64_t kGameViewKey = 2;
/// Attributed entries (scripts, effects) kept per frame.
inline constexpr size_t kMaxAttributions = 32;
/// While the simulation is not running, a longer interval is an idle gap.
inline constexpr double kIdleGapMs = 250.0;

/// @brief The part of a frame spent in, or counted by, one viewport.
struct view_sample {
  uint64_t key = 0; ///< Caller's view id; 0 = slot unused.
  std::array<float, kSystemCount> systems{};
  std::array<float, kCounterCount> counters{};
};

struct attribution_sample {
  uint16_t id = 0; ///< Index into `snapshot::attribution_names`.
  float ms = 0.0f;
};

/// @brief Everything measured during one drawn frame.
struct frame_sample {
  uint64_t sequence = 0;
  float interval_ms = 0.0f;
  float work_ms = 0.0f;
  float present_ms = 0.0f;
  bool interval_valid = false; ///< False for the first frame and idle gaps.
  bool running = false;        ///< The simulation was running.
  std::array<float, kSystemCount> systems{};
  std::array<double, kCounterCount> counters{};
  std::array<float, kBackgroundCount> background{};
  std::array<view_sample, kMaxViews> views{};
  std::array<attribution_sample, kMaxAttributions> attributions{};
  uint8_t attribution_count = 0;

  /// @brief Time outside the frame's work and present (cap sleep, idle).
  float idle_ms() const {
    const float v = interval_ms - work_ms - present_ms;
    return interval_valid && v > 0.0f ? v : 0.0f;
  }
};

/// @brief Object counts of one layer, latest frame only.
struct layer_stats {
  std::string name;
  int32_t total = 0;
  int32_t visible = 0;
};

struct attribution_name {
  attribution_kind kind = attribution_kind::script;
  std::string name;
};

/// @brief A consistent copy of the newest frames, oldest first.
struct snapshot {
  std::vector<frame_sample> frames;
  std::vector<layer_stats> layers;
  std::vector<attribution_name> attribution_names;
};

/**
 * @brief The collector. `instance()` is the process-wide one; tests may
 *        construct their own and inject a clock.
 *
 * One thread at a time owns a frame: the one whose `begin_frame()` opened it.
 * Scopes and counters from other threads are ignored (`background_scope`
 * covers those). Every method is thread safe.
 */
class monitor {
 public:
  /// Nanoseconds from an arbitrary, monotonic origin.
  using clock_fn = uint64_t (*)();

  explicit monitor(clock_fn clock = nullptr);
  static monitor& instance();

  /// @brief Adds a collection reference. The first one clears the history.
  void acquire();
  /// @brief Drops a reference added by `acquire()`.
  void release();
  bool enabled() const { return refs_.load(std::memory_order_relaxed) > 0; }

  /// @brief Forgets the history (scene change, Play/Stop).
  void clear();

  // ── Frame ──────────────────────────────────────────────────────────────
  void begin_frame();
  /// @brief Brackets a swap/submit/wait call. The time counts as present,
  ///        not as work nor as any enclosing scope's time. May be repeated.
  void begin_present();
  void end_present();
  void end_frame();
  /// @brief Whether the calling thread owns the open frame.
  bool in_frame() const;
  /// @brief Records that the simulation advanced during this frame.
  void set_running(bool running);

  // ── Measurements (frame thread) ────────────────────────────────────────
  /// @brief Opens a nested timing scope; pair with `pop_scope()`.
  void push_scope(system_id id);
  /// @brief Closes the innermost scope, crediting its self time.
  /// @param self_ms Set to that self time in ms, when given and a scope is open.
  /// @return The scope's total (not self) duration in ms.
  float pop_scope(float* self_ms = nullptr);
  void add(counter_id id, double value);
  void set(counter_id id, double value);
  /// @brief Credits @p ms to a named script or post effect.
  void attribute(attribution_kind kind, std::string_view name, float ms);
  /// @brief Replaces the per-layer object counts.
  void set_layers(std::vector<layer_stats> layers);

  /// @brief Until `end_view()`, scopes and counters are also recorded for
  ///        the view @p key (non-zero).
  void begin_view(uint64_t key);
  void end_view();

  // ── Any thread ─────────────────────────────────────────────────────────
  void add_background(background_id id, uint64_t ns);

  /// @brief The newest @p window frames.
  snapshot take_snapshot(size_t window) const;
  /// @brief Sequence number of the newest completed frame (0 = none).
  uint64_t last_sequence() const { return sequence_.load(std::memory_order_acquire); }

  uint64_t now_ns() const { return clock_(); }

 private:
  struct open_scope {
    system_id id;
    uint64_t start;
    uint64_t child_ns;
  };

  clock_fn clock_;
  std::atomic<int32_t> refs_{0};
  std::atomic<std::thread::id> owner_{};
  std::atomic<uint64_t> sequence_{0};
  std::array<std::atomic<uint64_t>, kBackgroundCount> background_ns_{};

  // Frame-thread state.
  frame_sample current_;
  std::vector<open_scope> stack_;
  uint64_t frame_start_ = 0;
  uint64_t previous_start_ = 0;
  uint64_t present_start_ = 0;
  uint64_t present_ns_ = 0;
  int32_t view_ = -1;

  mutable std::mutex mtx_; ///< Guards everything below.
  std::vector<frame_sample> ring_;
  size_t head_ = 0; ///< Next slot to write.
  size_t size_ = 0;
  std::vector<layer_stats> layers_;
  std::vector<attribution_name> names_;
  std::atomic<bool> reset_requested_{true};
};

/**
 * @brief Times a system on the frame thread and emits the matching Perfetto
 *        slice. Use `GENIE_PERF_SCOPE`.
 */
class scope {
 public:
  explicit scope(system_id id);
  ~scope();
  scope(const scope&) = delete;
  scope& operator=(const scope&) = delete;

 private:
  bison::rmi::profiling::scoped_slice slice_;
  system_id id_;
  bool active_ = false;
};

/// @brief `scope` that also attributes its duration to a script or effect.
class attributed_scope {
 public:
  attributed_scope(system_id id, attribution_kind kind, std::string_view name);
  ~attributed_scope();
  attributed_scope(const attributed_scope&) = delete;
  attributed_scope& operator=(const attributed_scope&) = delete;

 private:
  bison::rmi::profiling::scoped_slice slice_;
  attribution_kind kind_;
  std::string name_;
  bool active_ = false;
};

/// @brief Times work on a non-frame thread (see `background_id`).
class background_scope {
 public:
  explicit background_scope(background_id id);
  ~background_scope();
  background_scope(const background_scope&) = delete;
  background_scope& operator=(const background_scope&) = delete;

 private:
  bison::rmi::profiling::scoped_slice slice_;
  background_id id_;
  uint64_t start_ = 0;
};

/// @brief Adds to a counter of the process-wide monitor, if it is collecting.
inline void count(counter_id id, double value) {
  monitor& m = monitor::instance();
  if (m.enabled())
    m.add(id, value);
}

} // namespace bdg::genie::perf

#define GENIE_PERF_CONCAT_(a, b) a##b
#define GENIE_PERF_CONCAT(a, b) GENIE_PERF_CONCAT_(a, b)

/// @brief Times the enclosing block as `perf::system_id::system`.
#define GENIE_PERF_SCOPE(system) \
  ::bdg::genie::perf::scope GENIE_PERF_CONCAT(genie_perf_scope_, __LINE__)(::bdg::genie::perf::system_id::system)
