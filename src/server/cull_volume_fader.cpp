// MIT License © 2026 Binary Dice Games
/// @file cull_volume_fader.cpp
#include "src/server/cull_volume_fader.hpp"

#include "src/scene/cull_volume_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"

#include <algorithm>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

void advance(cull_volume_component& volume, float dt) {
  cull_fade& fade = volume.fade();
  const float target = volume.in_effect() ? 1.0f : 0.0f;
  if (!fade.seen) {
    fade = {};
    fade.seen = true;
    fade.weight = target;
    return;
  }
  // The one-off time ends with its change, also when "enabled" was written
  // back since.
  if (fade.once_time >= 0.0f && fade.once_enabled != volume.enabled())
    fade.once_time = -1.0f;
  if (fade.weight != target) {
    const float seconds = fade.once_time >= 0.0f ? fade.once_time : volume.fade_time();
    const float step = seconds > 0.0f ? dt / seconds : 1.0f;
    fade.weight = target > fade.weight ? std::min(fade.weight + step, target) : std::max(fade.weight - step, target);
  }
  if (fade.weight == target)
    fade.once_time = -1.0f;
}

template <class Fn>
void for_each_volume(scene& sc, Fn&& fn) {
  // Not scene::for_each_component(): volumes on hidden layers count too.
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    lyr.for_each_component<cull_volume_component>(
        "CullVolumeComponent"_key, [&](object&, cull_volume_component& v) { fn(v); });
  });
}

} // namespace

void cull_volume_fader::tick(scene& sc) {
  const auto now = std::chrono::steady_clock::now();
  float dt = preroll_;
  if (last_tick_)
    dt = std::clamp(std::chrono::duration<float>(now - *last_tick_).count(), 0.0f, 0.25f);
  preroll_ = 0.0f;
  last_tick_ = now;
  tick(sc, scaled_dt(time_, dt));
}

void cull_volume_fader::tick(scene& sc, float dt) {
  for_each_volume(sc, [dt](cull_volume_component& v) { advance(v, dt); });
}

void cull_volume_fader::reset_clock(float preroll) {
  last_tick_.reset();
  preroll_ = preroll;
}

void cull_volume_fader::reset(scene& sc) {
  for_each_volume(sc, [](cull_volume_component& v) { v.fade() = {}; });
}

} // namespace bdg::genie
