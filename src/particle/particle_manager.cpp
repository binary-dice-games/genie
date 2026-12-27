// MIT License © 2026 Binary Dice Games
/// @file particle_manager.cpp
/// @brief Registers and implements the per-session particle spawn/simulate
///        driver.
#include "src/particle/particle_manager.hpp"

#include "src/assets/atlas_asset.hpp"
#include "src/math/curve.hpp"
#include "src/math/field_array_view.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/particle/particle_attractor_component.hpp"
#include "src/particle/particle_emitter_component.hpp"
#include "src/particle/particle_force_field_component.hpp"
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

// The closest point to p on segment [a, b] -- used to find a Line-shape
// attractor's pull target, which is the segment, not just its start point.
vec2 closest_point_on_segment(vec2 a, vec2 b, vec2 p) {
  vec2 ab = b - a;
  float len_sq = ab.dot(ab);
  if (len_sq < 1e-9f)
    return a;
  float t = std::clamp((p - a).dot(ab) / len_sq, 0.0f, 1.0f);
  return a + ab * t;
}

} // namespace

particle_manager_ptr particle_manager::instantiate(
    event_manager_ptr events, asset_manager_ptr assets, physics_manager_ptr physics) {
  return std::make_shared<particle_manager>(dynamic::instantiate("genie"_key, "__GenieParticleManager"_key),
      std::move(events), std::move(assets), std::move(physics));
}

particle_manager::particle_manager(
    dynamic&& base, event_manager_ptr events, asset_manager_ptr assets, physics_manager_ptr physics)
    : dynamic(std::move(base)),
      events_(std::move(events)),
      assets_(std::move(assets)),
      physics_(std::move(physics)) {}

void particle_manager::fire_drained_event(object& obj, key_t id) {
  // Direct bison method call -- an object "registers" for this purely by
  // having a method of that name reachable through findMethod(), the same
  // convention animation_manager::fire_event() follows.
  if (obj.findMethod("on_particle_burst_complete"_key))
    obj.call("on_particle_burst_complete"_key, dynamic{});

  if (events_)
    events_->send("particle_burst_complete"_key, id, dynamic_ptr{key_t{0U}, {}});
}

