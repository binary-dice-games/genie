// MIT License © 2026 Binary Dice Games
#include "src/perf/perf_advisor.hpp"

#include <algorithm>
#include <cstdio>

namespace bdg::genie::perf {

namespace {

/// Fewer frames than this say nothing reliable about a game.
constexpr size_t kMinFrames = 30;

std::string num(double v) {
  char buffer[32];
  std::snprintf(buffer, sizeof(buffer), v >= 100.0 ? "%.0f" : "%.1f", v);
  return buffer;
}

} // namespace

const char* severity_name(severity s) {
  return s == severity::critical ? "critical" : s == severity::warning ? "warning" : "info";
}

std::vector<advice> advise(const summary& s, const advice_thresholds& t, bool vsync, bool in_editor) {
  std::vector<advice> out;
  if (s.frames < kMinFrames || s.budget_ms <= 0.0)
    return out;
  auto add = [&](severity level, std::string message, std::string evidence) {
    out.push_back({level, std::move(message), std::move(evidence)});
  };
  // Inside the editor, the game is judged without the editor's own interface.
  constexpr size_t kEditorGroup = static_cast<size_t>(group_id::ui_editor);
  const double game_ms = in_editor ? s.game_work.p90 : s.work.p90;
  const bool over_budget = game_ms > s.budget_ms;
  const severity cost_level = over_budget ? severity::warning : severity::info;
  const double top = t.top_cost_share * s.budget_ms;

  size_t worst = 0;
  for (size_t g = 1; g < kGroupCount; ++g) {
    if ((!in_editor || g != kEditorGroup) && s.groups[g].p90 > s.groups[worst].p90)
      worst = g;
  }
  const std::string worst_name = group_label(static_cast<group_id>(worst));
  const std::string worst_ms = worst_name + " P90 " + num(s.groups[worst].p90) + " ms";
  if (over_budget) {
    add(severity::critical, "The game misses its frame budget. Start with the largest cost: " + worst_name + ".",
        std::string{in_editor ? "P90 frame work without the editor " : "P90 frame work "} + num(game_ms) +
            " ms, budget " + num(s.budget_ms) + " ms, " + worst_ms);
  }
  if (in_editor && s.work.p90 > s.budget_ms && s.groups[kEditorGroup].p90 > s.groups[worst].p90) {
    add(severity::info,
        "Most of the frame is the editor's own interface, which the exported game does not have. The game's largest "
        "cost is " + worst_name + ".",
        "P90 frame work " + num(s.work.p90) + " ms, " + num(game_ms) + " ms without the editor, budget " +
            num(s.budget_ms) + " ms, " + worst_ms);
  }
  if (s.work.p99 > t.hitch_ratio * s.work.p50 && s.work.p99 - s.work.p50 > t.hitch_min_ms) {
    add(severity::warning,
        "There are hitches. Check loading, bursts of spawned objects and script spikes; capture a trace to find them.",
        "P99 " + num(s.work.p99) + " ms against P50 " + num(s.work.p50) + " ms");
  }

  const double draws = s.counter_avg(counter_id::draw_calls);
  if (draws > t.draw_calls) {
    const double texture = s.counter_avg(counter_id::breaks_texture);
    const double other = s.counter_avg(counter_id::breaks_shader) + s.counter_avg(counter_id::breaks_params);
    if (texture >= t.batch_breaks && texture >= other) {
      add(cost_level, "Many draw calls because sprites use different textures. Pack those images into one atlas.",
          num(draws) + " draw calls, " + num(texture) + " batch breaks from textures");
    } else if (other >= t.batch_breaks) {
      add(cost_level,
          "Many draw calls because sprites use different shaders or shader settings. Share them and give sprites "
          "that share one the same sort position.",
          num(draws) + " draw calls, " + num(other) + " batch breaks from shaders or parameters");
    }
  }
  const double overdraw = s.counter_avg(counter_id::overdraw);
  if (overdraw > t.overdraw) {
    add(cost_level, "Sprites cover each other many times. Trim large transparent sprites and remove covered layers.",
        "overdraw " + num(overdraw) + "x");
  }
  const double particles = s.counter_avg(counter_id::particles_live);
  if (particles > t.particles && s.group(group_id::particles).p90 > top) {
    add(cost_level, "Particles are a top cost. Lower spawn rates or lifetimes and turn particle collision off.",
        num(particles) + " live particles, " + num(s.group(group_id::particles).p90) + " ms P90");
  }
  const double dropped = s.counter_avg(counter_id::shadow_lights_dropped);
  const double shadow_ms = s.system(system_id::shadows).p90;
  if (shadow_ms > top || dropped >= 0.5) {
    add(cost_level, "Use fewer lights and sprites that cast shadows, or hard shadows.",
        "shadows " + num(shadow_ms) + " ms P90, " + num(dropped) + " shadow lights dropped over the limit");
  }

  const double unlit = s.counter_avg(counter_id::lights_dropped);
  if (unlit >= 0.5) {
    add(cost_level,
        "Use fewer lights in one view, or lights with a smaller range. The weakest are not drawn.",
        num(unlit) + " lights dropped over the limit of 16");
  }

  const attribution_summary* effect = nullptr;
  for (const attribution_summary& a : s.attributions) {
    if (a.kind == attribution_kind::post_effect && !effect)
      effect = &a; // sorted by cost
    if (a.kind == attribution_kind::script && a.avg_ms > t.script_ms) {
      add(cost_level, "Script " + a.name + " is expensive. Move per-tick work to events or coroutines.",
          num(a.avg_ms) + " ms average, " + num(a.max_ms) + " ms worst");
    }
  }
  const double post_ms = s.system(system_id::post).p90;
  if (post_ms > top) {
    add(cost_level,
        "Post-processing is a top cost. Disable or lower effects, or lower the camera's internal resolution." +
            (effect ? " The costliest is " + effect->name + "." : std::string{}),
        num(post_ms) + " ms P90");
  }
  const double physics_ms = s.group(group_id::physics).p90;
  if (physics_ms > top) {
    add(cost_level, "Physics is a top cost. Use fewer dynamic bodies, let them sleep and use simpler shapes.",
        num(physics_ms) + " ms P90, " + num(s.counter_avg(counter_id::physics_bodies)) + " bodies");
  }
  if (s.present.p50 > t.present_share * s.budget_ms && s.work.p90 + s.present.p90 > s.budget_ms) {
    add(severity::warning,
        std::string{"The GPU is probably the limit. Lower the resolution, overdraw and post effects."} +
            (vsync ? " Vsync is on, so the wait may also be vsync." : ""),
        "present " + num(s.present.p50) + " ms P50 of a " + num(s.budget_ms) + " ms budget");
  }
  const double texture_mb = s.counter(counter_id::texture_bytes) / (1024.0 * 1024.0);
  if (texture_mb > t.texture_budget_mb) {
    add(severity::warning, "Textures use much memory. Use smaller or fewer atlas pages.",
        num(texture_mb) + " MB, budget " + num(t.texture_budget_mb) + " MB");
  }

  std::stable_sort(out.begin(), out.end(), [](const advice& a, const advice& b) { return a.level > b.level; });
  return out;
}

} // namespace bdg::genie::perf
