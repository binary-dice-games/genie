// MIT License © 2026 Binary Dice Games
/// @file pose_component.cpp
/// @brief Registers the PoseComponent prototype and implements
///        pose_component::local_transform().
#include "src/scene/pose_component.hpp"

#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"

namespace bdg::genie {

using namespace bdg::bison;

transform2d pose_component::local_transform() const {
  vec2 position{(*this)["position_x"_key].as<float>(), (*this)["position_y"_key].as<float>()};
  float rotation = (*this)["rotation"_key].as<float>();
  vec2 scale{(*this)["scale_x"_key].as<float>(1.0f), (*this)["scale_y"_key].as<float>(1.0f)};
  return transform2d::from_trs(position, rotation, scale);
}

void pose_component::set_position(float x, float y) {
  (*this)["position_x"_key] = x;
  (*this)["position_y"_key] = y;
  mark_owner_dirty();
}

void pose_component::set_rotation(float radians) {
  (*this)["rotation"_key] = radians;
  mark_owner_dirty();
}

void pose_component::set_scale(float x, float y) {
  (*this)["scale_x"_key] = x;
  (*this)["scale_y"_key] = y;
  mark_owner_dirty();
}

void pose_component::mark_owner_dirty() const {
  auto owner_ud = std::dynamic_pointer_cast<component_owner>(getUserdata());
  if (!owner_ud || !owner_ud->owner)
    return;
  object& obj = *owner_ud->owner;
  auto parent_ud = std::dynamic_pointer_cast<object_parent>(obj.getUserdata());
  if (parent_ud && parent_ud->owning_layer)
    parent_ud->owning_layer->mark_dirty(obj);
}

void register_pose_component() {
  auto proto = dynamic_ptr{"PoseComponent"_key, {}};
  proto->addField(
      "position_x"_key,
      field{
          float{0.0f},
          attr<DisplayName>("Position X"),
          attr<Description>("Local X position."),
          attr<Category>("Transform")});
  proto->addField(
      "position_y"_key,
      field{
          float{0.0f},
          attr<DisplayName>("Position Y"),
          attr<Description>("Local Y position."),
          attr<Category>("Transform")});
  proto->addField(
      "rotation"_key,
      field{
          float{0.0f},
          attr<DisplayName>("Rotation"),
          attr<Description>("Local rotation, in radians."),
          attr<Category>("Transform")});
  proto->addField(
      "scale_x"_key,
      field{
          float{1.0f},
          attr<DisplayName>("Scale X"),
          attr<Description>("Local X scale."),
          attr<Category>("Transform")});
  proto->addField(
      "scale_y"_key,
      field{
          float{1.0f},
          attr<DisplayName>("Scale Y"),
          attr<Description>("Local Y scale."),
          attr<Category>("Transform")});
  proto->addField(
      "depth"_key,
      field{
          float{0.0f},
          attr<DisplayName>("Depth"),
          attr<Description>("Base depth for the deferred geometry pass. Final per-pixel depth "
                            "is this value plus a per-pixel offset sampled from the material's "
                            "depth_texture, letting overlapping quads interleave correctly via "
                            "a real depth test instead of draw order."),
          attr<Category>("Transform")});
  proto->addMethod(
      "set_position"_key,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<pose_component&>(self).set_position(p.as<float>("x"_key), p.as<float>("y"_key));
            return dynamic{};
          },
          attr<DisplayName>("set_position"),
          attr<Description>("Set local position and mark the owning layer's affected mesh cells dirty. "
                            "Params: \"x\" (float), \"y\" (float).")});
  proto->addMethod(
      "set_rotation"_key,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<pose_component&>(self).set_rotation(p.as<float>("radians"_key));
            return dynamic{};
          },
          attr<DisplayName>("set_rotation"),
          attr<Description>("Set local rotation (radians) and mark the owning layer's affected mesh cells "
                            "dirty. Params: \"radians\" (float).")});
  proto->addMethod(
      "set_scale"_key,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<pose_component&>(self).set_scale(p.as<float>("x"_key), p.as<float>("y"_key));
            return dynamic{};
          },
          attr<DisplayName>("set_scale"),
          attr<Description>("Set local scale and mark the owning layer's affected mesh cells dirty. "
                            "Params: \"x\" (float), \"y\" (float).")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Pose Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("Local position, rotation, and scale."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<pose_component>("genie"_key, "PoseComponent"_key));
}

} // namespace bdg::genie
