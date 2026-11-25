// MIT License © 2026 Binary Dice Games
/// @file input_gesture_recognizer.cpp
/// @brief Implements bdg::genie::gesture_recognizer -- see the header's
///        class doc comment for the recognition algorithm's overview.
#include "src/input/input_gesture_recognizer.hpp"

#include <algorithm>
#include <cmath>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

// Fixed v1 thresholds, in the same normalized [0, 1] window/canvas space
// as touch_point -- see the header's class doc comment for the rationale.
constexpr float kTapMaxMovement = 0.02f;
constexpr auto kTapMaxDuration = std::chrono::milliseconds(300);
constexpr auto kLongPressMinDuration = std::chrono::milliseconds(500);
constexpr float kPanStartThreshold = 0.01f;
constexpr float kSwipeMinDistance = 0.15f;
constexpr auto kSwipeMaxDuration = std::chrono::milliseconds(500);
// Below this, a pinch/rotate tick's incremental change is treated as "no
// change" and doesn't re-emit "performed" -- mirrors input_manager.cpp's
// kAxisChangeEpsilon, same rationale (don't spam an event every tick while
// two fingers are held nearly still).
constexpr float kGestureChangeEpsilon = 1e-3f;

float distance(const touch_point& a, const touch_point& b) {
  float dx = a.x - b.x, dy = a.y - b.y;
  return std::sqrt(dx * dx + dy * dy);
}

float angle(const touch_point& a, const touch_point& b) {
  return std::atan2(b.y - a.y, b.x - a.x);
}

} // namespace

void gesture_recognizer::emit(const std::string& gesture_type, const gesture_result& result) {
  gesture_result stored = result;
  stored.changed = true;
  results_[gesture_type] = stored;
}

const gesture_result& gesture_recognizer::state(const std::string& gesture_type) const {
  static const gesture_result kDefault{};
  auto it = results_.find(gesture_type);
  return it != results_.end() ? it->second : kDefault;
}

void gesture_recognizer::update(const std::vector<touch_point>& touches, std::chrono::steady_clock::time_point now) {
  for (auto& [type, result] : results_)
    result.changed = false;

  update_single_touch(touches, now);
  update_pair_touch(touches);
}

void gesture_recognizer::update_single_touch(
    const std::vector<touch_point>& touches, std::chrono::steady_clock::time_point now) {
  // A second finger aborts single-finger candidacy without resolving
  // tap/swipe (spec/12_input/DESIGN.md's "`input_gesture_recognizer.hpp/.cpp`"
  // section: an aborted gesture doesn't fire a synthetic completion) -- only an
  // in-progress pan gets a "canceled".
  if (touches.size() > 1) {
    if (single_) {
      if (single_->pan_started) {
        gesture_result r = state("pan");
        r.phase = "canceled"_key;
        r.delta_x = 0.0f;
        r.delta_y = 0.0f;
        emit("pan", r);
      }
      single_.reset();
    }
    return;
  }

  if (touches.empty()) {
    // The tracked touch (if any) was lifted -- classify tap/swipe from its
    // final total displacement and duration. Not mutually exclusive with
    // "pan" having already fired mid-gesture: pan is real-time drag
    // feedback (fires continuously past a tiny movement threshold), while
    // tap/swipe are a separate summary judgment made only at release --
    // mirrors Android's GestureDetector firing both onScroll (continuous)
    // and onFling (on release) from the same drag.
    if (single_) {
      float total_dx = single_->last_x - single_->start_x;
      float total_dy = single_->last_y - single_->start_y;
      float total_dist = std::sqrt(total_dx * total_dx + total_dy * total_dy);
      auto elapsed = now - single_->start_time;

      if (single_->pan_started) {
        gesture_result r = state("pan");
        r.phase = "canceled"_key;
        r.delta_x = 0.0f;
        r.delta_y = 0.0f;
        emit("pan", r);
      }

      if (!single_->long_press_fired && total_dist < kTapMaxMovement && elapsed <= kTapMaxDuration) {
        gesture_result r;
        r.phase = "performed"_key;
        r.x = single_->start_x;
        r.y = single_->start_y;
        emit("tap", r);
      } else if (total_dist >= kSwipeMinDistance && elapsed <= kSwipeMaxDuration) {
        gesture_result r;
        r.phase = "performed"_key;
        bool horizontal = std::fabs(total_dx) >= std::fabs(total_dy);
        r.direction = horizontal ? (total_dx >= 0.0f ? "right"_key : "left"_key)
                                  : (total_dy >= 0.0f ? "down"_key : "up"_key);
        r.speed = total_dist / std::max(1e-3f, std::chrono::duration<float>(elapsed).count());
        emit("swipe", r);
      }

      single_.reset();
    }
    return;
  }

  // Exactly one touch.
  const touch_point& t = touches[0];

  if (!single_ || single_->id != t.id) {
    // A new single touch started (either the first touch ever, or a
    // different id than whatever was tracked -- e.g. a lift-then-new-touch
    // between ticks with no intervening 0-touch frame observed).
    single_ = single_touch_track{t.id, t.x, t.y, t.x, t.y, now, false, false};
    return;
  }

  float total_dx = t.x - single_->start_x;
  float total_dy = t.y - single_->start_y;
  float total_dist = std::sqrt(total_dx * total_dx + total_dy * total_dy);

  if (single_->pan_started || total_dist >= kPanStartThreshold) {
    gesture_result r;
    r.phase = single_->pan_started ? "performed"_key : "started"_key;
    r.delta_x = t.x - single_->last_x;
    r.delta_y = t.y - single_->last_y;
    r.value_x = total_dx;
    r.value_y = total_dy;
    emit("pan", r);
    single_->pan_started = true;
  } else if (!single_->long_press_fired && now - single_->start_time >= kLongPressMinDuration) {
    // Only fires while genuinely stationary (hasn't crossed the pan
    // threshold) -- checked fresh each tick against total_dist rather than
    // the sticky pan_started flag, since a finger that drifted back near
    // its start position after a brief move should not retroactively
    // count as "still held stationary the whole time".
    gesture_result r;
    r.phase = "performed"_key;
    r.x = single_->start_x;
    r.y = single_->start_y;
    emit("long_press", r);
    single_->long_press_fired = true;
  }

  single_->last_x = t.x;
  single_->last_y = t.y;
}

