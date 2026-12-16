// MIT License © 2026 Binary Dice Games
/**
 * @file memory_collector.hpp
 * @brief The system-memory half of the performance panel's usage bars
 *        (spec/38_performance_panel/DESIGN.md section 8).
 */
#pragma once

#include "src/perf/memory_report.hpp"

#include <vector>

namespace bdg::genie {

class context;

/// @brief Appends what @p gs's subsystems hold in system memory: tilemap and
///        particle data, audio and video buffers and the script heap. The
///        caller holds the session lock.
void collect_session_memory(context& gs, std::vector<perf::memory_item>& out);

} // namespace bdg::genie
