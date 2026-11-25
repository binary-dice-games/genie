// MIT License © 2026 Binary Dice Games
/**
 * @file input_manager.hpp
 * @brief genie::input_manager -- per-session input resolution engine,
 *        registered as "__GenieInputManager" in the "genie" bison namespace.
 */
#pragma once

#include "src/events/event_manager.hpp"
#include "src/input/input_action_map.hpp"
#include "src/input/input_gesture_recognizer.hpp"
#include "src/math/vec2.hpp"

#include "src/bison/bison_object.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

namespace bdg::genie {

/**
 * @brief One browser-reported touch's down/move/up/cancel state, as
 * ingested via `input_manager::ingest_web_touch_samples()`.
 *
 * A plain, wish-independent struct (not `wish::web_input_event` directly)
 * so `input_manager.hpp` stays buildable with `WISH_ENABLE_WEB=OFF` --
 * mirrors this file's existing "no SDL type visible outside
 * input_manager.cpp" isolation, extended to "no wish-web type visible
 * here either". The web renderer bridge (`genie::web_input_source`,
 * `src/render/web_input_source.hpp`) is what actually depends on
 * `wish::web_input_event`, translating into this type before calling in.
 */
struct web_touch_event {
  uint64_t touch_id = 0;
  float x = 0.0f; ///< Normalized `[0, 1]`, canvas-relative (matches SDL's
                  ///< own `SDL_Finger` convention -- see
                  ///< input_gesture_recognizer.hpp's `touch_point`).
  float y = 0.0f;
  bool down = true; ///< `false` for an up/cancel event (the touch lifted).
};

/// @brief One accelerometer sample, as ingested via
///        `input_manager::ingest_web_motion_sample()` -- same
///        wish-independence rationale as `web_touch_event`.
struct web_motion_sample {
  float accel_x = 0.0f; ///< Meters/second^2, matching SDL3's
  float accel_y = 0.0f; ///< `SDL_SENSOR_ACCEL` convention (and the
  float accel_z = 0.0f; ///< browser's `DeviceMotionEvent.acceleration`).
};

class input_manager;
using input_manager_ptr = std::shared_ptr<input_manager>;

/**
 * @brief Per-session singleton that resolves device input into named
 * actions and fans out their resolved-state changes as events
 * (spec/12_input/DESIGN.md).
 *
 * Registered as `"__GenieInputManager"` in the `"genie"` bison namespace.
 * One instance is created per session (mirrors `asset_manager`/
 * `scene_manager`/`event_manager`/`editor_manager`/`audio_manager`/
 * `physics_manager`) and reachable as `genie::context::input_manager`.
 * Takes the session's `event_manager` and sandboxed `resource_dir` as
 * constructor dependencies (mirroring `audio_manager::instantiate(assets,
 * resource_dir)`'s shape) -- `load_action_maps()` resolves config file
 * paths against `resource_dir`, and resolved action-state changes are
 * published through `event_manager`.
 *
 * **Any number of action maps may be loaded, and any subset enabled at
 * once** (e.g. a "Player" map and a "Menu" map both enabled). Nothing here
 * enforces exclusivity or even action-name uniqueness across maps -- a
 * polling query (`action_pressed()` etc.) for a name present in more than
 * one enabled map resolves to whichever enabled map is visited first, an
 * accepted v1 ambiguity. The same device control may drive bindings in
 * many different actions, in the same map or different ones.
 *
 * **Pimpl.** No SDL type is ever named in this header -- `impl` is an
 * opaque, forward-declared struct defined only in `input_manager.cpp`, the
 * sole translation unit that includes SDL3's keyboard/mouse/gamepad
 * headers. SDL is already a `genie_server` dependency (transitively via
 * `wish_server`, and directly under `sdl3_gpu_renderer`); this is about
 * keeping it out of every other translation unit's include graph, the
 * same reason `audio_manager`/`physics_manager` hide miniaudio/Box2D.
 *
 * **Sampling, not event forwarding.** Raw device state is read each
 * `tick()` via SDL3's global-query APIs (`SDL_GetKeyboardState()`,
 * `SDL_GetMouseState()`, `SDL_GetGamepad*()`), not by receiving forwarded
 * `SDL_Event`s -- this needs no renderer-level plumbing change, since the
 * active renderer's own `poll_events()` already calls `SDL_PollEvent()`
 * once per frame, which pumps the queue these query functions read from.
 * Only the first connected gamepad is sampled in v1 (no per-device
 * `source_id`/local-multiplayer scoping -- see spec/12_input/DESIGN.md's "Known
 * limitations" section).
 *
 * **Session-global, not per-scene.** Unlike `physics_manager::tick(scene&)`/
 * `audio_manager::tick(scene&)`, `tick()` here takes no `scene&` -- device
 * input isn't scoped to any one scene. It is still called once per
 * `Viewport` render (the only per-frame hook genie has today, the same
 * "no separate game tick" limitation physics/audio already accept), and
 * **before** `physics_manager::tick()` so a script reacting to input this
 * frame can still influence this frame's physics step.
 *
 * **Idempotent across multiple same-frame `tick()` calls.** Resolution
 * diffs freshly-sampled device state against the *previous `tick()`
 * call's* resolved action state, not a frame-boundary snapshot -- so a
 * second `tick()` call in the same frame (no `SDL_PollEvent()` ran between
 * them, so the sampled state is unchanged) naturally resolves to "nothing
 * changed" and emits nothing.
 *
 * **Keyboard/mouse/gamepad stay a safe no-op under web.** Under
 * `--renderer web_deferred`, no SDL events subsystem receives real input
 * (no window exists to receive it), so those controls simply sample as
 * false/zero -- mirrors `audio_manager`'s device-less degradation
 * (spec/10_audio/DESIGN.md's "Library: miniaudio" section). **Touch, gesture,
 * and accelerometer are the exception**: they work under both backends.
 * `sdl3_gpu` samples them directly from SDL3's own touch/sensor global-query
 * APIs (same principle as keyboard/mouse/gamepad above); `web_deferred` has no
 * such APIs, so `ingest_web_touch_samples()`/`ingest_web_motion_sample()` let
 * the renderer push browser-reported samples in instead (see those methods' doc
 * comments, and `genie::web_input_source` in `src/render/`, for the
 * renderer-side bridge). Either source ends up in the same `touch0`.."touch3"
 * bindable controls, `accel_x`/`accel_y`/`accel_z` controls, and gesture
 * recognizer (`input_gesture_recognizer.hpp`) -- `resolve_action()` and the
 * gesture recognizer never know which source a given tick's samples came from.
 */
class input_manager : public bison::dynamic {
 public:
  /// @brief Construct a new instance (RMI methods are registered once on
  ///        the prototype by `register_input_manager()`, not here).
  static input_manager_ptr instantiate(event_manager_ptr events, std::filesystem::path resource_dir);

