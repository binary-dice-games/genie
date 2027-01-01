// MIT License © 2026 Binary Dice Games
/// @file path_follower_component.cpp
/// @brief Registers the PathFollowerComponent prototype and goes along the way.
#include "src/scene/path_follower_component.hpp"

#include "src/editor/editor_icons.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scripting/script_attributes.hpp"

#include <algorithm>
#include <cmath>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

/// Closer than this to a stop counts as there.
constexpr float kAt = 1e-3f;
/// Ends reached in one step, at most: a tiny way at a great speed.
constexpr int kMostStops = 64;

path_follower_component& follower(dynamic& self) {
  auto* comp = dynamic_cast<path_follower_component*>(&self);
  if (!comp)
    throw std::runtime_error("not a PathFollowerComponent");
  return *comp;
}

} // namespace

path_follower_component::end_mode path_follower_component::mode() const {
  const key_t name = cached_field_or<key_t>(*this, mode_field_, "mode"_key, "PingPong"_key);
  return name.id == "Once"_key.id ? end_mode::once : name.id == "Loop"_key.id ? end_mode::loop : end_mode::ping_pong;
}

path_follower_component::turn_mode path_follower_component::turn() const {
  const key_t name = cached_field_or<key_t>(*this, turn_field_, "turn"_key, "None"_key);
  return name.id == "Face"_key.id ? turn_mode::face : name.id == "Rotate"_key.id ? turn_mode::rotate : turn_mode::none;
}

std::optional<path_follower_component::anchor> path_follower_component::pose_now() const {
  const object* obj = owner_object();
  auto* pose = obj ? obj->pose() : nullptr;
  if (!pose)
    return std::nullopt;
  return anchor{pose->position(), pose->get_as<float>("rotation"_key, 0.0f), pose->scale()};
}

dynamic_ptr path_follower_component::clone_ptr() const {
  dynamic_ptr result{std::make_shared<path_follower_component>(dynamic{})};
  clone_into(*result);
  if (anchor_)
    (*result)["distance"_key] = started_at_;
  return result;
}

void path_follower_component::restart() {
  clear_progress();
  waiting_ = 0.0f;
  returning_ = jump_ = arrived_ = false;
  (*this)["distance"_key] = started_at_ = 0.0f;
  placed_at = 0.0f;
  anchor_ = pose_now();
}

void path_follower_component::ensure_anchor() {
  if (anchor_)
    return;
  const object* obj = owner_object();
  const auto saved = get_as<std::vector<float>>("progress"_key, {});
  if (obj && saved.size() == 12 && get_as<key_t>("progress_of"_key, key_t{}).id == obj->id().id) {
    anchor_ = anchor{{saved[0], saved[1], saved[2]}, saved[3], {saved[4], saved[5]}};
    waiting_ = saved[6];
    returning_ = saved[7] != 0.0f;
    jump_ = saved[8] != 0.0f;
    arrived_ = saved[9] != 0.0f;
    (*this)["distance"_key] = saved[10]; // a copy has the one it started with
    started_at_ = saved[11];
  } else {
    anchor_ = pose_now();
    started_at_ = distance();
  }
  placed_at = distance();
  clear_progress();
}

void path_follower_component::store_progress() {
  const object* obj = owner_object();
  if (!anchor_ || !obj)
    return;
  const anchor& a = *anchor_;
  (*this)["progress"_key] = std::vector<float>{
      a.position.x,
      a.position.y,
      a.position.z,
      a.rotation,
      a.scale.x,
      a.scale.y,
      waiting_,
      returning_ ? 1.0f : 0.0f,
      jump_ ? 1.0f : 0.0f,
      arrived_ ? 1.0f : 0.0f,
      distance(),
      started_at_};
  (*this)["progress_of"_key] = obj->id(); // a clone's own id differs
}

void path_follower_component::clear_progress() {
  if (!get_as<std::vector<float>>("progress"_key, {}).empty()) {
    (*this)["progress"_key] = std::vector<float>{};
    (*this)["progress_of"_key] = key_t{};
  }
}

bool path_follower_component::shape_starts_at_object() const {
  return shape().kind() == shape_kind::line || (shape().kind() == shape_kind::spline && !shape().closed());
}