void particle_manager::advance(key_t id, object& obj, particle_emitter_component& emitter, float dt, scene& sc,
    const std::vector<live_attractor>& attractors, const std::vector<live_wind>& winds) {
  auto [it, inserted] = tracks_.try_emplace(id);
  emitter_track& track = it->second;
  if (inserted) {
    // Seeded from the emitter object's own stable id, so repeated
    // debug_step() runs against the same object id reproduce the identical
    // spawn sequence -- see emitter_track::rng's doc comment.
    track.rng = seeded_rng(id.id);
  }

  bool playing = emitter.playing();
  if (playing) {
    track.drained_event_fired = false;

    float spawn_rate = std::max(emitter.spawn_rate(), 0.0f);
    int32_t max_particles = std::max(emitter.max_particles(), 0);
    track.spawn_accumulator += spawn_rate * dt;
    while (track.spawn_accumulator >= 1.0f && static_cast<int32_t>(track.particles.size()) < max_particles) {
      track.spawn_accumulator -= 1.0f;

      transform2d world = obj.world_transform();
      vec2 base_dir = world.apply_vector({1.0f, 0.0f}).normalized();
      float spread = emitter.initial_direction_spread_degrees();
      vec2 dir = spread != 0.0f ? rotate_direction(base_dir, track.rng.next_float(-spread * 0.5f, spread * 0.5f))
                                 : base_dir;
      float speed = track.rng.next(emitter.initial_speed());

      // One shared f interpolates all four tint channels together, rather
      // than four independent draws -- keeps tint_min/tint_max a meaningful
      // line through color space (see the field's doc comment).
      float tint_f = track.rng.next_float(0.0f, 1.0f);
      color4 tint_min = emitter.tint_min();
      color4 tint_max = emitter.tint_max();

      live_particle p;
      p.position = {world.tx, world.ty};
      p.velocity = dir * speed;
      p.age = 0.0f;
      p.life = std::max(track.rng.next(emitter.life()), 0.0f);
      p.size = track.rng.next(emitter.size());
      p.base_tint = tint_min + (tint_max - tint_min) * tint_f;
      p.display_tint = p.base_tint; // Refined below by tint_curve once age advances.
      track.particles.push_back(p);
    }
  }

  // Resolved once per emitter per tick (not per particle): the number
  // of frames "frame_curve" chooses from. Doesn't depend on any
  // particle's own age, only on the emitter's static config, so hoisting it
  // out of the aging loop below avoids a redundant atlas lookup per particle.
  const int32_t frame_count = assets_ ? emitter.source(*assets_).frame_count() : 0;
  float_curve frame_curve(emitter.frame_curve(), curve_interpolation::step);
  color4_curve tint_curve(emitter.tint_curve(), curve_interpolation::linear);

  // Bounds/collision config, read once per emitter per tick like the curves
  // above, not per particle.
  rect bounds = emitter.bounds();
  key_t bounds_mode = emitter.bounds_mode();
  bool collide_with_geometry = emitter.collide_with_geometry();
  float collision_bounce = emitter.collision_bounce();

  // The survivors are moved down, not swapped with the last: they stay in the
  // order they were born, which is the order they are drawn in (spec/66
  // REN-7).
  size_t kept = 0;
  std::optional<rect> drawn;
  for (size_t i = 0; i < track.particles.size(); ++i) {
    live_particle& p = track.particles[i];
    p.age += dt;
    if (p.age >= p.life)
      continue;
    // Attractor/wind forces (spec/19_particles/DESIGN.md's "Force application"
    // section): summed into one acceleration, then integrated into velocity
    // before position, exactly the semi-implicit Euler order
    // rigidbody_component's own Box2D-driven motion already uses elsewhere in
    // the engine.
    vec2 accel{0.0f, 0.0f};
    for (const live_attractor& a : attractors) {
      vec2 target = a.is_line ? closest_point_on_segment(a.point, a.line_end, p.position) : a.point;
      vec2 to_target = target - p.position;
      float dist = to_target.length();
      if (dist > 1e-6f && a.falloff_radius > 0.0f)
        accel += (to_target / dist) * (a.strength * std::clamp(1.0f - dist / a.falloff_radius, 0.0f, 1.0f));
    }
    for (const live_wind& w : winds) {
      vec2 jitter = w.turbulence != 0.0f
          ? vec2{track.rng.next_float(-1.0f, 1.0f), track.rng.next_float(-1.0f, 1.0f)} * w.turbulence
          : vec2{0.0f, 0.0f};
      accel += w.direction * w.strength + jitter;
    }
    p.velocity += accel * dt;

    p.position += p.velocity * dt;

    // Collision runs before bounds so a bounce this tick still gets
    // clamped/killed the same tick if it also crosses the bounds edge.
    // Query radius uses the particle's own half-size as a reasonable
    // visual-footprint approximation. See physics_manager::
    // query_static_overlap()'s doc comment for the one-frame-lag caveat
    // (this tick's query reads last tick's Box2D state).
    if (collide_with_geometry && physics_) {
      vec2 body_center;
      if (physics_->query_static_overlap(sc, p.position, p.size * 0.5f, body_center)) {
        vec2 n = p.position - body_center;
        float len = n.length();
        if (len > 1e-6f) {
          n = n / len;
          p.velocity = (p.velocity - n * (2.0f * p.velocity.dot(n))) * collision_bounce;
        }
      }
    }

    if (bounds_mode.id == "Kill"_key.id) {
      if (!bounds.contains(p.position))
        continue;
    } else { // "Clamp"_key
      if (p.position.x < bounds.min.x) {
        p.position.x = bounds.min.x;
        p.velocity.x = std::max(p.velocity.x, 0.0f);
      }
      if (p.position.x > bounds.max.x) {
        p.position.x = bounds.max.x;
        p.velocity.x = std::min(p.velocity.x, 0.0f);
      }
      if (p.position.y < bounds.min.y) {
        p.position.y = bounds.min.y;
        p.velocity.y = std::max(p.velocity.y, 0.0f);
      }
      if (p.position.y > bounds.max.y) {
        p.position.y = bounds.max.y;
        p.velocity.y = std::min(p.velocity.y, 0.0f);
      }
    }

    p.display_tint = p.base_tint * tint_curve.evaluate_or_identity(p.age);
    p.frame = frame_count > 1
        ? std::clamp(static_cast<int32_t>(std::floor(frame_curve.evaluate(p.age))), 0, frame_count - 1)
        : 0;
    const float half = p.size * 0.5f;
    const rect quad{{p.position.x - half, p.position.y - half}, {p.position.x + half, p.position.y + half}};
    if (!drawn)
      drawn = quad;
    drawn->min = {std::min(drawn->min.x, quad.min.x), std::min(drawn->min.y, quad.min.y)};
    drawn->max = {std::max(drawn->max.x, quad.max.x), std::max(drawn->max.y, quad.max.y)};
    if (kept != i)
      track.particles[kept] = p;
    ++kept;
  }
  track.particles.resize(kept);
  track.drawn = drawn;

  if (!playing && track.particles.empty() && !track.drained_event_fired) {
    track.drained_event_fired = true;
    fire_drained_event(obj, id);
  }
}

