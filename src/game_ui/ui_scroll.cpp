// MIT License © 2026 Binary Dice Games
/**
 * @file ui_scroll.cpp
 * @brief Scroll view physics (spec/44_game_ui/DESIGN.md section 6.8).
 */
#include "src/game_ui/ui_scroll.hpp"

#include <algorithm>
#include <cmath>

namespace bdg::genie::ui {

float scroll_range::overshoot(float offset) const {
  if (offset < lo)
    return offset - lo;
  if (offset > hi)
    return offset - hi;
  return 0.0f;
}

float scroll_range::clamp(float offset) const {
  return std::clamp(offset, lo, hi);
}

scroll_range scroll_range_of(float view_min, float view_max, float content_min, float content_max) {
  const float start = view_min - content_min; // the content's start at the viewport's start
  if (content_max - content_min <= view_max - view_min)
    return {start, start};
  return {view_max - content_max, start};
}

float rubber_delta(float overshoot, float view_size) {
  if (view_size <= 0.0f)
    return 0.0f;
  const float k = 1.0f - 1.0f / ((std::fabs(overshoot) * 0.55f / view_size) + 1.0f);
  return k * view_size * (overshoot < 0.0f ? -1.0f : 1.0f);
}

float elastic_step(float offset, const scroll_range& range, float elasticity, float dt) {
  const float target = range.clamp(offset);
  const float gap = offset - target;
  if (std::fabs(gap) < 0.01f)
    return target;
  const float k = std::exp(-dt / std::max(elasticity, 1e-3f));
  const float next = target + gap * k;
  return std::fabs(next - target) < 0.01f ? target : next;
}

void inertia_step(float& offset, float& velocity, float deceleration_rate, float dt) {
  if (velocity == 0.0f)
    return;
  offset += velocity * dt;
  velocity *= std::pow(std::clamp(deceleration_rate, 0.0f, 1.0f), dt);
  if (std::fabs(velocity) < 1.0f)
    velocity = 0.0f;
}

float normalized_of(float offset, const scroll_range& range) {
  const float span = range.hi - range.lo;
  return span > 0.0f ? std::clamp((offset - range.lo) / span, 0.0f, 1.0f) : 0.0f;
}

float offset_of(float t, const scroll_range& range) {
  return range.lo + (range.hi - range.lo) * std::clamp(t, 0.0f, 1.0f);
}

float reveal_delta(float view_min, float view_max, float item_min, float item_max) {
  if (item_min < view_min || item_max - item_min > view_max - view_min)
    return view_min - item_min;
  if (item_max > view_max)
    return view_max - item_max;
  return 0.0f;
}

} // namespace bdg::genie::ui
