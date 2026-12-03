// MIT License © 2026 Binary Dice Games
/**
 * @file performance_manager.hpp
 * @brief The per-session `__GeniePerformance` object: collection control,
 *        the performance report and Perfetto capture
 *        (spec/38_performance_panel/DESIGN.md section 5.5).
 */
#pragma once

#include "src/perf/perf_advisor.hpp"

#include "src/bison/bison_object.hpp"

#include <nlohmann/json.hpp>

#include <functional>
#include <memory>
#include <string>

namespace bdg::genie {

/// @brief How a session reaches its server's trace capture. Empty functions
///        mean the host never enabled profiling.
struct capture_hooks {
  /// Starts a capture labelled @p label; returns the trace file's path.
  std::function<std::string(const std::string& label)> start;
  /// Stops it; returns the path of the written file ("" if none was running).
  std::function<std::string()> stop;
};

class performance_manager;
using performance_manager_ptr = std::shared_ptr<performance_manager>;

/**
 * @brief Holds this session's collection reference on the process-wide
 *        `perf::monitor`; destruction releases it.
 */
class performance_manager : public bison::dynamic {
 public:
  static performance_manager_ptr instantiate(capture_hooks capture = {});

  performance_manager(bison::dynamic&& base, capture_hooks capture);
  ~performance_manager() override;

  /// @brief Starts collecting. Idempotent.
  void start();
  /// @brief Drops this object's collection reference. Idempotent.
  void stop();
  bool collecting() const { return collecting_; }

  /**
   * @brief The report over the newest @p window frames: `frame`, `systems`,
   *        `groups`, `counters`, `background`, `layers`, `attribution` and
   *        `advice`.
   */
  nlohmann::json report(size_t window) const;

  /// @throws std::runtime_error when profiling is not enabled or the trace
  ///         file cannot be opened.
  std::string start_capture(const std::string& label);
  /// @throws std::runtime_error when profiling is not enabled.
  std::string stop_capture();

 private:
  capture_hooks capture_;
  bool collecting_ = false;
};

/// @brief 1000 / `render.fps`, or 16.7 ms when the rate is uncapped.
double performance_budget_ms();

/// @brief The advisor's thresholds with the `perf.advice.*` and
///        `perf.texture_budget_mb` configuration applied.
perf::advice_thresholds performance_thresholds();

void register_performance_manager();

} // namespace bdg::genie
