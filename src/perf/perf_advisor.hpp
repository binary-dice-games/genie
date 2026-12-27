// MIT License © 2026 Binary Dice Games
/**
 * @file perf_advisor.hpp
 * @brief Turns a window summary into concrete advice
 *        (spec/38_performance_panel/DESIGN.md section 4). Pure.
 */
#pragma once

#include "src/perf/perf_stats.hpp"

#include <string>
#include <vector>

namespace bdg::genie::perf {

enum class severity : uint8_t { info, warning, critical };

const char* severity_name(severity s);

struct advice {
  severity level = severity::info;
  std::string message;  ///< What to change.
  std::string evidence; ///< The numbers that triggered it.
};

/// @brief The rule thresholds. A rule fires above its value, not at it.
struct advice_thresholds {
  double draw_calls = 200;          ///< average scene draw calls
  double batch_breaks = 50;         ///< average breaks before naming a cause
  double overdraw = 4.0;
  double particles = 5000;          ///< average live particles
  double top_cost_share = 0.2;      ///< a group is a top cost above this share of the budget
  double script_ms = 2.0;           ///< one script's average
  double hitch_ratio = 2.0;         ///< P99 / P50
  double hitch_min_ms = 4.0;        ///< ignore hitches shorter than this
  double present_share = 0.5;       ///< of the budget
  double texture_budget_mb = 512;
};

/**
 * @brief Advice for @p s, most severe first; empty when the game is healthy.
 *
 * Every rule reads percentiles or averages over the window, so a single bad
 * frame fires nothing.
 * @param vsync      Vertical sync is on (a long present may then be vsync).
 * @param in_editor  Measured inside the editor: the "UI and editor" group is
 *                   then the editor's own cost, not the game's.
 */
std::vector<advice> advise(
    const summary& s, const advice_thresholds& t = {}, bool vsync = false, bool in_editor = false);

} // namespace bdg::genie::perf
