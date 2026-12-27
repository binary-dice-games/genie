// MIT License © 2026 Binary Dice Games
/**
 * @file performance_manager.cpp
 * @brief Implements performance_manager and registers `__GeniePerformance`.
 */
#include "src/server/performance_manager.hpp"

#include "src/config/config.hpp"
#include "src/perf/perf_stats.hpp"
#include "src/server/genie_context.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/editor/editor_manager.hpp"
#endif


#include <cstdint>
#include <stdexcept>
#include <utility>

namespace bdg::genie {

using namespace bdg::bison;
using json = nlohmann::json;

namespace {

constexpr size_t kDefaultWindow = 600;

json series_json(const perf::series_stats& s) {
  return {{"last", s.last}, {"avg", s.avg}, {"min", s.min}, {"max", s.max}, {"p10", s.p10}, {"p25", s.p25},
      {"p50", s.p50}, {"p75", s.p75}, {"p90", s.p90}, {"p99", s.p99}};
}

} // namespace

double performance_budget_ms() {
  const double fps = config::get_as<double>("render.fps", 60);
  return fps > 0 ? 1000.0 / fps : 16.7;
}

perf::advice_thresholds performance_thresholds() {
  perf::advice_thresholds t;
  auto read = [](const char* name, double& value) {
    value = config::get_as<double>(std::string("perf.advice.") + name, value);
  };
  read("draw_calls", t.draw_calls);
  read("batch_breaks", t.batch_breaks);
  read("overdraw", t.overdraw);
  read("particles", t.particles);
  read("top_cost_share", t.top_cost_share);
  read("script_ms", t.script_ms);
  read("hitch_ratio", t.hitch_ratio);
  read("hitch_min_ms", t.hitch_min_ms);
  read("present_share", t.present_share);
  t.texture_budget_mb = config::get_as<double>("perf.texture_budget_mb", t.texture_budget_mb);
  return t;
}

performance_manager_ptr performance_manager::instantiate(capture_hooks capture) {
  return std::make_shared<performance_manager>(
      dynamic::instantiate("genie"_key, "__GeniePerformance"_key), std::move(capture));
}

performance_manager::performance_manager(dynamic&& base, capture_hooks capture)
    : dynamic(std::move(base)), capture_(std::move(capture)) {}

performance_manager::~performance_manager() {
  stop();
}

void performance_manager::start() {
  if (!collecting_)
    perf::monitor::instance().acquire();
  collecting_ = true;
}

void performance_manager::stop() {
  if (collecting_)
    perf::monitor::instance().release();
  collecting_ = false;
}

json performance_manager::report(size_t window, bool in_editor) const {
  const auto s = perf::summarize(perf::monitor::instance().take_snapshot(window), performance_budget_ms());

  json systems = json::object();
  for (size_t i = 0; i < perf::kSystemCount; ++i) {
    const auto id = static_cast<perf::system_id>(i);
    json row = series_json(s.systems[i]);
    row["label"] = perf::system_label(id);
    row["group"] = perf::group_name(perf::system_group(id));
    systems[perf::system_name(id)] = std::move(row);
  }
  json groups = json::object();
  for (size_t i = 0; i < perf::kGroupCount; ++i)
    groups[perf::group_name(static_cast<perf::group_id>(i))] = series_json(s.groups[i]);
  json counters = json::object();
  for (size_t i = 0; i < perf::kCounterCount; ++i)
    counters[perf::counter_name(static_cast<perf::counter_id>(i))] = {{"last", s.counters[i]},
        {"avg", s.counters_avg[i]}, {"min", s.counters_min[i]}, {"max", s.counters_max[i]}};
  json background = json::object();
  for (size_t i = 0; i < perf::kBackgroundCount; ++i)
    background[perf::background_name(static_cast<perf::background_id>(i))] = s.background_avg[i];
  json layers = json::array();
  for (const auto& l : s.layers)
    layers.push_back({{"name", l.name}, {"total", l.total}, {"visible", l.visible}});
  json attribution = json::array();
  for (const auto& a : s.attributions)
    attribution.push_back({{"kind", a.kind == perf::attribution_kind::script ? "script" : "post_effect"},
        {"name", a.name}, {"avg_ms", a.avg_ms}, {"max_ms", a.max_ms}});
  json advice = json::array();
  for (const auto& a : perf::advise(s, performance_thresholds(), config::get_as<bool>("video.vsync", false), in_editor))
    advice.push_back({{"severity", perf::severity_name(a.level)}, {"message", a.message}, {"evidence", a.evidence}});

  return {{"collecting", perf::monitor::instance().enabled()},
      {"frame",
          {{"frames", s.frames}, {"budget_ms", s.budget_ms}, {"fps", s.fps}, {"fps_1pct_low", s.fps_1pct_low},
              {"over_budget", s.over_budget}, {"work", series_json(s.work)},
              {"game_work", series_json(s.game_work)}, {"present", series_json(s.present)},
              {"idle", series_json(s.idle)}, {"interval", series_json(s.interval)}}},
      {"systems", std::move(systems)}, {"groups", std::move(groups)}, {"counters", std::move(counters)},
      {"background", std::move(background)}, {"layers", std::move(layers)},
      {"attribution", std::move(attribution)}, {"advice", std::move(advice)}};
}

std::string performance_manager::start_capture(const std::string& label) {
  if (!capture_.start)
    throw std::runtime_error("profiling is not enabled by this host");
  return capture_.start(label);
}

std::string performance_manager::stop_capture() {
  if (!capture_.stop)
    throw std::runtime_error("profiling is not enabled by this host");
  return capture_.stop();
}

void register_performance_manager() {
  auto proto = dynamic_ptr{"__GeniePerformance"_rkey, {}};
  auto self_of = [](dynamic& self) -> performance_manager& { return static_cast<performance_manager&>(self); };
  proto->addMethod("start"_rkey,
      method{[self_of](dynamic& self, const dynamic&) -> dynamic {
               self_of(self).start();
               return dynamic{};
             },
          attr<DisplayName>("start"), attr<Description>("Start collecting performance data.")});
  proto->addMethod("stop"_rkey,
      method{[self_of](dynamic& self, const dynamic&) -> dynamic {
               self_of(self).stop();
               return dynamic{};
             },
          attr<DisplayName>("stop"), attr<Description>("Release this session's collection reference.")});
  proto->addMethod("get_stats"_rkey,
      method{[self_of](dynamic& self, const dynamic& p) -> dynamic {
               const auto window = p.get_as<int32_t>("window"_key, static_cast<int32_t>(kDefaultWindow));
               if (window <= 0)
                 throw std::runtime_error("\"window\" must be positive");
               bool in_editor = false;
#ifndef GENIE_PLAYER_ONLY
               if (const auto* gs = static_cast<const context*>(wish::detail::current_context))
                 in_editor = gs->editor_manager && gs->editor_manager->ui_attached();
#endif
               const auto text = self_of(self).report(static_cast<size_t>(window), in_editor).dump();
               return std::move(*extensions::from_json(text));
             },
          attr<DisplayName>("get_stats"),
          attr<Description>("Statistics of the newest frames. Params: \"window\" (int, default 600). Returns "
                            "\"frame\", \"systems\", \"groups\", \"counters\", \"background\", \"layers\", "
                            "\"attribution\", \"advice\".")});
  proto->addMethod("start_capture"_rkey,
      method{[self_of](dynamic& self, const dynamic& p) -> dynamic {
               dynamic result;
               result["path"_rkey] = self_of(self).start_capture(p.get_as<std::string>("label"_key, std::string{}));
               return result;
             },
          attr<DisplayName>("start_capture"),
          attr<Description>("Start a Perfetto trace. Params: \"label\" (string). Returns \"path\".")});
  proto->addMethod("stop_capture"_rkey,
      method{[self_of](dynamic& self, const dynamic&) -> dynamic {
               dynamic result;
               result["path"_rkey] = self_of(self).stop_capture();
               return result;
             },
          attr<DisplayName>("stop_capture"), attr<Description>("Stop the trace. Returns \"path\".")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Performance"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("Per-session performance statistics and capture."));
  dynamic::addClass("genie"_key, std::move(proto));
}

} // namespace bdg::genie
