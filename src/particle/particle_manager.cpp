// MIT License © 2026 Binary Dice Games
/// @file particle_manager.cpp
/// @brief Registers and implements the per-session particle spawn/simulate
///        driver.
#include "src/particle/particle_manager.hpp"

#include "src/assets/atlas_asset.hpp"
#include "src/math/curve.hpp"
#include "src/math/field_array_view.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/math/polygon.hpp"
#include "src/particle/particle_attractor_component.hpp"
#include "src/particle/particle_emitter_component.hpp"
#include "src/particle/particle_force_field_component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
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

constexpr float kRadians = kPi / 180.0f;

/// Previewed one-shots start again this long after the last one is over.
constexpr float kPreviewPause = 1.0f;

vec2 unit(vec2 v, vec2 otherwise) {
  const float length = v.length();
  return length > 1e-12f ? v * (1.0f / length) : otherwise;
}

/// A number from a (min, max) field added since the first version: one is
/// drawn only for a real range, so that older emitters keep their sequence.
float sample(seeded_rng& rng, vec2 range) {
  return range.x == range.y ? range.x : rng.next(range);
}

/// @brief Where particles of an area are blown, in world terms: the unit
///        outward normal of @p at under @p to_plane; zero where there is none.
vec2 outward_of(const outline_point& at, const transform2d& to_plane) {
  const vec2 n = to_plane.apply_vector(at.normal);
  const vec2 t = to_plane.apply_vector(at.direction);
  // Perpendicular to the outline as it is drawn, also under uneven scale.
  const vec2 side = unit({-t.y, t.x}, {});
  return side.dot(n) < 0.0f ? side * -1.0f : (side.dot(n) > 0.0f ? side : vec2{});
}

/// @brief @p obj's transform to (x, y) and to (x, -height), and back.
struct plane_pair {
  std::array<transform2d, 2> to, from;
  bool flat = false; ///< Scaled to nothing: there is no way back.

  plane_pair(const object& obj, bool vertical) {
    to[0] = plane_transform(obj, false);
    to[1] = vertical ? plane_transform(obj, true) : to[0];
    from = {to[0].inverse(), to[1].inverse()};
    flat = std::abs(to[0].m00 * to[0].m11 - to[0].m01 * to[0].m10) < 1e-12f;
  }
};

