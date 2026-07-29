// MIT License © 2026 Binary Dice Games
/// @file particle_emitter_component.cpp
/// @brief Registers the ParticleEmitterComponent prototype and implements
///        its cached atlas resolution.
#include "src/particle/particle_emitter_component.hpp"

namespace bdg::genie {

using namespace bdg::bison;

void particle_emitter_component::set_image(const std::string& reference, asset_manager& manager) {
  (*this)["image"_key] = reference;
  resolved_atlas_.reset();
  resolved_atlas(manager);
}

atlas_asset* particle_emitter_component::resolved_atlas(asset_manager& manager) {
  if (resolved_atlas_)
    return resolved_atlas_.get();
  const auto& reference = (*this)["image"_key].as<std::string>();
  auto split = split_atlas_reference(reference);
  if (!split)
    return nullptr;
  resolved_atlas_ = std::dynamic_pointer_cast<atlas_asset>(manager.load(split->first, "AtlasAsset"_key));
  return resolved_atlas_.get();
}

std::string particle_emitter_component::base_name() const {
  const auto& reference = (*this)["image"_key].as<std::string>();
  auto split = split_atlas_reference(reference);
  return split ? split->second : std::string{};
}

std::string particle_emitter_component::atlas_path() const {
  const auto& reference = (*this)["image"_key].as<std::string>();
  auto split = split_atlas_reference(reference);
  return split ? split->first : std::string{};
}

void register_particle_emitter_component() {
  auto proto = dynamic_ptr{"ParticleEmitterComponent"_key, {}};
  proto->addField(
      "image"_key,
      field{
          std::string{""},
          attr<DisplayName>("Image"),
          attr<Description>("\"<atlas path>#<image name>\" reference naming the atlas image spawned "
                            "particles render as."),
          attr<Category>("Content")});
  proto->addField(
      "size"_key,
      field{
          float{8.0f},
          attr<DisplayName>("Size"),
          attr<Description>("World-space edge length of the (square) particle quad."),
          attr<Category>("Appearance")});
  proto->addField(
      "tint"_key,
      field{
          std::vector<float>{1.0f, 1.0f, 1.0f, 1.0f},
          attr<DisplayName>("Tint"),
          attr<Description>("Fixed per-particle tint."),
          attr<Category>("Appearance")});
  proto->addField(
      "life"_key,
      field{
          float{2.0f},
          attr<DisplayName>("Life"),
          attr<Description>("Seconds a particle survives after spawning."),
          attr<Category>("Spawning")});
  proto->addField(
      "spawn_rate"_key,
      field{
          float{10.0f},
          attr<DisplayName>("Spawn Rate"),
          attr<Description>("Particles spawned per second while Playing is true."),
          attr<Category>("Spawning")});
  proto->addField(
      "max_particles"_key,
      field{
          int32_t{500},
          attr<DisplayName>("Max Particles"),
          attr<Description>("Hard cap on this emitter's live particle count; spawns beyond it are "
                            "dropped silently."),
          attr<Category>("Spawning")});
  proto->addField(
      "initial_speed"_key,
      field{
          float{0.0f},
          attr<DisplayName>("Initial Speed"),
          attr<Description>("Fixed speed a spawned particle moves at, along the emitter's own local "
                            "+X direction."),
          attr<Category>("Spawning")});
  proto->addField(
      "playing"_key,
      field{
          true,
          attr<DisplayName>("Playing"),
          attr<Description>("Whether spawning is active. False stops new spawns; already-live "
                            "particles keep simulating until they expire."),
          attr<Category>("Spawning")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Particle Emitter Component"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Spawns particles at this object's world position, simulated by "
                        "particle_manager."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<particle_emitter_component>("genie"_key, "ParticleEmitterComponent"_key));
}

} // namespace bdg::genie
