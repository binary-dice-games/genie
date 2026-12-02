// MIT License © 2026 Binary Dice Games
/// @file light_component.cpp
/// @brief Registers the LightComponent prototype in the "genie" bison
///        namespace.
#include "src/scene/light_component.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/editor/editor_icons.hpp"

#include "src/math/field_vector_view.hpp"

#include <algorithm>

namespace bdg::genie {

using namespace bdg::bison;

color3 light_component::color() const {
  return static_cast<color3>(color3_field_view(*cached_field(*this, color_field_, "color"_key)));
}

vec2 light_component::floor_pivot() const {
  return read_vec2_or(cached_field(*this, floor_pivot_field_, "floor_pivot"_key), {0.0f, 0.0f});
}

light_placement light_component::placement(const transform2d& world, float pose_depth) const {
  const vec2 position{world.tx, world.ty};
  const vec2 pivot = floor_pivot();
  if (pivot.x == 0.0f && pivot.y == 0.0f)
    return {position, pose_depth};
  const vec2 floor = world.apply(pivot);
  return {floor, std::max(floor.y - position.y, 1.0f)};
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
      "floor_pivot"_rkey,
      field{
          std::vector<float>{0.0f, 0.0f},
          attr<DisplayName>("Floor Pivot"),
          attr<Description>("\"Point\" only: offset from the light down to the floor point it stands on, "
                            "for example {0, 40} for a torch flame 40 units up. Sets the light's height and "
                            "decides which sprites it is in front of. {0, 0} uses the object's depth as "
                            "height instead."),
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
  proto->addField(
      "cast_shadows"_rkey,
      field{
          false,
          attr<DisplayName>("Cast Shadows"),
          attr<Description>("Sprites with \"Cast Shadows\" on throw shadows away from this light. Shadow "
                            "length follows the light's height (Point: \"floor_pivot\"; Directional: "
                            "\"elevation\"). At most 4 lights per viewport cast shadows."),
          attr<Category>("Shadows")});
  proto->addField(
      "shadow_range"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Shadow Range"),
          attr<Description>("Point lights: casters farther than this from the light are ignored and shadows "
                            "fade out near it. 0 uses \"Range\"."),
          attr<Range>(0.0, 100000.0),
          attr<Category>("Shadows")});
  proto->addField(
      "shadow_max_length"_rkey,
      field{
          float{128.0f},
          attr<DisplayName>("Shadow Max Length"),
          attr<Description>("Longest shadow, in world units. Bounds the shadows of low (grazing) lights."),
          attr<Range>(0.0, 100000.0),
          attr<Category>("Shadows")});
  proto->addField(
      "shadow_strength"_rkey,
      field{
          float{1.0f},
          attr<DisplayName>("Shadow Strength"),
          attr<Description>("How much of this light a shadow removes: 1 removes all of it, 0 nothing. "
                            "Ambient light is never shadowed."),
          attr<Range>(0.0, 1.0),
          attr<Step>(0.05),
          attr<Category>("Shadows")});
  proto->addField(
      "shadow_softness"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Shadow Softness"),
          attr<Description>("Penumbra width in world units. 0 gives hard shadow edges."),
          attr<Range>(0.0, 1000.0),
          attr<Step>(0.5),
          attr<Category>("Shadows")});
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
