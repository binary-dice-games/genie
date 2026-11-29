// MIT License © 2026 Binary Dice Games
/// @file camera_component.cpp
/// @brief Registers the CameraComponent prototype.
#include "src/scene/camera_component.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/math/field_vector_view.hpp"

#include <algorithm>
#include <cmath>

namespace bdg::genie {

using namespace bdg::bison;

bool camera_component::clears() const {
  return get_as<key_t>("clear_flags"_key, "SolidColor"_key).id == "SolidColor"_key.id;
}

color4 camera_component::background_color() const {
  auto* f = findField("background_color"_key);
  return f ? static_cast<color4>(color4_field_view(const_cast<field&>(*f))) : color4{0.1f, 0.1f, 0.12f, 1.0f};
}

camera_component::pixel_view camera_component::snap_to_pixels(
    vec2 position, float zoom, float viewport_w, float viewport_h) {
  // A few pixels of window padding must not drop 2x to 1x: whole steps
  // within 6% count (720 px tall / 360 units through a padded panel).
  const float z = std::max(1.0f, std::floor(zoom * 1.06f));
  // screen = (world - p) * z + v/2 is integral for integral world when
  // p * z - v/2 is integral: round that, then solve for p.
  auto snap = [z](float p, float v) { return (std::round(p * z - v * 0.5f) + v * 0.5f) / z; };
  return {{snap(position.x, viewport_w), snap(position.y, viewport_h)}, z};
}

color3 camera_component::color_filter() const {
  auto* f = findField("color_filter"_key);
  return f ? static_cast<color3>(color3_field_view(const_cast<field&>(*f))) : color3{1.0f, 1.0f, 1.0f};
}

void register_camera_component() {
  auto proto = dynamic_ptr{"CameraComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("camera"));
  proto->addField(
      "enabled"_rkey,
      field{true, attr<DisplayName>("Enabled"), attr<Description>("Disabled cameras are never the active one."),
          attr<Category>("Camera")});
  proto->addField(
      "priority"_rkey,
      field{int32_t{0}, attr<DisplayName>("Priority"),
          attr<Description>("The enabled camera with the highest priority renders the game (Unity: Depth)."),
          attr<Category>("Camera")});
  proto->addField(
      "orthographic_size"_rkey,
      field{float{360.0f}, attr<DisplayName>("Size"),
          attr<Description>("World units from the view centre to its top edge (Unity: Orthographic Size)."),
          attr<Range>(0.001, 100000.0), attr<Category>("Camera")});
  proto->addField(
      "clear_flags"_rkey,
      field{"SolidColor"_key, attr<DisplayName>("Clear Flags"),
          attr<Description>("\"SolidColor\" paints the background colour first; \"DontClear\" leaves it."),
          attr<Enum>(Enum::table{{"SolidColor", 0}, {"DontClear", 1}}), attr<Category>("Camera")});
  proto->addField(
      "background_color"_rkey,
      field{std::vector<float>{0.1f, 0.1f, 0.12f, 1.0f}, attr<DisplayName>("Background"),
          attr<Description>("Colour drawn behind the scene."), attr<Category>("Camera"), attr<ColorField>()});
  proto->addField(
      "pixel_snap"_rkey,
      field{false, attr<DisplayName>("Pixel Snap"),
          attr<Description>("Pixel-art mode: integer zoom (screen pixels per world unit) and a position "
                            "snapped so texel edges land on screen pixels."),
          attr<Category>("Camera")});
  proto->addField(
      "gamma"_rkey,
      field{float{1.0f}, attr<DisplayName>("Gamma"), attr<Description>("Gamma post-process (1 = unchanged)."),
          attr<Range>(0.1, 4.0), attr<Category>("Post-processing")});
  proto->addField(
      "exposure"_rkey,
      field{float{1.0f}, attr<DisplayName>("Exposure"), attr<Description>("Linear brightness multiplier."),
          attr<Range>(0.0, 8.0), attr<Category>("Post-processing")});
  proto->addField(
      "color_filter"_rkey,
      field{std::vector<float>{1.0f, 1.0f, 1.0f}, attr<DisplayName>("Color Filter"),
          attr<Description>("Multiplies the final image by this colour."), attr<Category>("Post-processing"),
          attr<ColorField>()});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Camera Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Rendering"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("camera"), 95));
  (*proto)[dynamic::CLASS].addAttribute(attr<ViewportIcon>("Cameras", ""));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("The camera the Game view and the game player render through."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<camera_component>("genie"_key, "CameraComponent"_key));
}

} // namespace bdg::genie
