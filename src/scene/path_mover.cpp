// MIT License © 2026 Binary Dice Games
/// @file path_mover.cpp
/// @brief Moves objects along their paths (see path_mover.hpp).
#include "src/scene/path_mover.hpp"

#include "src/config/game_time.hpp"
#include "src/events/event_manager.hpp"
#include "src/logging/genie_log.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/scene/object.hpp"
#include "src/scene/path_follower_component.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/rigidbody_component.hpp"
#include "src/scene/scene.hpp"

#include <algorithm>
#include <cmath>
#include <string>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

constexpr float kMaxDtSeconds = 0.25f;
/// How fast a body that is off its path comes back to it, per second.
constexpr float kPull = 10.0f;
constexpr float kPhysicsStep = 1.0f / 60.0f;
/// Further off than this it is put there instead.
constexpr float kPutThere = 16.0f;

/// @brief Puts @p obj at @p to, a point of the scene plane, keeping what the
///        plane leaves out: the height, or the depth row.
void put(object& obj, pose_component& pose, vec2 to, bool upright) {
  const object* parent = obj.linked_parent();
  const vec3 was = pose.position();
  if (!upright) {
    const vec2 local = parent ? parent->world_transform().inverse().apply(to) : to;
    if (local.x != was.x || local.y != was.y)
      pose.set_position(local.x, local.y);
    return;
  }
  float x = to.x;
  if (parent) {
    const transform2d up = parent->world_transform();
    if (std::abs(up.m00) > 1e-6f)
      x = (to.x - up.tx - up.m01 * was.y) / up.m00;
  }
  const float z = -to.y - (parent ? height_of(*parent) : 0.0f);
  if (x != was.x || z != was.z)
    pose.set_position(x, was.y, z);
}

} // namespace

void path_mover::reset_clock(float preroll_seconds) {
  last_ = std::chrono::steady_clock::now() -
      std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<float>(preroll_seconds));
  has_last_ = true;
}

void path_mover::tick(scene& sc) {
  const auto now = std::chrono::steady_clock::now();
  float dt = has_last_ ? std::chrono::duration<float>(now - last_).count() : 0.0f;
  last_ = now;
  has_last_ = true;
  dt = std::clamp(dt, 0.0f, kMaxDtSeconds);
  debug_step(sc, scaled_dt(game_time_, dt));
}

void path_mover::debug_step(scene& sc, float dt) {
  const bool stored = std::exchange(stored_, false);
  std::vector<std::pair<object*, int>> arrived;
  sc.for_each_component<path_follower_component>(
      "PathFollowerComponent"_key, [&](layer&, object& obj, path_follower_component& path) {
        if (is_remote_ && is_remote_(obj))
          return;
        path.ensure_anchor();
        if (stored)
          path.clear_progress();
        const vec2 from = path.place();
        const bool was_playing = path.playing();
        const int ends = path.advance(dt);
        // A stopped one is moved only when its distance was set.
        if (was_playing || path.distance() != path.placed_at || path.driven_to)
          move(obj, path, from, dt);
        path.placed_at = path.distance();
        if (ends > 0)
          arrived.emplace_back(&obj, ends);
      });
  // After the walk: a handler may change the scene.
  std::vector<std::pair<key_t, int>> ids;
  for (const auto& [obj, ends] : arrived)
    ids.emplace_back(obj->id(), ends);
  for (const auto& [id, ends] : ids)
    for (int i = 0; i < ends; ++i) {
      if (object* obj = sc.find_object(id); obj && obj->findMethod("on_path_end"_key))
        obj->call("on_path_end"_key, dynamic{});
      if (events_)
        events_->send("path_end"_key, id, nullptr);
    }
  if (events_)
    events_->dispatch({"path_end"_key});
}

void path_mover::move(object& obj, path_follower_component& path, vec2 from, float dt) {
  auto* pose = obj.pose();
  if (!pose)
    return;
  const vec2 heading = path.heading();
  const bool upright = path.shape_upright();
  const vec2 to = path.place();
  auto* body = dynamic_cast<rigidbody_component*>(obj.find_component("RigidbodyComponent"_key));
  const key_t type = body ? body->get_as<key_t>("body_type"_key, "Dynamic"_key) : key_t{};
  if (body && type.id == "Dynamic"_key.id)
    return warn_once(obj, path, "physics moves a Dynamic body, so its path is not followed: make it Kinematic");

  if (path.turn() == path_follower_component::turn_mode::face) {
    // From the side there is only left and right.
    if (!upright)
      pose->face(heading.x, heading.y);
    else if (std::abs(heading.x) > 1e-3f)
      pose->face(heading.x, 0.0f);
  } else if (path.turn() == path_follower_component::turn_mode::rotate && heading.length() > 1e-6f) {
    if (body && type.id == "Kinematic"_key.id)
      warn_once(obj, path, "a Kinematic body keeps its rotation, so its path's Turn \"Rotate\" does nothing");
    else
      pose->set_rotation(std::atan2(heading.y, heading.x));
  }

  if (!body || type.id != "Kinematic"_key.id)
    return put(obj, *pose, to, upright);
  // By velocity, so that what stands on it is carried along. Physics steps at
  // its own rate: what it is off from where the last step ended is made up.
  const vec2 is = plane_transform(obj, upright).apply({0.0f, 0.0f});
  const vec2 last = path.driven_to.value_or(from); // with what a parent moved since
  const vec2 step = to - last;
  const bool jumped = (to - from).length() > std::abs(path.speed()) * dt * 1.5f + 1.0f;
  const bool first = !path.driven_to;
  path.driven_to = to;
  if (first || jumped || (last - is).length() > kPutThere) {
    // The body may not exist yet: then the pose counts.
    if (jumped || (last - is).length() > 1e-3f) {
      put(obj, *pose, to, upright);
      body->teleport(to.x, to.y);
      body->set_linear_velocity(0.0f, 0.0f);
      return;
    }
  }
  if (dt <= 0.0f) // a stopped clock: physics does not step either
    return;
  const vec2 off = last - is;
  // On the way, being a physics step behind or ahead is no error.
  const bool moving = step.length() > 1e-3f;
  const bool close = off.length() <= (moving ? step.length() / dt * kPhysicsStep : 0.01f);
  const vec2 velocity = (moving ? step * (1.0f / dt) : vec2{}) + (close ? vec2{} : off * std::min(kPull, 1.0f / dt));
  // Against what the body does: one that did not exist yet took no request.
  const auto* seen = body->findField("velocity"_key);
  const vec2 now = seen ? static_cast<vec2>(vec2_field_view(*const_cast<field*>(seen))) : vec2{};
  if ((now - velocity).length() > 1e-3f)
    body->set_linear_velocity(velocity.x, velocity.y);
  if (!path.playing() && !moving && close)
    path.driven_to.reset(); // arrived: leave it alone
}

void path_mover::warn_once(const object& obj, path_follower_component& path, const char* message) {
  if (path.warned)
    return;
  path.warned = true;
  log_warning(
      kLogScene, "PathFollowerComponent on \"" + obj.get_as<std::string>("name"_key, std::string{}) + "\": " + message);
}

void path_mover::prepare_save(const std::vector<std::uint32_t>& ids, const std::function<object*(key_t)>& find) {
  for (const std::uint32_t id : ids)
    if (object* obj = find(key_t{static_cast<hash_t>(id)}))
      if (auto* path = dynamic_cast<path_follower_component*>(obj->find_component("PathFollowerComponent"_key))) {
        path->store_progress();
        stored_ = true;
      }
}

} // namespace bdg::genie