void gesture_recognizer::update_pair_touch(const std::vector<touch_point>& touches) {
  if (touches.size() != 2) {
    if (pair_) {
      gesture_result pinch = state("pinch");
      pinch.phase = "canceled"_key;
      pinch.delta_scale = 0.0f;
      emit("pinch", pinch);

      gesture_result rotate = state("rotate");
      rotate.phase = "canceled"_key;
      rotate.delta_rotation = 0.0f;
      emit("rotate", rotate);

      pair_.reset();
    }
    return;
  }

  const touch_point& a = touches[0];
  const touch_point& b = touches[1];
  uint64_t id_a = std::min(a.id, b.id);
  uint64_t id_b = std::max(a.id, b.id);
  const touch_point& pa = a.id == id_a ? a : b;
  const touch_point& pb = a.id == id_a ? b : a;

  if (!pair_ || pair_->id_a != id_a || pair_->id_b != id_b) {
    float d = distance(pa, pb);
    float ang = angle(pa, pb);
    pair_ = pair_touch_track{id_a, id_b, d, d, ang, ang};

    gesture_result pinch;
    pinch.phase = "started"_key;
    pinch.scale = 1.0f;
    pinch.delta_scale = 0.0f;
    emit("pinch", pinch);

    gesture_result rotate;
    rotate.phase = "started"_key;
    rotate.rotation = 0.0f;
    rotate.delta_rotation = 0.0f;
    emit("rotate", rotate);
    return;
  }

  float current_distance = distance(pa, pb);
  float current_angle = angle(pa, pb);

  float scale = pair_->start_distance > 0.0f ? current_distance / pair_->start_distance : 1.0f;
  float delta_scale = pair_->last_distance > 0.0f ? current_distance / pair_->last_distance : 1.0f;
  if (std::fabs(delta_scale - 1.0f) >= kGestureChangeEpsilon) {
    gesture_result r;
    r.phase = "performed"_key;
    r.scale = scale;
    r.delta_scale = delta_scale;
    emit("pinch", r);
  }

  float rotation = current_angle - pair_->start_angle;
  float delta_rotation = current_angle - pair_->last_angle;
  if (std::fabs(delta_rotation) >= kGestureChangeEpsilon) {
    gesture_result r;
    r.phase = "performed"_key;
    r.rotation = rotation;
    r.delta_rotation = delta_rotation;
    emit("rotate", r);
  }

  pair_->last_distance = current_distance;
  pair_->last_angle = current_angle;
}

} // namespace bdg::genie
