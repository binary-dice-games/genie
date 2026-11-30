// MIT License © 2026 Binary Dice Games
/// @file light_component.cpp
/// @brief Registers the LightComponent prototype in the "genie" bison
///        namespace.
#include "src/scene/light_component.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/editor/editor_icons.hpp"

#include "src/math/field_vector_view.hpp"

namespace bdg::genie {

using namespace bdg::bison;

color3 light_component::color() const {
  return static_cast<color3>(color3_field_view(*cached_field(*this, color_field_, "color"_key)));
}

void register_light_component() {
  auto proto = dynamic_ptr{"LightComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("light"));
  proto->addField(
      "light_type"_rkey,
      field{
          "Point"_key,
          attr<DisplayName>("Light Type"),
          attr<Description>("\"Point\" (attenuated over \"range\"), \"Directional\" "
                            "(direction derived from the owning object's world rotation, tilted by "
                            "\"elevation\") or \"Ambient\" (color * intensity added to every lit pixel)."),
          attr<Enum>(Enum::table{{"Point", 0}, {"Directional", 1}, {"Ambient", 2}}),
          attr<Category>("Light")});
  proto->addField(
      "color"_rkey,
      field{
          std::vector<float>{1.0f, 1.0f, 1.0f},
          attr<DisplayName>("Color"),
          attr<Description>("Light color."),
          attr<Category>("Light"),
          attr<ColorField>()});
  proto->addField(
      "intensity"_rkey,
      field{
          float{1.0f},
          attr<DisplayName>("Intensity"),
          attr<Description>("Brightness multiplier."),
          attr<Category>("Light")});
  proto->addField(
      "range"_rkey,
      field{
          float{200.0f},
          attr<DisplayName>("Range"),
          attr<Description>("World-space attenuation radius. Meaningful only for \"Point\" lights."),
          attr<Category>("Light")});
  proto->addField(
      "elevation"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Elevation"),
          attr<Description>("Degrees the light tilts out of the scene plane toward the viewer side, "
                            "\"Directional\" only: 0 lights only normal-mapped slopes, 90 lights flat "
                            "surfaces fully, 30-60 suits sunlight or moonlight."),
          attr<Category>("Light")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Light Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Rendering"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("light"), 100));
  (*proto)[dynamic::CLASS].addAttribute(attr<ViewportIcon>("Lights", "color"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("A light source contributing to the deferred lighting pass."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<light_component>("genie"_key, "LightComponent"_key));
}

} // namespace bdg::genie