void particle_manager::step_scene(scene& sc, float dt) {
  // Pass 1: collect every live attractor/force-field in the scene, once,
  // before touching any emitter -- these components carry no state of
  // their own (see their doc comments), so nothing needs tracking across
  // ticks; a plain local vector, rebuilt fresh every step_scene() call, is
  // enough. An attractor/force field may live on any object, not
  // necessarily an emitter's own object, so this must be a separate,
  // scene-wide query (one scene::for_each_component() call per type) rather
  // than something read off each emitter's object.
  std::vector<live_attractor> attractors;
  std::vector<live_wind> winds;
  sc.for_each_component<particle_attractor_component>(
      "ParticleAttractorComponent"_key, [&](layer&, object& obj, particle_attractor_component& att) {
        transform2d world = obj.world_transform();
        live_attractor a;
        a.point = {world.tx, world.ty};
        a.strength = att.strength();
        a.falloff_radius = std::max(att.falloff_radius(), 0.0f);
        a.is_line = att.shape().id == "Line"_key.id;
        if (a.is_line) {
          float length = att.length();
          a.line_end = a.point + world.apply_vector({1.0f, 0.0f}).normalized() * length;
        }
        attractors.push_back(a);
      });
  sc.for_each_component<particle_force_field_component>(
      "ParticleForceFieldComponent"_key, [&](layer&, object&, particle_force_field_component& wind) {
        live_wind w;
        w.direction = wind.direction().normalized();
        w.strength = wind.strength();
        w.turbulence = wind.turbulence();
        winds.push_back(w);
      });

  std::unordered_set<key_t, key_t, key_t> seen_ids;
  sc.for_each_component<particle_emitter_component>(
      "ParticleEmitterComponent"_key, [&](layer&, object& obj, particle_emitter_component& emitter) {
        key_t id = obj.id();
        seen_ids.insert(id);
        advance(id, obj, emitter, dt, sc, attractors, winds);
        if (const auto it = tracks_.find(id); it != tracks_.end())
          it->second.owner = &sc;
      });

  // Evict anything of this scene tracked from a previous tick that this tick's fresh walk
  // didn't visit (object removed from the scene, or its
  // ParticleEmitterComponent detached) -- mirrors
  // animation_manager::step_scene()'s identical self-healing eviction.
  for (auto it = tracks_.begin(); it != tracks_.end();) {
    if (it->second.owner == &sc && !seen_ids.count(it->first))
      it = tracks_.erase(it);
    else
      ++it;
  }

  if (events_)
    events_->dispatch({"particle_burst_complete"_key});
}

void particle_manager::reset_clock(float preroll_seconds) {
  // Applied lazily by tick(), so a scene first ticked after the reset (or
  // not tracked yet) honors it too.
  ++clock_generation_;
  clock_preroll_ = preroll_seconds;
}

void particle_manager::release_scene_state() {
  tracks_.clear();
  scene_tick_state_.clear();
}

std::vector<particle_manager::pool_memory> particle_manager::memory_usage() const {
  std::vector<pool_memory> pools;
  for (const auto& [id, track] : tracks_)
    pools.push_back({id, track.particles.size(), track.particles.capacity() * sizeof(live_particle)});
  return pools;
}

void particle_manager::forget_objects(const std::vector<key_t>& ids) {
  for (key_t id : ids)
    tracks_.erase(id);
}

void particle_manager::tick(scene& sc) {
  auto now = std::chrono::steady_clock::now();
  scene_tick_state& state = scene_tick_state_[key_t{sc.get_as<std::string>("name"_key, "")}];
  if (state.clock_generation != clock_generation_) {
    state.clock_generation = clock_generation_;
    state.last_tick = now - std::chrono::duration_cast<std::chrono::steady_clock::duration>(
                                std::chrono::duration<float>(clock_preroll_));
    state.has_last_tick = true;
  }
  float dt = 0.0f;
  if (state.has_last_tick)
    dt = std::chrono::duration<float>(now - state.last_tick).count();
  state.last_tick = now;
  state.has_last_tick = true;
  dt = scaled_dt(game_time_, std::clamp(dt, 0.0f, kMaxDtSeconds));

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
    fn(particle_draw_info{p.position, p.size, p.display_tint, p.frame, p.age});
}

std::optional<rect> particle_manager::live_bounds(key_t emitter_object_id) const {
  auto it = tracks_.find(emitter_object_id);
  return it == tracks_.end() ? std::nullopt : it->second.drawn;
}

std::size_t particle_manager::debug_live_particle_count(key_t emitter_object_id) const {
  auto it = tracks_.find(emitter_object_id);
  return it == tracks_.end() ? 0 : it->second.particles.size();
}

std::size_t particle_manager::live_particle_total() const {
  std::size_t total = 0;
  for (const auto& [id, track] : tracks_)
    total += track.particles.size();
  return total;
}

void register_particle_manager() {
  auto proto = dynamic_ptr{"__GenieParticleManager"_rkey, {}};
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
