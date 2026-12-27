// MIT License © 2026 Binary Dice Games
/**
 * @file perf_stats.hpp
 * @brief Window summaries and percentiles over `perf::snapshot`
 *        (spec/38_performance_panel/DESIGN.md section 2.3). Pure.
 */
#pragma once

#include "src/perf/perf_monitor.hpp"

#include <array>
#include <string>
#include <vector>

namespace bdg::genie::perf {

/// @brief Distribution of one value over a window.
struct series_stats {
  double last = 0, avg = 0, min = 0, max = 0;
  double p10 = 0, p25 = 0, p50 = 0, p75 = 0, p90 = 0, p99 = 0;
};

/// @brief Nearest-rank percentile of @p sorted (ascending); 0 when empty.
/// @param p  Percentile in (0, 100].
double percentile(const std::vector<float>& sorted, double p);

/// @brief Statistics of @p values, given in frame order.
series_stats compute_series(std::vector<float> values);

struct attribution_summary {
  attribution_kind kind = attribution_kind::script;
  std::string name;
  double avg_ms = 0; ///< Over all frames of the window.
  double max_ms = 0;
};

/// @brief What the panel, RMI/MCP and the advisor read.
struct summary {
  size_t frames = 0;
  double budget_ms = 0;
  double fps = 0;           ///< 1000 / mean valid interval.
  double fps_1pct_low = 0;  ///< FPS of the slowest 1% of intervals.
  double over_budget = 0;   ///< Share of frames whose work exceeds the budget.
  series_stats work, present, idle, interval;
  series_stats game_work; ///< `work` without the "UI and editor" group.
  std::array<series_stats, kSystemCount> systems{};
  std::array<series_stats, kGroupCount> groups{};
  std::array<double, kCounterCount> counters{};     ///< Latest frame.
  std::array<double, kCounterCount> counters_min{}; ///< Over the window.
  std::array<double, kCounterCount> counters_max{};
  std::array<double, kCounterCount> counters_avg{};
  std::array<double, kBackgroundCount> background_avg{};
  std::vector<layer_stats> layers;
  /// Top 10 per kind, most expensive first.
  std::vector<attribution_summary> attributions;

  double counter(counter_id id) const { return counters[static_cast<size_t>(id)]; }
  double counter_avg(counter_id id) const { return counters_avg[static_cast<size_t>(id)]; }
  const series_stats& system(system_id id) const { return systems[static_cast<size_t>(id)]; }
  const series_stats& group(group_id id) const { return groups[static_cast<size_t>(id)]; }
};

/**
 * @brief Summarizes @p snap.
 * @param budget_ms  Frame budget.
 * @param view       Non-zero: render systems and the counters a viewport
 *                   recorded are that view's only.
 */
summary summarize(const snapshot& snap, double budget_ms, uint64_t view = 0);

} // namespace bdg::genie::perf
