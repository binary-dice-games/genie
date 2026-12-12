// MIT License © 2026 Binary Dice Games
/**
 * @file capture_hooks.hpp
 * @brief genie::capture_hooks -- how a session reaches its server's trace
 *        capture (spec/38_performance_panel/DESIGN.md section 5.5).
 */
#pragma once

#include <functional>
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

} // namespace bdg::genie
