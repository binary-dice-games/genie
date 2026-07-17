// MIT License © 2026 Binary Dice Games
/// @file pose_component.cpp
/// @brief Registers the PoseComponent prototype and implements
///        pose_component::local_transform().
#include "src/scene/pose_component.hpp"

namespace bdg::genie {

using namespace bdg::bison;

transform2d pose_component::local_transform() const {
  vec2 position{(*this)["position_x"_key].as<float>(), (*this)["position_y"_key].as<float>()};
  float rotation = (*this)["rotation"_key].as<float>();
  vec2 scale{(*this)["scale_x"_key].as<float>(1.0f), (*this)["scale_y"_key].as<float>(1.0f)};
  return transform2d::from_trs(position, rotation, scale);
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
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Pose Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("Local position, rotation, and scale."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<pose_component>("genie"_key, "PoseComponent"_key));
}

} // namespace bdg::genie
