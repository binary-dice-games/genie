// MIT License © 2026 Binary Dice Games
/// @file particle_manager.cpp
/// @brief Registers and implements the per-session particle spawn/simulate
///        driver.
#include "src/particle/particle_manager.hpp"

#include "src/math/field_vector_view.hpp"
#include "src/particle/particle_emitter_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"

#include <algorithm>
#include <unordered_set>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

// Caps how much wall-clock time one tick() call advances by -- mirrors
// animation_manager's identical kMaxDtSeconds guard.
constexpr float kMaxDtSeconds = 0.25f;

} // namespace

particle_manager_ptr particle_manager::instantiate(event_manager_ptr events) {
  return std::make_shared<particle_manager>(
      dynamic::instantiate("genie"_key, "__GenieParticleManager"_key), std::move(events));
}

particle_manager::particle_manager(dynamic&& base, event_manager_ptr events)
    : dynamic(std::move(base)), events_(std::move(events)) {}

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
  (void)inserted;

  bool playing = emitter.get_as<bool>("playing"_key, true);
  if (playing) {
    track.drained_event_fired = false;

    float spawn_rate = std::max(emitter.get_as<float>("spawn_rate"_key, 10.0f), 0.0f);
    int32_t max_particles = std::max(emitter.get_as<int32_t>("max_particles"_key, 500), 0);
    track.spawn_accumulator += spawn_rate * dt;
    while (track.spawn_accumulator >= 1.0f && static_cast<int32_t>(track.particles.size()) < max_particles) {
      track.spawn_accumulator -= 1.0f;

      transform2d world = obj.world_transform();
      live_particle p;
      p.position = {world.tx, world.ty};
      p.velocity = world.apply_vector({1.0f, 0.0f}).normalized() * emitter.get_as<float>("initial_speed"_key, 0.0f);
      p.age = 0.0f;
      p.life = std::max(emitter.get_as<float>("life"_key, 2.0f), 0.0f);
      p.size = emitter.get_as<float>("size"_key, 8.0f);
      p.tint = as_vector<color4>(emitter["tint"_key]);
      track.particles.push_back(p);
    }
  }

  for (size_t i = 0; i < track.particles.size();) {
    live_particle& p = track.particles[i];
    p.age += dt;
    if (p.age >= p.life) {
      track.particles[i] = track.particles.back();
      track.particles.pop_back();
      continue;
    }
    p.position += p.velocity * dt;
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
    fn(particle_draw_info{p.position, p.size, p.tint});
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
