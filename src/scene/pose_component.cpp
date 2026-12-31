// MIT License © 2026 Binary Dice Games
/// @file pose_component.cpp
/// @brief Registers the PoseComponent prototype and implements
///        pose_component::local_transform().
#include "src/scene/pose_component.hpp"
#include "src/net/net_attributes.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/editor/editor_icons.hpp"

#include <ui/ui_elements/object_inspector.hpp>

#include "src/math/field_vector_view.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/shown_image.hpp"

#include <iterator>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

/// A vec2 field's x, y. The common case (already a float vector) reads it
/// in place; vec2_field_view's coercion builds a default vector on every
/// call, a heap allocation per transform level.
vec2 read_or_coerce_vec2(field& f) {
  if (f.is<std::vector<float>>()) {
    const auto& v = f.as<std::vector<float>>();
    if (v.size() >= 2)
      return {v[0], v[1]};
  }
  return static_cast<vec2>(vec2_field_view(f));
}

/// `"facing"`'s values, by facing; registered, so that scripts read names.
const key_t kFacingKeys[] = {
    "South"_rkey, "SouthSouthEast"_rkey, "SouthEast"_rkey, "EastSouthEast"_rkey,
    "East"_rkey, "EastNorthEast"_rkey, "NorthEast"_rkey, "NorthNorthEast"_rkey,
    "North"_rkey, "NorthNorthWest"_rkey, "NorthWest"_rkey, "WestNorthWest"_rkey,
    "West"_rkey, "WestSouthWest"_rkey, "SouthWest"_rkey, "SouthSouthWest"_rkey};
static_assert(std::size(kFacingKeys) == kDirectionSlots);

} // namespace

transform2d pose_component::local_transform() {
  vec2 position = read_or_coerce_vec2(*ensured_field(*this, position_field_, "position"_key));
  float rotation = ensured_field(*this, rotation_field_, "rotation"_key)->as<float>();
  vec2 scale = read_or_coerce_vec2(*ensured_field(*this, scale_field_, "scale"_key));
  // Validated memo (spec/59_main_loop_performance/DESIGN.md section 3.3):
  // the linear part depends on rotation and scale only, which rarely
  // change, so it is rebuilt only when one of them differs from the last
  // call. Any write path (setter, field write, bison set) is covered.
  if (!linear_memo_valid_ || rotation != memo_rotation_ || scale.x != memo_scale_.x ||
      scale.y != memo_scale_.y) {
    memo_linear_ = transform2d::from_trs({0.0f, 0.0f}, rotation, scale);
    memo_rotation_ = rotation;
    memo_scale_ = scale;
    linear_memo_valid_ = true;
  }
  transform2d out = memo_linear_;
  out.tx = position.x;
  out.ty = position.y;
  return out;
}

vec3 pose_component::position() const {
  const field* f = cached_field(*this, position_field_, "position"_key);
  if (f && f->is<std::vector<float>>()) {
    const auto& v = f->as<std::vector<float>>();
    if (v.size() >= 2)
      return {v[0], v[1], v.size() >= 3 ? v[2] : 0.0f};
  }
  const vec2 xy = read_vec2_or(f, {0.0f, 0.0f});
  return {xy.x, xy.y, 0.0f};
}

namespace {

/// The position field's floats, grown to three (a raw field write may
/// have stored only x and y).
std::vector<float>& position_floats(field& f) {
  // The common case allocates nothing: as() would build its default first.
  auto* held = f.get<std::vector<float>>();
  auto& v = held ? *held : f.as<std::vector<float>>(std::vector<float>(3, 0.0f));
  if (v.size() < 3)
    v.resize(3, 0.0f);
  return v;
}

} // namespace

vec2 pose_component::sort_offset() const {
  return read_vec2_or(cached_field(*this, sort_offset_field_, "sort_offset"_key), {0.0f, 0.0f});
}

facing pose_component::facing() const {
  const field* f = cached_field(*this, facing_field_, "facing"_key);
  if (f && f->is<key_t>()) {
    const key_t value = f->as<key_t>();
    for (int i = 0; i < kDirectionSlots; ++i)
      if (kFacingKeys[i] == value)
        return static_cast<genie::facing>(i);
  }
  return genie::facing::south;
}

