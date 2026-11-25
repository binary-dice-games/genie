// MIT License © 2026 Binary Dice Games
/**
 * @file input_gesture_recognizer.hpp
 * @brief genie::gesture_recognizer -- stateful tap/long_press/pan/swipe/
 *        pinch/rotate recognition over a per-tick multitouch sample list
 *        (spec/12_input/DESIGN.md's "`input_gesture_recognizer.hpp/.cpp`"
 *        section).
 */
#pragma once

#include "src/bison/bison_object.hpp"

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace bdg::genie {

/// @brief One active touch's position, in normalized `[0, 1]` window/canvas
///        coordinates -- matches SDL3's own `SDL_Finger` convention, so
///        `input_manager`'s SDL sampling path needs no pixel/window-size
///        conversion; the web ingestion path normalizes by canvas size
///        client-side instead (see input_manager.hpp's ingest methods).
/// @a id  A stable identifier for one finger's whole down-move*-up
///        lifetime (an SDL `SDL_FingerID`, or a browser `Touch.identifier`
///        widened to 64 bits) -- never reused across slots this
///        recognizer already assigned, unlike `input_manager`'s bindable
///        `touch0`.."touch3" slot indices, which are.
struct touch_point {
  uint64_t id = 0;
  float x = 0.0f;
  float y = 0.0f;
};

/**
 * @brief One gesture type's freshly recognized state, as of the most
 * recent `gesture_recognizer::update()` call.
 *
 * Mirrors `input_manager::impl::resolved_state`'s "one struct, fields
 * meaningful only for the kind that produced them" convention -- only the
 * fields documented for a given gesture type are populated; the rest stay
 * at their default.
 */
struct gesture_result {
  /**
   * @brief Whether a new event exists to emit for this gesture type this
   * tick (`"started"`/`"performed"`/`"canceled"`).
   *
   * Distinct from comparing the payload fields to their previous values:
   * two identical taps at the same position must both emit, so
   * `input_manager::resolve_and_emit()` reads this flag directly to decide
   * whether to emit, rather than diffing the fields below the way
   * button/axis1d/axis2d resolution does -- `gesture_recognizer::update()`
   * resets it to `false` for every gesture type at the start of each call
   * and sets it back to `true` only where a fresh event actually fired.
   */
  bool changed = false;
  bison::key_t phase{}; ///< `"started"_key` / `"performed"_key` / `"canceled"_key`.

  float x = 0.0f, y = 0.0f;             ///< tap, long_press: touch position.
  float delta_x = 0.0f, delta_y = 0.0f; ///< pan: this-tick movement.
  float value_x = 0.0f, value_y = 0.0f; ///< pan: cumulative movement since "started".
  bison::key_t direction{};             ///< swipe: `"up"_key`/`"down"_key`/`"left"_key`/`"right"_key`.
  float speed = 0.0f;                   ///< swipe: normalized distance / seconds elapsed.
  float scale = 1.0f, delta_scale = 0.0f;       ///< pinch: cumulative-since-start / this-tick ratio.
  float rotation = 0.0f, delta_rotation = 0.0f; ///< rotate: cumulative-since-start / this-tick, radians.
};

/**
 * @brief Recognizes tap/long_press/pan/swipe/pinch/rotate gestures from a
 * per-tick list of active touch points -- pure logic, no SDL/web
 * dependency (mirrors `input_controls.hpp`'s isolation), consumed by
 * `input_manager`'s `"gesture"`-kind action resolution.
 *
 * **Single-finger gestures** (tap, long_press, swipe, pan) are recognized
 * from exactly one active touch; a second finger going down aborts
 * whatever single-finger candidate was in progress (emitting a `"pan"`
 * `"canceled"` if a pan had started; a still-pending tap/swipe/long_press
 * candidate is simply dropped, not emitted) and hands off to two-finger
 * recognition.
 *
 * **Two-finger gestures** (pinch, rotate) are recognized concurrently from
 * the same touch pair for as long as exactly two touches remain active
 * (whichever two happen to be down -- a third finger is ignored, not
 * tracked). `scale`/`rotation` are cumulative since the pair's `"started"`
 * tick; `delta_scale`/`delta_rotation` are this tick's incremental change,
 * for callers that want to apply a per-frame multiplicative zoom/rotation
 * rather than recomputing from the cumulative value every tick.
 *
 * Fixed v1 thresholds (not user-configurable -- see spec/12_input/DESIGN.md's
 * "`input_gesture_recognizer.hpp/.cpp`" section): tap ≤300ms & <2% of screen
 * movement; long_press ≥500ms stationary; swipe ≤500ms & ≥15% of screen
 * distance; pan engages past a 1% drag threshold. All distances are in the same
 * normalized `[0, 1]` space as `touch_point`, so these thresholds are
 * resolution/DPI-independent but not aspect-ratio-aware (a diagonal move's
 * threshold isn't corrected for a non-square viewport -- an accepted v1
 * simplification, same spirit as axis2d's own undocumented
 * diagonal-normalization gap).
 */
class gesture_recognizer {
 public:
  /**
   * @brief Recompute every gesture type's state from @p touches (the
   *        currently active touch points, any device/source) and @p now.
   *
   * Must be called at most once per tick: calling it twice with the same
   * @p touches and an unchanged @p now would double-count elapsed-time-based
   * recognition (long_press, tap/swipe duration).
   */
  void update(const std::vector<touch_point>& touches, std::chrono::steady_clock::time_point now);

  /**
   * @brief The most recently computed state for @p gesture_type (one of
   *        `"tap"`, `"long_press"`, `"pan"`, `"swipe"`, `"pinch"`,
   *        `"rotate"`).
   * @return A default-constructed (`changed == false`) result for an
   *         unrecognized @p gesture_type.
   */
  const gesture_result& state(const std::string& gesture_type) const;

 private:
  struct single_touch_track {
    uint64_t id = 0;
    float start_x = 0.0f, start_y = 0.0f;
    float last_x = 0.0f, last_y = 0.0f;
    std::chrono::steady_clock::time_point start_time;
    bool pan_started = false;
    bool long_press_fired = false;
  };

  struct pair_touch_track {
    uint64_t id_a = 0, id_b = 0;
    float start_distance = 1.0f;
    float last_distance = 1.0f;
    float start_angle = 0.0f;
    float last_angle = 0.0f;
  };

  std::optional<single_touch_track> single_;
  std::optional<pair_touch_track> pair_;

  // Latest result per gesture type (matches the "gesture" device's control
  // table in input_controls.hpp) -- persists cumulative fields (scale,
  // rotation, value_x/value_y) across ticks even when nothing new fired,
  // so a caller reading state() mid-gesture (not just the tick it changed)
  // still sees the current cumulative value. update() resets every
  // entry's `changed` to false at the top of each call; emit() sets it
  // back to true only for the gesture type(s) with a fresh event.
  std::unordered_map<std::string, gesture_result> results_;

  void emit(const std::string& gesture_type, const gesture_result& result);
  void update_single_touch(const std::vector<touch_point>& touches, std::chrono::steady_clock::time_point now);
  void update_pair_touch(const std::vector<touch_point>& touches);
};

} // namespace bdg::genie
