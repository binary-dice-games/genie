// MIT License © 2026 Binary Dice Games
/// @file particle_manager.cpp
/// @brief Registers and implements the per-session particle spawn/simulate
///        driver.
#include "src/particle/particle_manager.hpp"

#include "src/assets/atlas_asset.hpp"
#include "src/math/curve.hpp"
#include "src/math/field_array_view.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/particle/particle_emitter_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <unordered_set>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

// Caps how much wall-clock time one tick() call advances by -- mirrors
// animation_manager's identical kMaxDtSeconds guard.
constexpr float kMaxDtSeconds = 0.25f;

constexpr float kPi = 3.14159265358979323846f;

// Rotates a (unit or non-unit) direction vector by angle_degrees, used to
// spread a spawned particle's direction around the emitter's local +X --
// deliberately kept as a small local helper rather than a general-purpose
// vec2::rotated() method, since nothing else in genie_math needs vector
// rotation yet.
vec2 rotate_direction(vec2 dir, float angle_degrees) {
  float angle_rad = angle_degrees * (kPi / 180.0f);
  float cos_a = std::cos(angle_rad);
  float sin_a = std::sin(angle_rad);
  return {dir.x * cos_a - dir.y * sin_a, dir.x * sin_a + dir.y * cos_a};
}

} // namespace

particle_manager_ptr particle_manager::instantiate(event_manager_ptr events, asset_manager_ptr assets) {
  return std::make_shared<particle_manager>(
      dynamic::instantiate("genie"_key, "__GenieParticleManager"_key), std::move(events), std::move(assets));
}

particle_manager::particle_manager(dynamic&& base, event_manager_ptr events, asset_manager_ptr assets)
    : dynamic(std::move(base)), events_(std::move(events)), assets_(std::move(assets)) {}

void particle_manager::fire_drained_event(object& obj, key_t id) {
  // Direct bison method call -- an object "registers" for this purely by
  // having a method of that name reachable through findMethod(), the same
  // convention animation_manager::fire_event() follows.
  if (obj.findMethod("on_particle_burst_complete"_key))
    obj.call("on_particle_burst_complete"_key, dynamic{});

  if (events_)
    events_->send("particle_burst_complete"_key, id, dynamic_ptr{key_t{0U}, {}});
}

void particle_manager::advance(key_t id, object& obj, particle_emitter_component& emitter, float dt) {
  auto [it, inserted] = tracks_.try_emplace(id);
  emitter_track& track = it->second;
  if (inserted) {
    // Seeded from the emitter object's own stable id, so repeated
    // debug_step() runs against the same object id reproduce the identical
    // spawn sequence -- see emitter_track::rng's doc comment.
    track.rng = seeded_rng(id.id);
  }

  bool playing = emitter.get_as<bool>("playing"_key, true);
  if (playing) {
    track.drained_event_fired = false;

    float spawn_rate = std::max(emitter.get_as<float>("spawn_rate"_key, 10.0f), 0.0f);
    int32_t max_particles = std::max(emitter.get_as<int32_t>("max_particles"_key, 500), 0);
    track.spawn_accumulator += spawn_rate * dt;
    while (track.spawn_accumulator >= 1.0f && static_cast<int32_t>(track.particles.size()) < max_particles) {
      track.spawn_accumulator -= 1.0f;

      transform2d world = obj.world_transform();
      vec2 base_dir = world.apply_vector({1.0f, 0.0f}).normalized();
      float spread = emitter.get_as<float>("initial_direction_spread_degrees"_key, 0.0f);
      vec2 dir = spread != 0.0f ? rotate_direction(base_dir, track.rng.next_float(-spread * 0.5f, spread * 0.5f))
                                 : base_dir;
      float speed = track.rng.next(as_vector<vec2>(emitter["initial_speed"_key]));

      // One shared f interpolates all four tint channels together, rather
      // than four independent draws -- keeps tint_min/tint_max a meaningful
      // line through color space (see the field's doc comment).
      float tint_f = track.rng.next_float(0.0f, 1.0f);
      color4 tint_min = as_vector<color4>(emitter["tint_min"_key]);
      color4 tint_max = as_vector<color4>(emitter["tint_max"_key]);

      live_particle p;
      p.position = {world.tx, world.ty};
      p.velocity = dir * speed;
      p.age = 0.0f;
      p.life = std::max(track.rng.next(as_vector<vec2>(emitter["life"_key])), 0.0f);
      p.size = track.rng.next(as_vector<vec2>(emitter["size"_key]));
      p.base_tint = tint_min + (tint_max - tint_min) * tint_f;
      p.display_tint = p.base_tint; // Refined below by tint_curve once age advances.
      track.particles.push_back(p);
    }
  }

  // Resolved once per emitter per tick (not per particle): the frame-name
  // list a non-empty "sprite_animation" indexes into. Doesn't depend on any
  // particle's own age, only on the emitter's static config, so hoisting it
  // out of the aging loop below avoids a redundant atlas lookup per particle.
  std::vector<std::string> frames;
  std::string sprite_animation = emitter.get_as<std::string>("sprite_animation"_key, "");
  if (!sprite_animation.empty() && assets_) {
    if (atlas_asset* atlas = emitter.resolved_atlas(*assets_))
      frames = atlas->animation_frame_names(emitter.base_name(), sprite_animation);
  }
  float_curve frame_curve(as_array<vec2>(emitter["frame_curve"_key]), curve_interpolation::step);
  color4_curve tint_curve(as_array<color_curve_key>(emitter["tint_curve"_key]), curve_interpolation::linear);

  for (size_t i = 0; i < track.particles.size();) {
    live_particle& p = track.particles[i];
    p.age += dt;
    if (p.age >= p.life) {
      track.particles[i] = track.particles.back();
      track.particles.pop_back();
      continue;
    }
    p.position += p.velocity * dt;
    p.display_tint = p.base_tint * tint_curve.evaluate_or_identity(p.age);
    if (frames.empty()) {
      p.sprite_frame_name.clear();
    } else {
      auto frame_count = static_cast<int32_t>(frames.size());
      int32_t idx = std::clamp(static_cast<int32_t>(std::floor(frame_curve.evaluate(p.age))), 0, frame_count - 1);
      p.sprite_frame_name = frames[static_cast<size_t>(idx)];
    }
    ++i;
  }

  if (!playing && track.particles.empty() && !track.drained_event_fired) {
    track.drained_event_fired = true;
    fire_drained_event(obj, id);
  }
}

