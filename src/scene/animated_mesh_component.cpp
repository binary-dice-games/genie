// MIT License © 2026 Binary Dice Games
/// @file animated_mesh_component.cpp
/// @brief Registers the AnimatedMeshComponent prototype and implements its
///        cached atlas resolution.
#include "src/scene/animated_mesh_component.hpp"
#include "src/net/net_attributes.hpp"
#include "src/animation/animatable.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/assets/asset_ref.hpp"
#include "src/editor/editor_icons.hpp"

#include "src/math/field_vector_view.hpp"

namespace bdg::genie {

using namespace bdg::bison;

void animated_mesh_component::set_image(const std::string& reference, asset_manager& manager) {
  *ensured_field(*this, image_field_, "image"_key) = reference;
  resolved_atlas_.reset();
  resolved_atlas(manager);
}

atlas_asset* animated_mesh_component::resolved_atlas(asset_manager& manager) {
  if (resolved_atlas_)
    return resolved_atlas_.get();
  const auto& reference = cached_field(*this, image_field_, "image"_key)->as<std::string>();
  auto split = split_atlas_reference(reference);
  if (!split)
    return nullptr;
  resolved_atlas_ = std::dynamic_pointer_cast<atlas_asset>(manager.load(split->first, "AtlasAsset"_key));
  return resolved_atlas_.get();
}

std::string animated_mesh_component::base_name() const {
  const auto& reference = cached_field(*this, image_field_, "image"_key)->as<std::string>();
  auto split = split_atlas_reference(reference);
  return split ? split->second : std::string{};
}

std::string animated_mesh_component::atlas_path() const {
  const auto& reference = cached_field(*this, image_field_, "image"_key)->as<std::string>();
  auto split = split_atlas_reference(reference);
  return split ? split->first : std::string{};
}

color4 animated_mesh_component::color() const {
  return static_cast<color4>(color4_field_view(*cached_field(*this, color_field_, "color"_key)));
}

void register_animated_mesh_component() {
  auto proto = dynamic_ptr{"AnimatedMeshComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("anim"));
  proto->addField(
      "image"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Image"),
          attr<Description>("\"<atlas path>#<base name>\" reference naming the atlas and base image "
                            "whose animation frames (e.g. \"enemy_attack_01\") this component plays."),
          attr<Category>("Content"),
          attr<Hidden>(), // assigned through the Inspector's drop slot
          attr<AssetRef>("AtlasImage")});
  proto->addField(
      "animation"_rkey,
      field{
          std::string{""},
          attr<Replicated>(),
          attr<DisplayName>("Animation"),
          attr<Description>("Selected animation name, e.g. \"attack\". Empty means nothing plays."),
          attr<Category>("Animation"),
          // The choice list is computed at Inspector-build time from the
          // currently-resolved atlas (see inspector_window.cpp), which
          // ObjectInspector's static reflection can't discover -- the
          // Inspector keeps its own dedicated animation-name Combo row for
          // this field instead of the generic InputText dispatch.
          attr<Hidden>(),
          attr<Animatable>()});
  proto->addField(
      "frame_rate"_rkey,
      field{
          float{5.0f},
          attr<Replicated>(),
          attr<DisplayName>("Frame Rate"),
          attr<Description>("Playback speed, in frames per second."),
          attr<Category>("Animation")});
  proto->addField(
      "loop"_rkey,
      field{
          true,
          attr<Replicated>(),
          attr<DisplayName>("Loop"),
          attr<Description>("True repeats the animation indefinitely; false plays it \"Iterations\" "
                            "times then holds the last frame."),
          attr<Category>("Animation")});
  proto->addField(
      "iterations"_rkey,
      field{
          int32_t{1},
          attr<DisplayName>("Iterations"),
          attr<Description>("Number of full play-throughs before stopping, when Loop is false. "
                            "Ignored when Loop is true."),
          attr<Category>("Animation")});
  proto->addField(
      "playing"_rkey,
      field{
          true,
          attr<Replicated>(),
          attr<DisplayName>("Playing"),
          attr<Description>("Whether playback is actively advancing. Set to false to pause on the "
                            "current frame."),
          attr<Category>("Animation")});
  proto->addField(
      "color"_rkey,
      field{
          std::vector<float>{1.0f, 1.0f, 1.0f, 1.0f},
          attr<Replicated>(),
          attr<DisplayName>("Color"),
          attr<Description>("Tint, multiplied over the current frame's texture."),
          attr<Category>("Appearance"),
          attr<ColorField>()});
  proto->addField(
      "emissive"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Emissive"),
          attr<Description>("0 = lit by the scene's lights, 1 = drawn at full albedo regardless of "
                            "lighting (flames, glowing creatures); values between blend the two."),
          attr<Range>(0.0, 1.0),
          attr<Category>("Appearance")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Animated Mesh Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Animation"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("animation"), 60));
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
