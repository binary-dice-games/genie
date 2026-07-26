// MIT License © 2026 Binary Dice Games
/// @file animated_mesh_component.cpp
/// @brief Registers the AnimatedMeshComponent prototype and implements its
///        cached atlas resolution.
#include "src/scene/animated_mesh_component.hpp"

namespace bdg::genie {

using namespace bdg::bison;

void animated_mesh_component::set_image(const std::string& reference, asset_manager& manager) {
  (*this)["image"_key] = reference;
  resolved_atlas_.reset();
  resolved_atlas(manager);
}

atlas_asset* animated_mesh_component::resolved_atlas(asset_manager& manager) {
  if (resolved_atlas_)
    return resolved_atlas_.get();
  const auto& reference = (*this)["image"_key].as<std::string>();
  auto split = split_atlas_reference(reference);
  if (!split)
    return nullptr;
  resolved_atlas_ = std::dynamic_pointer_cast<atlas_asset>(manager.load(split->first, "AtlasAsset"_key));
  return resolved_atlas_.get();
}

std::string animated_mesh_component::base_name() const {
  const auto& reference = (*this)["image"_key].as<std::string>();
  auto split = split_atlas_reference(reference);
  return split ? split->second : std::string{};
}

std::string animated_mesh_component::atlas_path() const {
  const auto& reference = (*this)["image"_key].as<std::string>();
  auto split = split_atlas_reference(reference);
  return split ? split->first : std::string{};
}

void register_animated_mesh_component() {
  auto proto = dynamic_ptr{"AnimatedMeshComponent"_key, {}};
  proto->addField(
      "image"_key,
      field{
          std::string{""},
          attr<DisplayName>("Image"),
          attr<Description>("\"<atlas path>#<base name>\" reference naming the atlas and base image "
                            "whose animation frames (e.g. \"enemy_attack_01\") this component plays."),
          attr<Category>("Content")});
  proto->addField(
      "animation"_key,
      field{
          std::string{""},
          attr<DisplayName>("Animation"),
          attr<Description>("Selected animation name, e.g. \"attack\". Empty means nothing plays."),
          attr<Category>("Animation")});
  proto->addField(
      "frame_rate"_key,
      field{
          float{5.0f},
          attr<DisplayName>("Frame Rate"),
          attr<Description>("Playback speed, in frames per second."),
          attr<Category>("Animation")});
  proto->addField(
      "loop"_key,
      field{
          true,
          attr<DisplayName>("Loop"),
          attr<Description>("True repeats the animation indefinitely; false plays it \"Iterations\" "
                            "times then holds the last frame."),
          attr<Category>("Animation")});
  proto->addField(
      "iterations"_key,
      field{
          int32_t{1},
          attr<DisplayName>("Iterations"),
          attr<Description>("Number of full play-throughs before stopping, when Loop is false. "
                            "Ignored when Loop is true."),
          attr<Category>("Animation")});
  proto->addField(
      "playing"_key,
      field{
          true,
          attr<DisplayName>("Playing"),
          attr<Description>("Whether playback is actively advancing. Set to false to pause on the "
                            "current frame."),
          attr<Category>("Animation")});
  proto->addField(
      "r"_key,
      field{
          float{1.0f},
          attr<DisplayName>("Red"),
          attr<Description>("Tint red channel, multiplied over the current frame's texture."),
          attr<Category>("Appearance")});
  proto->addField(
      "g"_key,
      field{
          float{1.0f},
          attr<DisplayName>("Green"),
          attr<Description>("Tint green channel, multiplied over the current frame's texture."),
          attr<Category>("Appearance")});
  proto->addField(
      "b"_key,
      field{
          float{1.0f},
          attr<DisplayName>("Blue"),
          attr<Description>("Tint blue channel, multiplied over the current frame's texture."),
          attr<Category>("Appearance")});
  proto->addField(
      "a"_key,
      field{
          float{1.0f},
          attr<DisplayName>("Alpha"),
          attr<Description>("Tint alpha channel, multiplied over the current frame's texture."),
          attr<Category>("Appearance")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Animated Mesh Component"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Plays back a texture-atlas animation (selected animation + frame rate + "
                        "loop/iterations) over the owning object's mesh. Fires on_animation_start/"
                        "on_animation_end (bison method calling) and publishes animation_start/"
                        "animation_end through event_manager."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<animated_mesh_component>("genie"_key, "AnimatedMeshComponent"_key));
}

} // namespace bdg::genie