void particle_manager::step_scene(scene& sc, float dt) {
  std::unordered_set<key_t, key_t, key_t> seen_ids;
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    if (!lyr.get_as<bool>("visible"_key, true))
      return;
    lyr.for_each_descendant([&](object& obj) {
      auto* emitter =
          dynamic_cast<particle_emitter_component*>(obj.find_component("ParticleEmitterComponent"_key));
      if (!emitter)
        return;
      key_t id = obj.get_as<key_t>("id"_key, key_t{0U});
      seen_ids.insert(id);
      advance(id, obj, *emitter, dt);
    });
  });

  // Evict anything tracked from a previous tick that this tick's fresh walk
  // didn't visit (object removed from the scene, or its
  // ParticleEmitterComponent detached) -- mirrors
  // animation_manager::step_scene()'s identical self-healing eviction.
  for (auto it = tracks_.begin(); it != tracks_.end();) {
    if (!seen_ids.count(it->first))
      it = tracks_.erase(it);
    else
      ++it;
  }

  if (events_)
    events_->dispatch({"particle_burst_complete"_key});
}

void particle_manager::tick(scene& sc) {
  auto now = std::chrono::steady_clock::now();
  float dt = 0.0f;
  if (has_last_tick_)
    dt = std::chrono::duration<float>(now - last_tick_).count();
  last_tick_ = now;
  has_last_tick_ = true;
  dt = std::clamp(dt, 0.0f, kMaxDtSeconds);

  step_scene(sc, dt);
}

void particle_manager::debug_step(scene& sc, float dt_seconds) {
  step_scene(sc, dt_seconds);
}

void particle_manager::for_each_live_particle(
    key_t emitter_object_id, const std::function<void(const particle_draw_info&)>& fn) const {
  auto it = tracks_.find(emitter_object_id);
  if (it == tracks_.end())
    return;
  for (const live_particle& p : it->second.particles)
    fn(particle_draw_info{p.position, p.size, p.display_tint, p.sprite_frame_name});
}

std::size_t particle_manager::debug_live_particle_count(key_t emitter_object_id) const {
  auto it = tracks_.find(emitter_object_id);
  return it == tracks_.end() ? 0 : it->second.particles.size();
}

void register_particle_manager() {
  auto proto = dynamic_ptr{"__GenieParticleManager"_key, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Particle Manager"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Per-session driver of every particle_emitter_component's live particle pool: "
                        "spawns particles at each emitter's spawn rate, simulates their motion, and "
                        "publishes particle_burst_complete (event_manager) plus "
                        "on_particle_burst_complete (bison method calling) when a paused emitter's "
                        "pool fully drains."));
  dynamic::addClass("genie"_key, std::move(proto));
}

} // namespace bdg::genie