transform2d path_follower_component::shape_transform() const {
  transform2d at = shaped_component::shape_transform();
  const object* obj = owner_object();
  if (anchor_ && obj) {
    const object* parent = obj->linked_parent();
    const transform2d local =
        transform2d::from_trs({anchor_->position.x, anchor_->position.y}, anchor_->rotation, anchor_->scale);
    at = parent ? transform2d::compose(parent->world_transform(), local) : local;
    if (shape_upright())
      at.ty = -((parent ? height_of(*parent) : 0.0f) + anchor_->position.z);
  }
  if (shape_starts_at_object() && !shape().params().points.empty()) {
    const vec2 start = at.apply_vector(shape().params().points.front());
    at.tx -= start.x;
    at.ty -= start.y;
  }
  return at;
}

float path_follower_component::shape_across() const {
  const object* obj = owner_object();
  if (!anchor_ || !obj)
    return shaped_component::shape_across();
  const object* parent = obj->linked_parent();
  if (!shape_upright())
    return (parent ? height_of(*parent) : 0.0f) + anchor_->position.z;
  const vec2 at{anchor_->position.x, anchor_->position.y};
  return parent ? parent->world_transform().apply(at).y : at.y;
}

std::optional<float> path_follower_component::next_stop(float from, float sign, bool points) const {
  const shape2d& way = shape();
  const float length = way.length();
  std::optional<float> best;
  const auto offer = [&](float at) {
    const float ahead = (at - from) * sign;
    if (ahead > kAt && (!best || ahead < (*best - from) * sign))
      best = at;
  };
  // Always the ends: a closed Loop passes through its seam there.
  offer(0.0f);
  offer(length);
  const auto& corners = way.params().points;
  if (points && (way.kind() == shape_kind::line || way.kind() == shape_kind::polygon)) {
    float at = 0.0f;
    for (size_t i = 1; i < corners.size(); ++i) {
      at += (corners[i] - corners[i - 1]).length();
      offer(at);
    }
  }
  return best;
}

int path_follower_component::advance(float dt) {
  const shape2d& way = shape();
  const float length = way.length();
  if (!playing() || dt <= 0.0f || length <= kAt)
    return 0;
  const end_mode at_end = mode();
  const float pause = std::max(wait(), 0.0f);
  const bool seamless = at_end == end_mode::loop && way.closed();
  float at = distance();
  if (!std::isfinite(at))
    at = 0.0f;
  at =
      way.closed() && (at < 0.0f || at > length) ? at - std::floor(at / length) * length : std::clamp(at, 0.0f, length);
  const transform2d to_plane = shape_transform();

  int ends = 0;
  for (int stops = 0; dt > 0.0f && stops < kMostStops; ++stops) {
    if (waiting_ > 0.0f) {
      const float stood = std::min(waiting_, dt);
      waiting_ -= stood;
      dt -= stood;
      continue;
    }
    const float wanted = speed() * (at_end == end_mode::ping_pong && returning_ ? -1.0f : 1.0f);
    // The speed is the object's in the scene, the distance the shape's.
    const float stretch = to_plane.apply_vector(way.point_at(at).direction).length();
    if (wanted == 0.0f || stretch <= 1e-6f)
      break;
    const float sign = wanted < 0.0f ? -1.0f : 1.0f;
    if (jump_ || (arrived_ && at_end == end_mode::once)) {
      at = sign > 0.0f ? 0.0f : length;
      jump_ = arrived_ = false;
    }
    const auto stop = next_stop(at, sign, pause > 0.0f);
    if (!stop) { // already there, as one set to an end by hand
      if (seamless) {
        at = sign > 0.0f ? 0.0f : length;
        continue;
      }
      if (at_end == end_mode::ping_pong) {
        returning_ = !returning_;
        continue;
      }
      if (at_end == end_mode::loop) {
        jump_ = true;
        continue;
      }
      at = sign > 0.0f ? 0.0f : length;
      continue;
    }
    const float rate = std::abs(wanted) / stretch;
    const float needed = std::abs(*stop - at) / rate;
    if (std::abs(*stop - at) - rate * dt > kAt) {
      at += sign * rate * dt;
      break;
    }
    at = *stop;
    dt = std::max(dt - needed, 0.0f);
    const bool end = at == 0.0f || at == length;
    waiting_ = pause;
    if (!end)
      continue;
    if (seamless) {
      at = sign > 0.0f ? 0.0f : length;
      continue;
    }
    ++ends;
    if (at_end == end_mode::once) {
      (*this)["playing"_key] = false;
      arrived_ = true;
      waiting_ = 0.0f;
      break;
    }
    if (at_end == end_mode::ping_pong)
      returning_ = !returning_;
    else
      jump_ = true;
  }
  (*this)["distance"_key] = at;
  return ends;
}

