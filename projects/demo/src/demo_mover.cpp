// MIT License © 2026 Binary Dice Games
/// @file demo_mover.cpp
#include "demo_mover.hpp"

#include "src/extensions/extension.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <string>

namespace bdg::genie::demo {

using namespace bdg::bison;

namespace {

constexpr float kAxisScale = 127.0f;

struct mover_state {
  float x = 0.0f;
  float y = 0.0f;
  float cooldown = 0.0f;
};

bool read_state(std::span<const std::byte> data, mover_state& out) {
  if (data.size() != sizeof(out))
    return false;
  std::memcpy(&out, data.data(), sizeof(out));
  return true;
}

pose_component* pose_of(const object& obj) {
  return dynamic_cast<pose_component*>(obj.find_component("PoseComponent"_key));
}

vec2 get_vec2(const component& c, bison::key_t key, vec2 fallback) {
  const auto v = c.get_as<std::vector<float>>(key, std::vector<float>{});
  return v.size() >= 2 ? vec2{v[0], v[1]} : fallback;
}

/// Show walking or standing, facing the way of the latest movement.
void animate(object& obj, float x, float y) {
  component* anim = obj.find_component("AnimatedSpriteComponent"_key);
  if (!anim)
    return;
  const std::string now = anim->get_as<std::string>("animation"_key, std::string{"idle-down"});
  const size_t dash = now.find('-');
  std::string facing = dash == std::string::npos ? "down" : now.substr(dash + 1);
  const bool moving = x != 0.0f || y != 0.0f;
  if (moving)
    facing = std::abs(x) > std::abs(y) ? (x > 0 ? "right" : "left") : (y > 0 ? "down" : "up");
  const std::string next = (moving ? "walk-" : "idle-") + facing;
  if (next != now)
    (*anim)["animation"_key] = next;
}

} // namespace

bison::key_t demo_mover_simulation::component_class() const {
  return "DemoMoverComponent"_key;
}

void demo_mover_simulation::latch_input(object&) {
  const bool down = read_().dash;
  pressed_ = pressed_ || (down && !was_down_);
  was_down_ = down;
}

void demo_mover_simulation::sample_input(object&, std::vector<std::byte>& command) {
  const mover_input in = read_();
  const auto axis = [](float v) {
    return static_cast<std::byte>(static_cast<int8_t>(std::lround(std::clamp(v, -1.0f, 1.0f) * kAxisScale)));
  };
  command = {axis(in.x), axis(in.y), static_cast<std::byte>(pressed_ ? 1 : 0)};
  pressed_ = false;
}

void demo_mover_simulation::clear_presses(std::vector<std::byte>& command) const {
  if (command.size() == 3)
    command[2] = std::byte{0};
}

void demo_mover_simulation::step(object& obj, std::span<const std::byte> command, const sim_step& s) {
  component* mover = obj.find_component("DemoMoverComponent"_key);
  pose_component* pose = pose_of(obj);
  if (!mover || !pose)
    return;
  float x = 0.0f;
  float y = 0.0f;
  bool dash = false;
  if (command.size() == 3) {
    x = static_cast<float>(static_cast<int8_t>(command[0])) / kAxisScale;
    y = static_cast<float>(static_cast<int8_t>(command[1])) / kAxisScale;
    dash = command[2] != std::byte{0};
  }
  // A command may come from an untrusted peer: never longer than one.
  const float length = std::hypot(x, y);
  if (length > 1.0f) {
    x /= length;
    y /= length;
  }

  float cooldown = std::max(0.0f, mover->get_as<float>("cooldown"_key, 0.0f) - s.dt);
  vec2 at = pose->position().xy();
  const float speed = mover->get_as<float>("speed"_key, 140.0f);
  at.x += x * speed * s.dt;
  at.y += y * speed * s.dt;
  if (dash && cooldown <= 0.0f && length > 0.0f) {
    const float distance = mover->get_as<float>("dash_distance"_key, 80.0f) / std::min(length, 1.0f);
    at.x += x * distance;
    at.y += y * distance;
    cooldown = mover->get_as<float>("dash_cooldown"_key, 0.4f);
  }
  const vec2 lo = get_vec2(*mover, "bounds_min"_key, {-300.0f, -150.0f});
  const vec2 hi = get_vec2(*mover, "bounds_max"_key, {300.0f, 150.0f});
  (*mover)["cooldown"_key] = cooldown;
  pose->set_position(std::clamp(at.x, lo.x, hi.x), std::clamp(at.y, lo.y, hi.y));
  animate(obj, x, y);
}

void demo_mover_simulation::save(const object& obj, std::vector<std::byte>& state) const {
  mover_state s;
  if (auto* pose = pose_of(obj)) {
    s.x = pose->position().x;
    s.y = pose->position().y;
  }
  if (component* mover = obj.find_component("DemoMoverComponent"_key))
    s.cooldown = mover->get_as<float>("cooldown"_key, 0.0f);
  state.resize(sizeof(s));
  std::memcpy(state.data(), &s, sizeof(s));
}

void demo_mover_simulation::load(object& obj, std::span<const std::byte> state) {
  mover_state s;
  if (!read_state(state, s))
    return;
  if (auto* pose = pose_of(obj))
    pose->set_position(s.x, s.y);
  if (component* mover = obj.find_component("DemoMoverComponent"_key))
    (*mover)["cooldown"_key] = s.cooldown;
}

float demo_mover_simulation::error(std::span<const std::byte> a, std::span<const std::byte> b) const {
  mover_state sa;
  mover_state sb;
  if (!read_state(a, sa) || !read_state(b, sb) || std::abs(sa.cooldown - sb.cooldown) > 0.1f)
    return std::numeric_limits<float>::infinity();
  return std::hypot(sa.x - sb.x, sa.y - sb.y);
}

bool demo_mover_simulation::owns_field(bison::key_t component, bison::key_t field) const {
  return (component == "PoseComponent"_key && field == "position"_key) ||
         (component == "AnimatedSpriteComponent"_key && field == "animation"_key);
}

void register_demo_classes() {
  auto mover = dynamic_ptr{"DemoMoverComponent"_rkey, {}};
  mover->addField("speed"_rkey, field{140.0f, attr<DisplayName>("Speed")});
  mover->addField("dash_distance"_rkey, field{80.0f, attr<DisplayName>("Dash Distance")});
  mover->addField("dash_cooldown"_rkey, field{0.4f, attr<DisplayName>("Dash Cooldown")});
  mover->addField("bounds_min"_rkey, field{std::vector<float>{-300.0f, -150.0f}, attr<DisplayName>("Bounds Min")});
  mover->addField("bounds_max"_rkey, field{std::vector<float>{300.0f, 150.0f}, attr<DisplayName>("Bounds Max")});
  mover->addField("cooldown"_rkey, field{0.0f, attr<DisplayName>("Cooldown")});
  (*mover)[dynamic::CLASS].addAttribute(attr<DisplayName>("Demo Mover"));
  (*mover)[dynamic::CLASS].addAttribute(attr<Category>("Demo"));
  register_component_class(
      std::move(mover), dynamic::make_factory<demo_mover_component>("genie"_key, "DemoMoverComponent"_key));

  auto arena = dynamic_ptr{"DemoPredictionComponent"_rkey, {}};
  (*arena)[dynamic::CLASS].addAttribute(attr<DisplayName>("Demo Prediction Arena"));
  (*arena)[dynamic::CLASS].addAttribute(attr<Category>("Demo"));
  register_component_class(
      std::move(arena), dynamic::make_factory<component>("genie"_key, "DemoPredictionComponent"_key));
}

} // namespace bdg::genie::demo
