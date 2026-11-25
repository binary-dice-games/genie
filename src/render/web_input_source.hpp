// MIT License © 2026 Binary Dice Games
/**
 * @file web_input_source.hpp
 * @brief genie::web_input_source -- a small, genie-owned interface for a
 *        renderer backend that receives touch/accelerometer samples
 *        out-of-band from ImGui's own `io` (a browser's raw touch events
 *        and `devicemotion` samples, not modeled as ImGui mouse input).
 */
#pragma once

#include "src/input/input_manager.hpp"

#include <optional>
#include <vector>

namespace bdg::genie {

/**
 * @brief Implemented by a renderer backend that can supply browser-
 * reported touch/accelerometer samples to `input_manager`
 * (spec/12_input/DESIGN.md's "Wiring" section).
 *
 * Mirrors `deferred_capable_renderer`'s "small genie-owned interface,
 * `dynamic_cast` at the call site" pattern (see that file's own doc
 * comment): `web_deferred_renderer` implements this; `sdl3_gpu_renderer`
 * does not (it feeds `input_manager` by sampling SDL3's own touch/sensor
 * global-query APIs directly instead -- see `input_manager.cpp`), so a
 * `dynamic_cast<web_input_source*>(&r)` at `genie_ui_renderer.cpp`'s
 * `input_manager->tick()` call sites naturally no-ops there.
 *
 * Returns genie's own plain `web_touch_event`/`web_motion_sample` types
 * (`input_manager.hpp`), not `wish::web_input_event` -- the implementing
 * renderer (which already depends on `wish::web_input_event` to decode the
 * wire protocol) does that translation, keeping `input_manager.hpp`
 * buildable with `WISH_ENABLE_WEB=OFF`.
 */
class web_input_source {
 public:
  virtual ~web_input_source() = default;

  /// @brief Every touch down/move/up/cancel sample accumulated since the
  ///        last call, in arrival order; empty if none arrived. Draining
  ///        (not peeking) -- a second call before the next frame's samples
  ///        arrive returns empty.
  virtual std::vector<web_touch_event> poll_touch_samples() = 0;

  /// @brief The most recent accelerometer sample accumulated since the
  ///        last call, if any; `std::nullopt` if none arrived. Draining,
  ///        same as `poll_touch_samples()`.
  virtual std::optional<web_motion_sample> poll_motion_sample() = 0;
};

} // namespace bdg::genie