vec2 path_follower_component::place(float distance) const {
  return shape_transform().apply(shape().point_at(distance).point);
}

vec2 path_follower_component::heading() const {
  vec2 along = shape().point_at(distance()).direction;
  if ((speed() < 0.0f) != (mode() == end_mode::ping_pong && returning_))
    along = along * -1.0f;
  if (!anchor_)
    return along;
  return transform2d::from_trs({}, anchor_->rotation, anchor_->scale).apply_vector(along);
}

void register_path_follower_component() {
  auto proto = dynamic_ptr{"PathFollowerComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("path"));
  register_shape_fields(
      *proto,
      {.kinds = {shape_kind::line, shape_kind::spline, shape_kind::polygon, shape_kind::box, shape_kind::circle},
       .default_shape = "Line",
       .points = {{0.0f, 0.0f}, {64.0f, 0.0f}},
       .category = "Path",
       .description = "The way. The first point of a Line or open Spline is where the object starts.",
       .color = 0xFF78B4});
  proto->addField(
      "speed"_rkey,
      field{
          float{50.0f},
          attr<DisplayName>("Speed"),
          attr<Description>("Units per second along the way; negative goes backwards."),
          attr<Category>("Motion"),
          attr<Order>(20)});
  proto->addField(
      "mode"_rkey,
      field{
          "PingPong"_key,
          attr<DisplayName>("Mode"),
          attr<Description>("At the end: \"Once\" stops and turns Playing off, \"Loop\" starts over, \"PingPong\" "
                            "turns round. A closed way has no end under \"Loop\"."),
          attr<Enum>(Enum::table{{"Once", 0}, {"Loop", 1}, {"PingPong", 2}}),
          attr<Category>("Motion"),
          attr<Order>(21)});
  proto->addField(
      "wait"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Wait"),
          attr<Description>("Seconds to stand still at each point of a Line or Polygon and at each end."),
          attr<Category>("Motion"),
          attr<Order>(22)});
  proto->addField(
      "turn"_rkey,
      field{
          "None"_key,
          attr<DisplayName>("Turn"),
          attr<Description>("By the direction of travel: \"Face\" sets the pose's Facing, \"Rotate\" its rotation. A "
                            "body keeps its rotation."),
          attr<Enum>(Enum::table{{"None", 0}, {"Face", 1}, {"Rotate", 2}}),
          attr<Category>("Motion"),
          attr<Order>(23)});
  proto->addField(
      "distance"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Distance"),
          attr<Description>("Where it is along the way, before the object's scale. Advances by itself; may be set."),
          attr<Category>("Motion"),
          attr<Order>(24)});
  proto->addField(
      "playing"_rkey,
      field{
          true,
          attr<DisplayName>("Playing"),
          attr<Description>("Whether it moves. A walker that obeys gravity leaves this off and steers by "
                            "shape_closest() and shape_direction()."),
          attr<Category>("Motion"),
          attr<Order>(25)});
  // Save games only (store_progress()).
  proto->addField("progress"_rkey, field{std::vector<float>{}, attr<Hidden>()});
  proto->addField("progress_of"_rkey, field{key_t{}, attr<Hidden>()});
  proto->addMethod(
      "restart"_rkey,
      method{
          [](dynamic& self, const dynamic&) -> dynamic {
            follower(self).restart();
            return {};
          },
          attr<DisplayName>("restart"),
          attr<ScriptArgs>(std::vector<std::string>{}),
          attr<Description>("Starts the way again from where the object is now.")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Path Follower Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Scene"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("path"), 36));
  (*proto)[dynamic::CLASS].addAttribute(attr<ViewportIcon>("Paths", "", false));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Moves its object along a shape: patrols, moving platforms, saws, camera rails. Calls "
                        "on_path_end on the object's scripts at an end."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<path_follower_component>("genie"_key, "PathFollowerComponent"_key));
}

} // namespace bdg::genie
