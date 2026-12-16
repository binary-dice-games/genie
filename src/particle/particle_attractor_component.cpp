// MIT License © 2026 Binary Dice Games
/// @file particle_attractor_component.cpp
/// @brief Registers the ParticleAttractorComponent prototype.
#include "src/particle/particle_attractor_component.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/editor/editor_icons.hpp"

namespace bdg::genie {

using namespace bdg::bison;

void register_particle_attractor_component() {
  auto proto = dynamic_ptr{"ParticleAttractorComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("attractor"));
  proto->addField(
      "shape"_rkey,
      field{
          "Point"_key,
          attr<DisplayName>("Shape"),
          attr<Description>("\"Point\" (this object's own world position) or \"Line\" (a segment "
                            "starting there, extending Length along local +X)."),
          attr<Enum>(Enum::table{{"Point", 0}, {"Line", 1}}),
          attr<Category>("Attraction"), attr<Order>(0)});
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
          attr<Description>("Linear falloff to zero force at this distance from the point/segment."),
          attr<Category>("Attraction"), attr<Order>(2)});
  proto->addField(
      "length"_rkey,
      field{
          float{200.0f},
          attr<DisplayName>("Length"),
          attr<Description>("\"Line\" shape only: how far the segment extends along local +X. "
                            "Ignored for \"Point\"."),
          attr<Category>("Attraction"), attr<Order>(3)});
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