  /// @brief Construct from a bison base object, the session's event
  ///        manager, and its sandboxed resource directory.
  input_manager(bison::dynamic&& base, event_manager_ptr events, std::filesystem::path resource_dir);

  ~input_manager();

  input_manager(const input_manager&) = delete;
  input_manager& operator=(const input_manager&) = delete;

  /**
   * @brief Resolve @p path against `resource_dir`, read it, parse it as
   *        JSON or YAML by extension (`.json` vs `.yaml`/`.yml`), and
   *        `add_action_map()` every parsed map.
   * @param path  Resource-relative path, sandboxed like `asset_manager::load()`.
   * @return The names of the maps that were loaded, in file order.
   * @throws std::runtime_error if @p path escapes the sandbox, can't be
   *         read, has an unrecognized extension, or fails to parse/validate
   *         (see `input_config.hpp`'s error messages).
   */
  std::vector<std::string> load_action_maps(const std::string& path);

  /// @brief Register @p map directly (bypassing file loading), replacing
  ///        any existing map with the same `"name"`. Newly added maps
  ///        start disabled; an existing map's enabled/disabled state is
  ///        unaffected by being replaced.
  void add_action_map(bison::dynamic_ptr map);

  /// @brief Start resolving @p name's actions on every `tick()`/
  ///        `debug_tick()`. A no-op if @p name is unknown or already
  ///        enabled. Several maps may be enabled at once.
  void enable_action_map(const std::string& name);

  /// @brief Stop resolving @p name's actions. Held-button actions do not
  ///        synthesize a release event -- re-enabling the map while the
  ///        control is still held reports a fresh "started" phase on the
  ///        next tick (see `input_manager.cpp`'s resolution algorithm).
  void disable_action_map(const std::string& name);

  /// @brief Whether @p name is currently enabled. `false` if @p name is
  ///        unknown.
  bool is_action_map_enabled(const std::string& name) const;

  /// @brief Resolved pressed state of a `"button"_key` action, as of the
  ///        most recent `tick()`/`debug_tick()` call -- read directly
  ///        rather than via a subscribed event. `false` if @p action_name
  ///        is not found in any currently enabled map.
  bool action_pressed(const std::string& action_name) const;

