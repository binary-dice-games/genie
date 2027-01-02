// MIT License © 2026 Binary Dice Games
#include "src/perf/perf_stats.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>

namespace bdg::genie::perf {

namespace {

constexpr size_t kTopAttributions = 10;

const view_sample* find_view(const frame_sample& f, uint64_t key) {
  for (const view_sample& v : f.views) {
    if (v.key == key)
      return &v;
  }
  return nullptr;
}

/// Counters recorded inside render_viewport_deferred(), i.e. per view.
bool per_view_counter(counter_id id) {
  switch (id) {
    case counter_id::objects_total:
    case counter_id::objects_drawable:
    case counter_id::objects_visible:
    case counter_id::cells_drawn:
    case counter_id::tiles_drawn:
    case counter_id::ao_quads:
    case counter_id::text_glyphs:
    case counter_id::draw_calls:
    case counter_id::render_passes:
    case counter_id::triangles:
    case counter_id::vertices:
    case counter_id::breaks_texture:
    case counter_id::breaks_shader:
    case counter_id::breaks_params:
    case counter_id::overdraw:
    case counter_id::textures_bound:
    case counter_id::particles_drawn:
    case counter_id::lights_total:
    case counter_id::lights_in_view:
    case counter_id::lights_dropped:
    case counter_id::shadow_lights:
    case counter_id::shadow_casters:
    case counter_id::shadow_lights_dropped:
    case counter_id::post_passes:
      return true;
    default:
      return false;
  }
}

} // namespace

double percentile(const std::vector<float>& sorted, double p) {
  if (sorted.empty())
    return 0.0;
  const double rank = std::ceil(p / 100.0 * static_cast<double>(sorted.size()));
  const size_t i = static_cast<size_t>(std::clamp(rank, 1.0, static_cast<double>(sorted.size()))) - 1;
  return sorted[i];
}

series_stats compute_series(std::vector<float> values) {
  series_stats s;
  if (values.empty())
    return s;
  s.last = values.back();
  s.avg = std::accumulate(values.begin(), values.end(), 0.0) / static_cast<double>(values.size());
  std::sort(values.begin(), values.end());
  s.min = values.front();
  s.max = values.back();
  s.p10 = percentile(values, 10);
  s.p25 = percentile(values, 25);
  s.p50 = percentile(values, 50);
  s.p75 = percentile(values, 75);
  s.p90 = percentile(values, 90);
  s.p99 = percentile(values, 99);
  return s;
}

summary summarize(const snapshot& snap, double budget_ms, uint64_t view) {
  summary out;
  out.frames = snap.frames.size();
  out.budget_ms = budget_ms;
  out.layers = snap.layers;
  if (snap.frames.empty())
    return out;

  const size_t n = snap.frames.size();
  std::vector<float> work, present, idle, interval, values(n);
  work.reserve(n);
  present.reserve(n);
  size_t over = 0;
  for (const frame_sample& f : snap.frames) {
    work.push_back(f.work_ms);
    present.push_back(f.present_ms);
    if (f.interval_valid) {
      interval.push_back(f.interval_ms);
      idle.push_back(f.idle_ms());
    }
    if (f.work_ms > budget_ms)
      ++over;
  }
  out.over_budget = static_cast<double>(over) / static_cast<double>(n);

  if (!interval.empty()) {
    const double mean = std::accumulate(interval.begin(), interval.end(), 0.0) / static_cast<double>(interval.size());
    out.fps = mean > 0.0 ? 1000.0 / mean : 0.0;
    std::vector<float> slowest = interval;
    std::sort(slowest.rbegin(), slowest.rend());
    const size_t k = std::max<size_t>(1, slowest.size() / 100);
    const double low = std::accumulate(slowest.begin(), slowest.begin() + static_cast<std::ptrdiff_t>(k), 0.0) /
        static_cast<double>(k);
    out.fps_1pct_low = low > 0.0 ? 1000.0 / low : 0.0;
  }
  out.work = compute_series(std::move(work));
  out.present = compute_series(std::move(present));
  out.idle = compute_series(std::move(idle));
  out.interval = compute_series(std::move(interval));

  std::array<std::vector<float>, kGroupCount> groups;
  for (auto& g : groups)
    g.assign(n, 0.0f);
  for (size_t s = 0; s < kSystemCount; ++s) {
    const group_id group = system_group(static_cast<system_id>(s));
    for (size_t i = 0; i < n; ++i) {
      const frame_sample& f = snap.frames[i];
      float v = f.systems[s];
      if (view != 0 && group == group_id::render) {
        const view_sample* vs = find_view(f, view);
        v = vs ? vs->systems[s] : 0.0f;
      }
      values[i] = v;
      groups[static_cast<size_t>(group)][i] += v;
    }
    out.systems[s] = compute_series(values);
  }
  for (size_t i = 0; i < n; ++i)
    values[i] = std::max(0.0f, snap.frames[i].work_ms - groups[static_cast<size_t>(group_id::ui_editor)][i]);
  out.game_work = compute_series(values);
  for (size_t g = 0; g < kGroupCount; ++g)
    out.groups[g] = compute_series(std::move(groups[g]));

  for (size_t c = 0; c < kCounterCount; ++c) {
    const bool narrow = view != 0 && per_view_counter(static_cast<counter_id>(c));
    double lo = 0, hi = 0, total = 0, last = 0;
    for (size_t i = 0; i < n; ++i) {
      double v = snap.frames[i].counters[c];
      if (narrow) {
        const view_sample* vs = find_view(snap.frames[i], view);
        v = vs ? vs->counters[c] : 0.0;
      }
      lo = i == 0 ? v : std::min(lo, v);
      hi = i == 0 ? v : std::max(hi, v);
      total += v;
      last = v;
    }
    out.counters[c] = last;
    out.counters_min[c] = lo;
    out.counters_max[c] = hi;
    out.counters_avg[c] = total / static_cast<double>(n);
  }

  std::map<uint16_t, std::pair<double, double>> costs; // id -> (total, max)
  for (const frame_sample& f : snap.frames) {
    for (size_t b = 0; b < kBackgroundCount; ++b)
      out.background_avg[b] += f.background[b] / static_cast<double>(n);
    for (uint8_t i = 0; i < f.attribution_count; ++i) {
      auto& c = costs[f.attributions[i].id];
      c.first += f.attributions[i].ms;
      c.second = std::max(c.second, static_cast<double>(f.attributions[i].ms));
    }
  }
  for (const auto& [id, cost] : costs) {
    if (id >= snap.attribution_names.size())
      continue;
    out.attributions.push_back({snap.attribution_names[id].kind, snap.attribution_names[id].name,
        cost.first / static_cast<double>(n), cost.second});
  }
  std::stable_sort(out.attributions.begin(), out.attributions.end(),
      [](const attribution_summary& a, const attribution_summary& b) { return a.avg_ms > b.avg_ms; });
  std::array<size_t, kAttributionKindCount> kept{};
  std::erase_if(out.attributions,
      [&](const attribution_summary& a) { return ++kept[static_cast<size_t>(a.kind)] > kTopAttributions; });
  return out;
}

} // namespace bdg::genie::perf
