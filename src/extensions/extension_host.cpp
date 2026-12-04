// MIT License © 2026 Binary Dice Games
/// @file extension_host.cpp
/// @brief Per-session extension dispatch.
#include "src/extensions/extension_host.hpp"

#include "src/scene/scene.hpp"

#include <algorithm>

namespace bdg::genie {

using extension_registry::guarded;
using extension_registry::installed;

void extension_host::session_created(context& ctx) {
  for (const auto& ext : installed())
    guarded(*ext, "on_session_created", [&] { ext->on_session_created(ctx); });
}

void extension_host::session_destroyed(context& ctx) {
  stop_scene(ctx);
  for (const auto& ext : installed())
    guarded(*ext, "on_session_destroyed", [&] { ext->on_session_destroyed(ctx); });
  state_.clear();
}

void extension_host::tick(context& ctx, const std::shared_ptr<scene>& sc) {
  const auto now = std::chrono::steady_clock::now();
  float dt = 0.0f;
  if (preroll_ >= 0.0f) {
    dt = preroll_;
    preroll_ = -1.0f;
  } else if (clock_started_) {
    dt = std::chrono::duration<float>(now - last_tick_).count();
  }
  clock_started_ = true;
  last_tick_ = now;
  debug_step(ctx, sc, dt);
}

void extension_host::debug_step(context& ctx, const std::shared_ptr<scene>& sc, float dt_seconds) {
  if (!sc)
    return;
  if (started_ && started_scene_.lock() != sc)
    stop_scene(ctx);
  const auto list = installed();
  if (!started_) {
    started_ = true;
    started_scene_ = sc;
    for (const auto& ext : list)
      guarded(*ext, "on_scene_start", [&] { ext->on_scene_start(ctx, *sc); });
  }
  const float dt = std::min(dt_seconds, kMaxDtSeconds);
  for (const auto& ext : list)
    guarded(*ext, "on_tick", [&] { ext->on_tick(ctx, *sc, dt); });
}

void extension_host::stop_scene(context& ctx) {
  if (!started_)
    return;
  started_ = false;
  started_scene_.reset();
  for (const auto& ext : installed())
    guarded(*ext, "on_scene_stop", [&] { ext->on_scene_stop(ctx); });
}

} // namespace bdg::genie
