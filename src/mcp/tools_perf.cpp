// MIT License © 2026 Binary Dice Games
/**
 * @file tools_perf.cpp
 * @brief The `get_performance_stats` MCP tool
 *        (spec/38_performance_panel/DESIGN.md section 5.5).
 */
#include "src/mcp/tool_helpers.hpp"
#include "src/mcp/tool_registry.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/performance_manager.hpp"

namespace bdg::genie::mcp {

namespace {

json get_performance_stats(tool_context& tc, const json& a) {
  const auto& perf = tc.ctx.performance_manager;
  if (!perf)
    throw std::runtime_error("this session has no performance statistics");
  const int64_t window = a.value("window", int64_t{600});
  if (window <= 0)
    throw std::runtime_error("\"window\" must be positive");
  const bool started = !perf->collecting();
  perf->start();
  const auto& em = tc.ctx.editor_manager;
  json result = perf->report(static_cast<size_t>(window), em && em->ui_attached());
  if (started || result["frame"]["frames"] == 0)
    result["note"] =
        "Frames are sampled while collection is on and the game draws. Play the game (an idle editor draws "
        "nothing), then call again.";
  return result;
}

} // namespace

void register_perf_tools(tool_registry& reg) {
  tool_def def;
  def.name = "get_performance_stats";
  def.description =
      "Frame performance of the running game (spec/38): FPS, time per engine system and group with percentiles, "
      "scene/draw/texture counters, per-layer object counts, the most expensive scripts and post effects, and "
      "advice. The first call starts collection.";
  def.input_schema = {{"type", "object"},
      {"properties", {{"window", {{"type", "integer"}, {"description", "Newest frames to summarize (default 600)"}}}}}};
  def.kind = tool_kind::query;
  def.fn = get_performance_stats;
  reg.add(std::move(def));
}

} // namespace bdg::genie::mcp