  /// @brief Resolved value of an `"axis1d"_key` action, as of the most
  ///        recent `tick()`/`debug_tick()` call. `0.0f` if @p action_name
  ///        is not found in any currently enabled map.
  float action_value(const std::string& action_name) const;

  /// @brief Resolved value of an `"axis2d"_key` action, as of the most
  ///        recent `tick()`/`debug_tick()` call. `{0,0}` if @p action_name
  ///        is not found in any currently enabled map.
  vec2 action_value2d(const std::string& action_name) const;

  /**
   * @brief Sample raw device state (keyboard/mouse/gamepad, via SDL3's
   *        global-query APIs), resolve every enabled map's every action,
   *        and publish + dispatch an event to each channel of every action
   *        whose resolved state changed since the last `tick()`/
   *        `debug_tick()` call -- see the class doc comment.
   */
  void tick();

  /**
   * @brief Feed browser-reported touch down/move/up/cancel samples into
   *        this session's active-touch set, applied on the *next*
   *        `tick()` call (see `resolve_and_emit()`'s ordering note on why
   *        this can't write directly into `sample_real_sdl()`'s
   *        clear-then-repopulate maps).
   *
   * A no-op on `sdl3`/`sdl3_gpu` (nothing calls this there -- touch is
   * sampled directly from SDL instead). Safe to call with an empty vector.
   * @param events  Zero or more touch events accumulated since the last
   *                call, in arrival order.
   */
  void ingest_web_touch_samples(const std::vector<web_touch_event>& events);

  /// @brief Feed one browser-reported accelerometer sample, applied on the
  ///        next `tick()` call -- same ordering/no-op-on-SDL rationale as
  ///        `ingest_web_touch_samples()`.
  void ingest_web_motion_sample(const web_motion_sample& sample);

  /// @brief Test-only: set @p control's digital (key/button) state without
  ///        touching real SDL state. @p control is the same name a
  ///        binding's own `"control"` field uses (e.g. `"w"_key`,
  ///        `"mouse_left"_key`, `"button_south"_key`) -- control names are
  ///        unique across every device family, so no device qualifier is
  ///        needed here.
  void debug_set_key_down(bison::key_t control, bool down);

  /// @brief Test-only: set @p control's analog state (a gamepad axis, or
  ///        mouse position) without touching real SDL state.
  void debug_set_axis_value(bison::key_t control, float value);

  /**
   * @brief Test-only: replace the full set of active touch points (for
   *        gesture recognition and the `touch0`.."touch3" bindable
   *        controls) without touching real SDL state or the web ingestion
   *        buffers -- a snapshot, not an incremental event, so a test
   *        calls this once per `debug_tick()` with the complete set of
   *        fingers currently "down".
   */
  void debug_inject_touch_points(const std::vector<touch_point>& touches);

  /**
   * @brief Test-only: advances `debug_tick()`'s fake clock by @p delta,
   *        used for tap/long_press/swipe's elapsed-time thresholds.
   *
   * `debug_tick()` never reads the real `std::chrono::steady_clock` --
   * only this fake clock, which starts at its own epoch and only moves
   * when this is called -- so gesture tests stay fully deterministic (no
   * real-wall-clock flakiness), per this repo's testing-style rules.
   */
  void debug_advance_time(std::chrono::milliseconds delta);

  /**
   * @brief Test-only: resolve + emit exactly like `tick()`, but against
   *        only the state injected via `debug_set_key_down()`/
   *        `debug_set_axis_value()`/`debug_inject_touch_points()` and the
   *        fake clock advanced via `debug_advance_time()` -- never touches
   *        SDL. Mirrors `physics_manager::debug_step()`'s "bypass the real
   *        driver" precedent.
   */
  void debug_tick();

 private:
  event_manager_ptr events_;
  std::filesystem::path resource_dir_;

  struct impl;
  std::unique_ptr<impl> impl_;

  /// @brief Shared tail of `tick()`/`debug_tick()`: resolve every enabled
  ///        map's every action against `impl_`'s current sampled state
  ///        (re-sampling from real SDL first iff @p use_real_sdl), then
  ///        emit + dispatch changed actions.
  void resolve_and_emit(bool use_real_sdl);
};

/**
 * @brief Register `"__GenieInputManager"` in the `"genie"` bison namespace.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_input_manager();

} // namespace bdg::genie
