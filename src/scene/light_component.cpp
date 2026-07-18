// MIT License © 2026 Binary Dice Games
/// @file light_component.cpp
/// @brief Registers the LightComponent prototype in the "genie" bison
///        namespace.
#include "src/scene/light_component.hpp"

namespace bdg::genie {

using namespace bdg::bison;

void register_light_component() {
  auto proto = dynamic_ptr{"LightComponent"_key, {}};
  proto->addField(
      "light_type"_key,
      field{
          "Point"_key,
          attr<DisplayName>("Light Type"),
          attr<Description>("\"Point\" (attenuated over \"range\") or \"Directional\" "
                            "(direction derived from the owning object's world rotation)."),
          attr<Category>("Light")});
  proto->addField(
      "color_r"_key,
      field{
          float{1.0f},
          attr<DisplayName>("Color Red"),
          attr<Description>("Light color red channel."),
          attr<Category>("Light")});
  proto->addField(
      "color_g"_key,
      field{
          float{1.0f},
          attr<DisplayName>("Color Green"),
          attr<Description>("Light color green channel."),
          attr<Category>("Light")});
  proto->addField(
      "color_b"_key,
      field{
          float{1.0f},
          attr<DisplayName>("Color Blue"),
          attr<Description>("Light color blue channel."),
          attr<Category>("Light")});
  proto->addField(
      "intensity"_key,
      field{
          float{1.0f},
          attr<DisplayName>("Intensity"),
          attr<Description>("Brightness multiplier."),
          attr<Category>("Light")});
  proto->addField(
      "range"_key,
      field{
          float{200.0f},
          attr<DisplayName>("Range"),
          attr<Description>("World-space attenuation radius. Meaningful only for \"Point\" lights."),
          attr<Category>("Light")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Light Component"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("A light source contributing to the deferred lighting pass."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<light_component>("genie"_key, "LightComponent"_key));
}

} // namespace bdg::genie
