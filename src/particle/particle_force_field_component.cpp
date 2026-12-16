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
          attr<Description>("Wind direction, normalized each tick (not required to be pre-normalized)."),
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
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Particle Force Field Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Effects"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("wind"), 80));
  (*proto)[dynamic::CLASS].addAttribute(attr<ViewportIcon>("Particles"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("A global, position-independent 'wind' applied to every live particle every "
                        "tick, regardless of distance."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<particle_force_field_component>("genie"_key, "ParticleForceFieldComponent"_key));
}

} // namespace bdg::genie
