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
/// A body further off its path than this is put there.
constexpr float kPutThere = 16.0f;

/// @brief The object's body and its type; `{null, 0}` without one.
std::pair<rigidbody_component*, key_t> body_of(const object& obj) {
  auto* body = dynamic_cast<rigidbody_component*>(obj.find_component("RigidbodyComponent"_key));
  return {body, body ? body->get_as<key_t>("body_type"_key, "Dynamic"_key) : key_t{}};
}

/// @brief What the body did last, or was told to since.
vec2 velocity_of(rigidbody_component& body) {
  auto* field = body.findField("velocity"_key);
  return field ? static_cast<vec2>(vec2_field_view(*field)) : vec2{};
}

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
  std::vector<std::pair<key_t, int>> arrived = std::exchange(arrived_, {});
  sc.for_each_component<path_follower_component>(
      "PathFollowerComponent"_key, [&](layer&, object& obj, path_follower_component& path) {
        if (is_remote_ && is_remote_(obj))
          return;
        path.ensure_anchor();
        if (stored)
          path.clear_progress();
        const key_t body = body_of(obj).second;
        if (body.id == "Kinematic"_key.id)
          return; // step_bodies()
        const bool was_playing = path.playing();
        const int ends = path.advance(dt);
        const bool moved = was_playing || path.distance() != path.placed_at;
        path.placed_at = path.distance();
        if (ends > 0)
          arrived.emplace_back(obj.id(), ends);
        auto* pose = obj.pose();
        if (!moved || !pose) // a stopped one is moved only when its distance was set
          return;
        if (body.id == "Dynamic"_key.id)
          return warn_once(obj, path, "physics moves a Dynamic body, so its path is not followed: make it Kinematic");
        turn(obj, *pose, path);
        put(obj, *pose, path.place(path.distance()), path.shape_upright());
      });
  // After the walk: a handler may change the scene.
  for (const auto& [id, ends] : arrived)
    for (int i = 0; i < ends; ++i) {
      if (object* obj = sc.find_object(id); obj && obj->findMethod("on_path_end"_key))
        obj->call("on_path_end"_key, dynamic{});
      if (events_)
        events_->send("path_end"_key, id, nullptr);
    }
  if (events_)
    events_->dispatch({"path_end"_key});
}

void path_mover::step_bodies(scene& sc, float dt) {
  if (dt <= 0.0f)
    return;
  sc.for_each_component<path_follower_component>(
      "PathFollowerComponent"_key, [&](layer&, object& obj, path_follower_component& path) {
        const auto [body, type] = body_of(obj);
        auto* pose = obj.pose();
        if (type.id != "Kinematic"_key.id || !pose || (is_remote_ && is_remote_(obj)))
          return;
        path.ensure_anchor();
        const bool upright = path.shape_upright();
        const vec2 from = path.place(path.placed_at);
        const bool was_playing = path.playing(), first = !path.driven;
        // The first step makes the body, which takes no velocity before.
        if (const int ends = first ? 0 : path.advance(dt); ends > 0)
          arrived_.emplace_back(obj.id(), ends);
        const bool moved = was_playing || path.distance() != path.placed_at;
        path.placed_at = path.distance();
        if (!moved && !path.driven)
          return;
        path.driven = true;
        if (moved)
          turn(obj, *pose, path);
        const vec2 to = path.place(path.distance());
        const vec2 off = to - plane_transform(obj, upright).apply({0.0f, 0.0f});
        const bool jumped = (to - from).length() > std::abs(path.speed()) * dt * 1.5f + 0.01f;
        const bool there = off.length() < 1e-3f;
        if (!there && (first || jumped || off.length() > kPutThere)) {
          put(obj, *pose, to, upright);
          body->teleport(to.x, to.y);
          body->set_linear_velocity(0.0f, 0.0f);
          return;
        }
        // By velocity, so that what stands on it is carried along.
        const vec2 velocity = there ? vec2{} : off * (1.0f / dt);
        if ((velocity_of(*body) - velocity).length() > 1e-3f)
          body->set_linear_velocity(velocity.x, velocity.y);
        path.driven = path.playing() || !there; // arrived and stopped: leave it alone
      });
}

void path_mover::turn(object& obj, pose_component& pose, path_follower_component& path) {
  const auto mode = path.turn();
  if (mode == path_follower_component::turn_mode::none)
    return;
  const vec2 heading = path.heading();
  if (mode == path_follower_component::turn_mode::face) {
    // From the side there is only left and right.
    if (!path.shape_upright())
      pose.face(heading.x, heading.y);
    else if (std::abs(heading.x) > 1e-3f)
      pose.face(heading.x, 0.0f);
    return;
  }
  if (body_of(obj).second.id == "Kinematic"_key.id)
    warn_once(obj, path, "a Kinematic body keeps its rotation, so its path's Turn \"Rotate\" does nothing");
  else if (heading.length() > 1e-6f)
    pose.set_rotation(std::atan2(heading.y, heading.x));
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
