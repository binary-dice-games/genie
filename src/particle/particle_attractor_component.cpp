// MIT License © 2026 Binary Dice Games
/// @file particle_attractor_component.cpp
/// @brief Registers the ParticleAttractorComponent prototype.
#include "src/particle/particle_attractor_component.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/scene/object.hpp"

namespace bdg::genie {

using namespace bdg::bison;

float particle_attractor_component::shape_line_length() const {
  const object* obj = owner_object();
  const float scale = obj ? obj->world_transform().apply_vector({1.0f, 0.0f}).length() : 1.0f;
  return scale > 1e-6f ? length() / scale : 0.0f;
}

void register_particle_attractor_component() {
  auto proto = dynamic_ptr{"ParticleAttractorComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("attractor"));
  register_shape_fields(*proto,
      {.kinds = {shape_kind::point, shape_kind::line, shape_kind::spline, shape_kind::circle, shape_kind::box,
           shape_kind::polygon},
          .default_shape = "Point",
          .width = 128.0f,
          .height = 128.0f,
          .radius = 64.0f,
          .order = 4,
          .description = "Particles are drawn to the nearest point of its outline.",
          .color = 0xC882FF});
  proto->addField(
      "strength"_rkey,
      field{
          float{100.0f},
          attr<DisplayName>("Strength"),
          attr<Description>("Force magnitude at zero distance. Positive attracts; negative repels."),
          attr<Category>("Attraction"), attr<Order>(1)});
  proto->addField(
      "falloff_radius"_rkey,
      field{
          float{200.0f},
          attr<DisplayName>("Falloff Radius"),
          attr<Description>("Linear falloff to zero force at this distance from the shape's outline, in world "
                            "units."),
          attr<Category>("Attraction"), attr<Order>(2)});
  proto->addField(
      "length"_rkey,
      field{
          float{200.0f},
          attr<DisplayName>("Length"),
          attr<Description>("Old size of a \"Line\" in world units: used while it has no points."),
          attr<Category>("Attraction"), attr<Order>(3), attr<Hidden>()});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Particle Attractor Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Effects"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("attractor"), 80));
  (*proto)[dynamic::CLASS].addAttribute(attr<ViewportIcon>("Particles"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Attracts or repels every live particle within its falloff radius, applied "
                        "by particle_manager each tick."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<particle_attractor_component>("genie"_key, "ParticleAttractorComponent"_key));
}

} // namespace bdg::genie