void pose_component::set_facing(genie::facing value) {
  if (value == facing())
    return;
  *ensured_field(*this, facing_field_, "facing"_key) = kFacingKeys[static_cast<int>(value)];
  mark_owner_dirty();
}

void pose_component::face(float x, float y) {
  const genie::facing current = facing();
  genie::facing nearest = nearest_facing({x, y}, current, 16);
  // Art of up to eight directions would show those between one side too long,
  // so they are kept for art that has them.
  if (static_cast<int>(nearest) % 2 != 0) {
    const object* owner = owner_object();
    if (!owner || directions_shown(*owner) < 16)
      nearest = nearest_facing({x, y}, current, 8);
  }
  if (nearest != current)
    set_facing(nearest);
}

void pose_component::set_position(float x, float y) {
  auto& v = position_floats(*ensured_field(*this, position_field_, "position"_key));
  v[0] = x;
  v[1] = y;
  mark_owner_dirty();
}

void pose_component::set_position(float x, float y, float z) {
  auto& v = position_floats(*ensured_field(*this, position_field_, "position"_key));
  v[0] = x;
  v[1] = y;
  v[2] = z;
  mark_owner_dirty();
}

void pose_component::set_z(float z) {
  auto& v = position_floats(*ensured_field(*this, position_field_, "position"_key));
  if (v[2] == z)
    return;
  v[2] = z;
  mark_owner_dirty();
}

void pose_component::set_position_rotation(float x, float y, float radians) {
  auto& v = position_floats(*ensured_field(*this, position_field_, "position"_key));
  v[0] = x;
  v[1] = y;
  *ensured_field(*this, rotation_field_, "rotation"_key) = radians;
  mark_owner_dirty();
}

void pose_component::set_rotation(float radians) {
  *ensured_field(*this, rotation_field_, "rotation"_key) = radians;
  mark_owner_dirty();
}

vec2 pose_component::scale() const {
  return read_vec2_or(cached_field(*this, scale_field_, "scale"_key), {1.0f, 1.0f});
}

void pose_component::set_scale(float x, float y) {
  vec2_field_view(*ensured_field(*this, scale_field_, "scale"_key)) = vec2{x, y};
  mark_owner_dirty();
}

