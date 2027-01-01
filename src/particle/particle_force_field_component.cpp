// MIT License © 2026 Binary Dice Games
/// @file particle_force_field_component.cpp
/// @brief Registers the ParticleForceFieldComponent prototype.
#include "src/particle/particle_force_field_component.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/editor/editor_icons.hpp"

#include "src/math/field_vector_view.hpp"

namespace bdg::genie {

using namespace bdg::bison;

vec2 particle_force_field_component::direction() const {
  return as_vector<vec2>(*cached_field(*this, direction_field_, "direction"_key));
}

void register_particle_force_field_component() {
  auto proto = dynamic_ptr{"ParticleForceFieldComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("force_field"));
  proto->addField(
      "direction"_rkey,
      field{
          std::vector<float>{1.0f, 0.0f},
          attr<DisplayName>("Direction"),
          attr<Description>("Wind direction, of any length. In a scene with a vertical physics plane -Y is up."),
          attr<Category>("Wind"), attr<Order>(0)});
  proto->addField(
      "strength"_rkey,
      field{
          float{50.0f},
          attr<DisplayName>("Strength"),
          attr<Description>("Acceleration magnitude along Direction."),
          attr<Category>("Wind"), attr<Order>(1)});
  proto->addField(
      "turbulence"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Turbulence"),
          attr<Description>("Optional per-tick random jitter added on top of the steady directional "
                            "force."),
          attr<Category>("Wind"), attr<Order>(2)});
  proto->addField("direction_space"_rkey,
      field{"World"_rkey, attr<DisplayName>("Direction Space"),
          attr<Description>("\"World\": Direction is the same however the object is turned. \"Local\": it turns with "
                            "the object, as for a fan."),
          attr<Enum>(Enum::table{{"World", 0}, {"Local", 1}}), attr<Category>("Wind"), attr<Order>(0)});
  (void)"Local"_rkey;
  register_shape_fields(*proto,
      {.kinds = {shape_kind::box, shape_kind::circle, shape_kind::polygon, shape_kind::spline},
          .extra = {"Global"},
          .default_shape = "Global",
          .width = 128.0f,
          .height = 128.0f,
          .radius = 64.0f,
          .points = {{-64.0f, -64.0f}, {64.0f, -64.0f}, {64.0f, 64.0f}, {-64.0f, 64.0f}},
          .area = true,
          .order = 3,
          .description = "Where the wind blows; \"Global\" is everywhere.",
          .color = 0x96DCFF});
  proto->addField("falloff"_rkey,
      field{float{0.0f}, attr<DisplayName>("Falloff"),
          attr<Description>("Distance inside the shape's edge over which the wind rises to full strength, in the "
                            "object's space. 0 = a hard edge."),
          attr<Category>("Shape"), attr<Order>(12)});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Particle Force Field Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Effects"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("wind"), 80));
  (*proto)[dynamic::CLASS].addAttribute(attr<ViewportIcon>("Particles"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Wind that blows particles, everywhere or inside an area."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<particle_force_field_component>("genie"_key, "ParticleForceFieldComponent"_key));
}

} // namespace bdg::genie
