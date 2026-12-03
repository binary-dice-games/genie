// MIT License © 2026 Binary Dice Games
/**
 * @file perf_backend.hpp
 * @brief What both genie renderers report to the performance monitor at the
 *        end of a frame (spec/38_performance_panel/DESIGN.md section 5.3).
 */
#pragma once

#include "src/perf/perf_monitor.hpp"
#include "src/render/deferred_renderer.hpp"

#include <imgui.h>

#include <cstdint>

namespace bdg::genie {

/// @brief Closes the monitor's frame when the backend's end_frame() returns.
struct perf_frame_closer {
  ~perf_frame_closer() { perf::monitor::instance().end_frame(); }
};

/// @brief Whether a top-level element is the performance panel.
inline bool is_perf_panel(const bdg::bison::dynamic& root) {
  using namespace bdg::bison;
  const auto* marked = root.findField<bool>("__perf_panel"_key);
  return marked && *marked;
}

/**
 * @brief Publishes UI draw calls, resident textures and render target bytes.
 * @param targets  Iterables of (key, group) pairs whose group has `width`,
 *                 `height`, `format` and `color_textures`.
 */
template <typename... Targets>
void report_backend_counters(const ImDrawData* draw_data, size_t textures, uint64_t texture_bytes,
    const Targets&... targets) {
  perf::monitor& m = perf::monitor::instance();
  if (!m.enabled() || !m.in_frame())
    return;
  int ui_draws = 0;
  for (const ImDrawList* list : draw_data->CmdLists)
    ui_draws += list->CmdBuffer.Size;
  m.set(perf::counter_id::ui_draw_calls, ui_draws);
  m.set(perf::counter_id::textures_resident, static_cast<double>(textures));
  m.set(perf::counter_id::texture_bytes, static_cast<double>(texture_bytes));
  uint64_t target_bytes = 0;
  auto add = [&](const auto& groups) {
    for (const auto& [key, group] : groups) {
      const uint64_t pixel = group.format == gpu_target_format::RGBA16F ? 8u : 4u;
      target_bytes += static_cast<uint64_t>(group.width) * static_cast<uint64_t>(group.height) * pixel *
          group.color_textures.size();
    }
  };
  (add(targets), ...);
  m.set(perf::counter_id::target_bytes, static_cast<double>(target_bytes));
}

} // namespace bdg::genie