void register_pose_component() {
  auto proto = dynamic_ptr{"PoseComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("pose"));
  proto->addField(
      "position"_rkey,
      field{
          std::vector<float>{0.0f, 0.0f, 0.0f},
          attr<Interpolated>(),
          attr<DisplayName>("Position"),
          attr<Description>("Local position (x, y, z) in world units: x sideways, y depth on the floor, z "
                            "height. Top views show the (x, y) plane, side views (x, z); the coordinate across "
                            "the physics plane gives the object's level or depth row (spec/56_scene_grid)."),
          attr<Category>("Transform"),
          attr<Order>(0),
          attr<ScriptSetter>("set_position")});
  proto->addField(
      "rotation"_rkey,
      field{
          float{0.0f},
          attr<Interpolated>(),
          attr<DisplayName>("Rotation"),
          attr<Description>("Local rotation, in radians (edited in degrees in the Inspector)."),
          attr<Category>("Transform"),
          attr<Order>(1),
          attr<wish::Angle>(),
          attr<ScriptSetter>("set_rotation")});
  proto->addField(
      "scale"_rkey,
      field{
          std::vector<float>{1.0f, 1.0f},
          attr<Interpolated>(),
          attr<DisplayName>("Scale"),
          attr<Description>("Local scale."),
          attr<Category>("Transform"),
          attr<Order>(2),
          attr<ScriptSetter>("set_scale")});
  proto->addField(
      "facing"_rkey,
      field{
          "South"_key,
          attr<Replicated>(),
          attr<DisplayName>("Facing"),
          attr<Description>("Where the object looks, relative to its parent: South is world +y, East +x. A sprite "
                            "that names a direction set (images ending in -down, -right, ...) shows the side each "
                            "view sees (spec/64_directional_sprites). Does not depend on Rotation."),
          attr<Enum>(Enum::table{{"South", 0}, {"SouthSouthEast", 1}, {"SouthEast", 2}, {"EastSouthEast", 3},
              {"East", 4}, {"EastNorthEast", 5}, {"NorthEast", 6}, {"NorthNorthEast", 7}, {"North", 8},
              {"NorthNorthWest", 9}, {"NorthWest", 10}, {"WestNorthWest", 11}, {"West", 12}, {"WestSouthWest", 13},
              {"SouthWest", 14}, {"SouthSouthWest", 15}}),
          attr<Category>("Transform"),
          attr<Order>(3)});
  proto->addField(
      "sort_order"_rkey,
      field{
          int32_t{0},
          attr<Replicated>(),
          attr<DisplayName>("Sort Order"),
          attr<Description>("In a layer sorted by Index, YSort or Axis: compared before position, higher "
                            "is drawn in front. Among an object's children, orders them before hierarchy "
                            "order."),
          attr<Category>("Sorting"),
          attr<Order>(4)});
  proto->addField(
      "sort_offset"_rkey,
      field{
          std::vector<float>{0.0f, 0.0f},
          attr<DisplayName>("Floor Pivot"),
          attr<Description>("Local offset from the object origin down to the floor point it stands on (its "
                            "feet): the point it is sorted by, the base that camera perspective scales it "
                            "about, and the base of its shadows. Leave at (0, 0) when the sprite pivot "
                            "already puts the origin at the feet; a flame above a torch uses the offset "
                            "down to the torch's base so both keep their place under perspective."),
          attr<Category>("Sorting"),
          attr<Order>(5)});
  proto->addMethod(
      "set_position"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            auto& pose = static_cast<pose_component&>(self);
            if (p.findField("z"_key))
              pose.set_position(p.as<float>("x"_key), p.as<float>("y"_key), p.as<float>("z"_key));
            else
              pose.set_position(p.as<float>("x"_key), p.as<float>("y"_key));
            return dynamic{};
          },
          attr<DisplayName>("set_position"),
          attr<ScriptArgs>(std::vector<std::string>{"x:float", "y:float", "z:float"}),
          attr<Description>("Set local position and mark the owning layer's affected mesh cells dirty. "
                            "Params: \"x\", \"y\" (float), optional \"z\" (float, height in world units; "
                            "kept when absent, so a vec2 moves the object on its floor).")});
  proto->addMethod(
      "face"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<pose_component&>(self).face(p.as<float>("x"_key), p.as<float>("y"_key));
            return dynamic{};
          },
          attr<DisplayName>("face"),
          attr<ScriptArgs>(std::vector<std::string>{"x:float", "y:float"}),
          attr<Description>("Look along a world vector (the parent's space for a child): sets \"facing\" to the "
                            "nearest of eight directions, or of sixteen when the object's art has them, or keeps "
                            "it for a zero vector. Params: \"x\", \"y\" (float).")});
  proto->addMethod(
      "set_rotation"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<pose_component&>(self).set_rotation(p.as<float>("radians"_key));
            return dynamic{};
          },
          attr<DisplayName>("set_rotation"),
          attr<ScriptArgs>(std::vector<std::string>{"radians:float"}),
          attr<Description>("Set local rotation (radians) and mark the owning layer's affected mesh cells "
                            "dirty. Params: \"radians\" (float).")});
  proto->addMethod(
      "set_scale"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<pose_component&>(self).set_scale(p.as<float>("x"_key), p.as<float>("y"_key));
            return dynamic{};
          },
          attr<DisplayName>("set_scale"),
          attr<ScriptArgs>(std::vector<std::string>{"x:float", "y:float"}),
          attr<Description>("Set local scale and mark the owning layer's affected mesh cells dirty. "
                            "Params: \"x\" (float), \"y\" (float).")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Pose Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Transform"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("pose")));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("Local position, rotation, and scale."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<pose_component>("genie"_key, "PoseComponent"_key));
}

} // namespace bdg::genie