const layer* space_of(const layer& lyr) {
  return lyr.screen_space() ? &lyr : nullptr;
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

vec2 particle_manager::live_attractor::target(size_t plane, vec2 p) const {
  if (circle)
    return to_plane[plane].apply(circle->closest(from_plane[plane].apply(p)).point);
  const std::vector<vec2>& path = outline[plane];
  if (path.size() == 1)
    return path[0];
  vec2 best = path[0];
  float nearest = std::numeric_limits<float>::max();
  const size_t sides = closed ? path.size() : path.size() - 1;
  for (size_t i = 0; i < sides; ++i) {
    const vec2 q = closest_point_on_segment(p, path[i], path[i + 1 < path.size() ? i + 1 : 0]);
    const vec2 d = q - p;
    if (const float distance = d.dot(d); distance < nearest) {
      nearest = distance;
      best = q;
    }
  }
  return best;
}

particle_manager::forces particle_manager::gather_forces(scene& sc) {
  // Attractors and force fields carry no state of their own: read anew every
  // tick, from every object of the scene.
  const bool vertical = sc.vertical_physics();
  forces out;
  sc.for_each_component<particle_attractor_component>(
      "ParticleAttractorComponent"_key, [&](layer& lyr, object& obj, particle_attractor_component& att) {
        live_attractor a;
        a.strength = att.strength();
        a.falloff_radius = std::max(att.falloff_radius(), 0.0f);
        const shape2d& shape = att.shape();
        const plane_pair planes(obj, vertical);
        a.to_plane = planes.to;
        a.from_plane = planes.from;
        a.closed = shape.closed();
        a.space = space_of(lyr);
        if (shape.kind() == shape_kind::circle && !planes.flat)
          a.circle = &shape;
        const std::vector<vec2> outline = shape.outline();
        if (outline.empty() || a.falloff_radius <= 0.0f)
          return;
        for (size_t plane = 0; plane < 2; ++plane) {
          for (const vec2 local : outline)
            a.outline[plane].push_back(planes.to[plane].apply(local));
          // Beyond this nothing is pulled.
          const rect box = planes.to[plane].transform_rect(shape.bounds());
          const vec2 reach{a.falloff_radius, a.falloff_radius};
          a.bounds[plane] = {box.min - reach, box.max + reach};
        }
        out.attractors.push_back(std::move(a));
      });
  sc.for_each_component<particle_force_field_component>(
      "ParticleForceFieldComponent"_key, [&](layer& lyr, object& obj, particle_force_field_component& wind) {
        live_wind w;
        const shape2d& shape = wind.shape();
        const plane_pair planes(obj, vertical);
        if (shape.kind() != shape_kind::none) {
          if (planes.flat)
            return; // an area scaled to nothing
          w.area = &shape;
          w.space = space_of(lyr);
          w.from_plane = planes.from;
          w.falloff = std::max(wind.falloff(), 0.0f);
        }
        vec2 direction = wind.direction();
        if (wind.local_direction())
          direction = planes.to[0].apply_vector(direction);
        w.acceleration = unit(direction, {}) * wind.strength();
        w.turbulence = wind.turbulence();
        out.winds.push_back(w);
      });
  return out;
}

void particle_manager::spawn(particle_emitter_component& emitter, emitter_track& track, float count) {
  const auto most = static_cast<size_t>(std::max(emitter.max_particles(), 0));
  const size_t room = most > track.particles.size() ? most - track.particles.size() : 0;
  // What does not fit is dropped, not saved up.
  const size_t born = count >= static_cast<float>(room) ? room : static_cast<size_t>(std::max(count, 0.0f));
  if (born == 0)
    return;

  const shape2d& shape = emitter.shape();
  const transform2d to_plane = emitter.shape_transform();
  const bool from_area = shape.has_area() && !emitter.from_edge();
  const bool from_line = !from_area && shape.length() > 0.0f;
  const bool outward = emitter.outward();
  const vec2 forward = unit(to_plane.apply_vector({1.0f, 0.0f}), {1.0f, 0.0f});
  const float spread = emitter.initial_direction_spread_degrees();
  const vec2 speed = emitter.initial_speed(), life = emitter.life(), size = emitter.size();
  const vec2 rotation = emitter.rotation_degrees(), spin = emitter.spin_degrees();
  const color4 tint_min = emitter.tint_min(), tint_max = emitter.tint_max();
  seeded_rng& rng = track.rng;

  track.particles.reserve(track.particles.size() + born);
  for (size_t i = 0; i < born; ++i) {
    outline_point at;
    if (from_area) {
      const float u = rng.next_float(0.0f, 1.0f);
      at.point = shape.sample_area(u, rng.next_float(0.0f, 1.0f));
      if (outward) {
        const vec2 born_at = at.point;
        at = shape.closest(born_at);
        at.point = born_at;
      }
    } else {
      at = shape.sample_edge(from_line ? rng.next_float(0.0f, 1.0f) : 0.0f);
    }
    vec2 dir = outward ? unit(outward_of(at, to_plane), forward) : forward;
    if (spread != 0.0f)
      dir = rotate_direction(dir, rng.next_float(-spread * 0.5f, spread * 0.5f));

    live_particle p;
    p.position = to_plane.apply(at.point);
    p.heading = dir;
    p.velocity = dir * rng.next(speed);
    // One number for all four channels keeps the tint on the line from
    // tint_min to tint_max.
    const float tint = rng.next_float(0.0f, 1.0f);
    p.life = std::max(rng.next(life), 0.0f);
    p.size = rng.next(size);
    p.base_tint = tint_min + (tint_max - tint_min) * tint;
    p.angle = sample(rng, rotation) * kRadians;
    p.spin = sample(rng, spin) * kRadians;
    track.particles.push_back(p);
  }
}

void particle_manager::run_cycle(particle_emitter_component& emitter, emitter_track& track, float dt, bool preview) {
  const particle_emitter_component::requests asked = emitter.take_requests();
  const bool playing = preview || emitter.playing();
  if (!preview) {
    if (asked.clear)
      track.particles.clear();
    if (asked.stop || !playing)
      track.cycle.stop();
  }
  if (playing && (!track.was_playing || (asked.start && !preview))) {
    track.cycle.start();
    track.drained_event_fired = track.over = false;
  }
  track.was_playing = playing;

  if (track.cycle.running()) {
    const bool loop = emitter.loop();
    const emitter_cycle::step step = track.cycle.advance(dt, emitter.duration(), loop);
    const vec2 burst = emitter.burst_count();
    for (int i = 0; i < step.bursts && (burst.x > 0.0f || burst.y > 0.0f); ++i)
      spawn(emitter, track, std::round(sample(track.rng, burst)));
    track.spawn_accumulator += std::max(emitter.spawn_rate(), 0.0f) * step.emit_seconds;
    const float whole = std::floor(track.spawn_accumulator);
    track.spawn_accumulator -= whole;
    spawn(emitter, track, whole);
    // One that is to be removed plays until its last particle is gone: saved
    // and loaded in between, it plays again instead of staying for ever.
    if (step.ended && !preview && !emitter.destroy_when_done()) {
      emitter.set_playing(false);
      track.was_playing = false;
    }
  }
  if (asked.burst > 0 && !preview) {
    spawn(emitter, track, static_cast<float>(asked.burst));
    track.drained_event_fired = track.over = false;
  }
}

void particle_manager::move_particles(const object& obj, particle_emitter_component& emitter, emitter_track& track,
    float dt, scene& sc, const forces& all) {
  // Read once per tick, not per particle.
  const int32_t frame_count = assets_ ? emitter.source(*assets_).frame_count() : 0;
  const float_curve frame_curve(emitter.frame_curve(), curve_interpolation::step);
  const float_curve size_curve(emitter.size_curve(), curve_interpolation::linear);
  const color4_curve tint_curve(emitter.tint_curve(), curve_interpolation::linear);
  const bool grows = !size_curve.empty();
  const bool over_life = emitter.curves_over_life();
  const rect bounds = emitter.bounds();
  const bool limited = bounds.max.x > bounds.min.x && bounds.max.y > bounds.min.y;
  const bool kill = emitter.bounds_mode().id == "Kill"_key.id;
  // No bodies exist while previewing.
  const bool collide = emitter.collide_with_geometry() && physics_ && !previewing_;
  const float collision_bounce = emitter.collision_bounce();
  const vec2 gravity = emitter.gravity();
  const float influence = emitter.force_influence();
  const float drag = emitter.drag();
  const float kept_speed = drag > 0.0f ? std::exp(-drag * dt) : 1.0f;
  const bool aligned = emitter.align_to_velocity();
  const size_t plane = emitter.shape_upright() ? 1 : 0;

  // Areas and attractors of another space are not for this emitter.
  const layer* lyr = obj.owning_layer();
  const layer* space = lyr ? space_of(*lyr) : nullptr;
  std::vector<const live_attractor*> attractors;
  std::vector<const live_wind*> winds;
  if (influence != 0.0f) {
    for (const live_attractor& a : all.attractors)
      if (a.space == space)
        attractors.push_back(&a);
    for (const live_wind& w : all.winds)
      if (!w.area || w.space == space)
        winds.push_back(&w);
  }

  // The survivors are moved down, not swapped with the last: they stay in the
  // order they were born, which is the order they are drawn in (spec/66
  // REN-7).
  const size_t count = track.particles.size();
  live_particle* const particles = track.particles.data();
  size_t kept = 0;
  constexpr float kFar = std::numeric_limits<float>::max();
  vec2 least{kFar, kFar}, most{-kFar, -kFar};
  for (size_t i = 0; i < count; ++i) {
    live_particle& p = particles[i];
    p.age += dt;
    if (p.age >= p.life)
      continue;
    const float curve_time = over_life ? p.age / p.life : p.age;
    p.drawn_size = grows ? std::max(p.size * size_curve.evaluate(curve_time), 0.0f) : p.size;

    // One acceleration, then velocity before position: semi-implicit Euler.
    vec2 pull{0.0f, 0.0f};
    for (const live_attractor* a : attractors) {
      if (!a->bounds[plane].contains(p.position))
        continue;
      const vec2 to_target = a->target(plane, p.position) - p.position;
      const float dist = to_target.length();
      if (dist > 1e-6f)
        pull += (to_target / dist) * (a->strength * std::clamp(1.0f - dist / a->falloff_radius, 0.0f, 1.0f));
    }
    for (const live_wind* w : winds) {
      float weight = 1.0f;
      if (w->area) {
        const vec2 local = w->from_plane[plane].apply(p.position);
        if (!w->area->contains(local))
          continue;
        if (w->falloff > 0.0f)
          weight = std::min(w->area->depth(local) / w->falloff, 1.0f);
      }
      const vec2 jitter = w->turbulence != 0.0f
          ? vec2{track.rng.next_float(-1.0f, 1.0f), track.rng.next_float(-1.0f, 1.0f)} * w->turbulence
          : vec2{0.0f, 0.0f};
      pull += (w->acceleration + jitter) * weight;
    }
    p.velocity = (p.velocity + (gravity + pull * influence) * dt) * kept_speed;
    p.position += p.velocity * dt;

    // Collision runs before bounds so a bounce this tick still gets
    // clamped/killed the same tick if it also crosses the bounds edge. It
    // reads last tick's bodies (physics_manager::query_static_overlap()).
    if (collide) {
      vec2 body_center;
      if (physics_->query_static_overlap(sc, p.position, p.drawn_size * 0.5f, body_center)) {
        vec2 n = p.position - body_center;
        float len = n.length();
        if (len > 1e-6f) {
          n = n / len;
          p.velocity = (p.velocity - n * (2.0f * p.velocity.dot(n))) * collision_bounce;
        }
      }
    }

    if (limited && kill) {
      if (!bounds.contains(p.position))
        continue;
    } else if (limited) { // "Clamp"_key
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

    if (aligned) {
      if (p.velocity.dot(p.velocity) > 1e-6f) // one that stops keeps its direction
        p.heading = p.velocity;
    } else {
      p.angle += p.spin * dt;
    }
    p.display_tint = p.base_tint * tint_curve.evaluate_or_identity(curve_time);
    p.frame = frame_count > 1
        ? std::clamp(static_cast<int32_t>(std::floor(frame_curve.evaluate(curve_time))), 0, frame_count - 1)
        : 0;
    // A turned square reaches as far as its diagonal.
    const float half = p.drawn_size * (aligned || p.angle != 0.0f ? 0.70710678f : 0.5f);
    least = {std::min(least.x, p.position.x - half), std::min(least.y, p.position.y - half)};
    most = {std::max(most.x, p.position.x + half), std::max(most.y, p.position.y + half)};
    if (kept != i)
      particles[kept] = p;
    ++kept;
  }
  track.particles.resize(kept);
  track.drawn = kept > 0 ? std::optional<rect>{{least, most}} : std::nullopt;
}

bool particle_manager::effect_over(const object& obj) const {
  if (const auto* emitter = obj.component_as<particle_emitter_component>()) {
    const auto it = tracks_.find(obj.id());
    const bool over = it != tracks_.end() ? it->second.drained_event_fired && !it->second.cycle.running()
                                          : !emitter->playing();
    if (!over)
      return false;
  }
  for (const object* child : obj.ordered_children())
    if (!effect_over(*child))
      return false;
  return true;
}

void particle_manager::step_scene(scene& sc, float dt, const selection* previewed) {
  if (previewing_ != (previewed != nullptr)) { // what was previewed is not part of the game
    tracks_.clear();
    previewing_ = previewed != nullptr;
    preview_wait_ = 0.0f;
  }
  const forces all = gather_forces(sc);

  struct visited {
    object* obj;
    particle_emitter_component* emitter;
    emitter_track* track; ///< Stays valid: the map's nodes do not move.
  };
  std::vector<visited> emitters;
  std::unordered_set<key_t, key_t, key_t> seen_ids;
  sc.for_each_component<particle_emitter_component>(
      "ParticleEmitterComponent"_key, [&](layer&, object& obj, particle_emitter_component& emitter) {
        if (previewed) {
          const object* o = &obj;
          while (o && !previewed->count(o->id()))
            o = o->linked_parent();
          if (!o)
            return;
        }
        const key_t id = obj.id();
        seen_ids.insert(id);
        auto [it, inserted] = tracks_.try_emplace(id);
        // Seeded from the object's own stable id: the same steps give the
        // same particles.
        if (inserted)
          it->second.rng = seeded_rng(id.id);
        it->second.owner = &sc;
        run_cycle(emitter, it->second, dt, previewed != nullptr);
        move_particles(obj, emitter, it->second, dt, sc, all);
        emitters.push_back({&obj, &emitter, &it->second});
      });

  // Evict anything of this scene tracked from a previous tick that this tick's fresh walk
  // didn't visit (object removed from the scene, or its
  // ParticleEmitterComponent detached).
  for (auto it = tracks_.begin(); it != tracks_.end();) {
    if ((previewed || it->second.owner == &sc) && !seen_ids.count(it->first))
      it = tracks_.erase(it);
    else
      ++it;
  }

  if (previewed) {
    // One-shots start again together, a while after the last is over.
    bool any = false, over = true;
    for (const visited& v : emitters)
      if (!v.emitter->loop()) {
        any = true;
        over = over && !v.track->cycle.running() && v.track->particles.empty();
      }
    preview_wait_ = any && over ? preview_wait_ + dt : 0.0f;
    if (preview_wait_ >= kPreviewPause) {
      preview_wait_ = 0.0f;
      for (const visited& v : emitters)
        if (!v.emitter->loop())
          v.track->cycle.start();
    }
    return;
  }

  // After the walk: a handler may change the scene.
  std::vector<std::pair<object*, key_t>> drained;
  for (const visited& v : emitters) {
    emitter_track& track = *v.track;
    if (track.cycle.running() || !track.particles.empty() || track.drained_event_fired)
      continue;
    track.drained_event_fired = track.over = true;
    if (v.emitter->playing()) { // see run_cycle()
      v.emitter->set_playing(false);
      track.was_playing = false;
    }
    drained.emplace_back(v.obj, v.obj->id());
  }
  for (const visited& v : emitters)
    if (v.track->over && !v.track->removal_asked && v.emitter->destroy_when_done() && effect_over(*v.obj)) {
      v.track->removal_asked = true;
      finished_.push_back(v.obj->id());
    }
  for (const auto& [obj, id] : drained)
    fire_drained_event(*obj, id);

  if (events_)
    events_->dispatch({"particle_burst_complete"_key});
}

bool particle_manager::preview(scene& sc, const std::vector<key_t>& selected, float dt) {
  if (selected.empty()) {
    if (!tracks_.empty())
      tracks_.clear();
    return false;
  }
  const selection ids(selected.begin(), selected.end());
  step_scene(sc, std::clamp(dt, 0.0f, kMaxDtSeconds), &ids);
  return !tracks_.empty();
}

void particle_manager::restart_preview() {
  if (previewing_)
    tracks_.clear();
  preview_wait_ = 0.0f;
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
    fn(particle_draw_info{p.position, p.drawn_size, p.display_tint, p.frame, p.age, p.angle, p.heading});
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
