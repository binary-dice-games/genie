// MIT License © 2026 Binary Dice Games
/// @file animated_sprite_component.cpp
/// @brief Registers the AnimatedSpriteComponent prototype and implements its
///        cached atlas resolution.
#include "src/scene/animated_sprite_component.hpp"
#include "src/net/net_attributes.hpp"
#include "src/animation/animatable.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/assets/asset_ref.hpp"
#include "src/editor/editor_icons.hpp"

#include "src/math/field_vector_view.hpp"

namespace bdg::genie {

using namespace bdg::bison;

void animated_sprite_component::set_image(const std::string& reference, asset_manager& manager) {
  *ensured_field(*this, image_field_, "image"_key) = reference;
  queue_sprite_sync();
  source(manager);
}

const std::string& animated_sprite_component::animation() const {
  static const std::string kNone;
  const field* f = cached_field(*this, animation_field_, "animation"_key);
  return f && f->is<std::string>() ? f->as<std::string>() : kNone;
}

const atlas_ref& animated_sprite_component::source(asset_manager& manager) {
  source_.update(manager, cached_field(*this, image_field_, "image"_key)->as<std::string>(), animation());
  return source_;
}

atlas_asset* animated_sprite_component::resolved_atlas(asset_manager& manager) {
  return source(manager).atlas();
}

std::string animated_sprite_component::base_name() const {
  const auto& reference = cached_field(*this, image_field_, "image"_key)->as<std::string>();
  auto split = split_atlas_reference(reference);
  return split ? split->second : std::string{};
}

std::string animated_sprite_component::atlas_path() const {
  const auto& reference = cached_field(*this, image_field_, "image"_key)->as<std::string>();
  auto split = split_atlas_reference(reference);
  return split ? split->first : std::string{};
}

void register_animated_sprite_component() {
  auto proto = dynamic_ptr{"AnimatedSpriteComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("anim"));
  proto->addField(
      "image"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Image"),
          attr<Description>("\"<atlas path>#<base name>\" reference naming the atlas and base image "
                            "whose animation frames (e.g. \"enemy_attack_01\") this component plays."),
          attr<Category>("Content"), attr<Order>(0),
          attr<Hidden>(), // assigned through the Inspector's drop slot
          attr<AssetRef>("AtlasImage")});
  proto->addField(
      "animation"_rkey,
      field{
          std::string{""},
          attr<Replicated>(),
          attr<DisplayName>("Animation"),
          attr<Description>("Selected animation name, e.g. \"attack\". Empty means nothing plays."),
          attr<Category>("Animation"), attr<Order>(1),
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
          attr<Category>("Animation"), attr<Order>(2)});
  proto->addField(
      "loop"_rkey,
      field{
          true,
          attr<Replicated>(),
          attr<DisplayName>("Loop"),
          attr<Description>("True repeats the animation indefinitely; false plays it \"Iterations\" "
                            "times then holds the last frame."),
          attr<Category>("Animation"), attr<Order>(3)});
  proto->addField(
      "iterations"_rkey,
      field{
          int32_t{1},
          attr<DisplayName>("Iterations"),
          attr<Description>("Number of full play-throughs before stopping, when Loop is false. "
                            "Ignored when Loop is true."),
          attr<Category>("Animation"), attr<Order>(4)});
  proto->addField(
      "playing"_rkey,
      field{
          true,
          attr<Replicated>(),
          attr<DisplayName>("Playing"),
          attr<Description>("Whether playback is actively advancing. Set to false to pause on the "
                            "current frame."),
          attr<Category>("Animation"), attr<Order>(5)});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Animated Sprite Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Animation"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("animation"), 60));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Plays back a texture-atlas animation (selected animation + frame rate + "
                        "loop/iterations) on the owning object's SpriteComponent, which keeps the "
                        "sprite's tint, emissive and shader. Fires on_animation_start/"
                        "on_animation_end (bison method calling) and publishes animation_start/"
                        "animation_end through event_manager."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<animated_sprite_component>("genie"_key, "AnimatedSpriteComponent"_key));
}

} // namespace bdg::genie
