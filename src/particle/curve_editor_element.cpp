// MIT License © 2026 Binary Dice Games
/// @file curve_editor_element.cpp
/// @brief Registers the CurveEditor prototype in the "wish" bison namespace.
#include "src/particle/curve_editor_element.hpp"

#include "src/bison/bison_object.hpp"

#include <ui/ui_element.hpp>

namespace bdg::genie {

using namespace bdg::bison;

void register_curve_editor_element() {
  auto proto = dynamic_ptr{"CurveEditor"_rkey, {}};
  proto->addField(
      "keyframes"_rkey,
      field{
          std::vector<float>{},
          attr<DisplayName>("Keyframes"),
          attr<Description>("Flat (time, value...) keyframe floats -- working copy of the bound "
                            "curve field, live-mutated during a drag."),
          attr<Category>("Data")});
  proto->addField(
      "value_components"_rkey,
      field{
          int32_t{1},
          attr<DisplayName>("Value Components"),
          attr<Description>("Value channels per keyframe, excluding time."),
          attr<Category>("Data")});
  proto->addField(
      "stride"_rkey,
      field{
          int32_t{2},
          attr<DisplayName>("Stride"),
          attr<Description>("Floats per keyframe (1 + Value Components)."),
          attr<Category>("Data")});
  proto->addField(
      "interpolation"_rkey,
      field{
          "Linear"_key,
          attr<DisplayName>("Interpolation"),
          attr<Description>("\"Linear\" or \"Step\" -- how connecting segments are drawn, matching "
                            "the bound curve's actual runtime evaluation."),
          attr<Category>("Data")});
  proto->addField(
      "over_life"_rkey,
      field{
          false, attr<DisplayName>("Over Life"),
          attr<Description>("The time axis is a particle's life, from birth to death, and not seconds."),
          attr<Category>("Data")});
  proto->addField(
      "domain_max"_rkey,
      field{
          5.0f, attr<DisplayName>("Domain Max"), attr<Description>("Visible time-axis range, [0, Domain Max]."),
          attr<Category>("Layout")});
  proto->addField(
      "value_min"_rkey,
      field{
          0.0f, attr<DisplayName>("Value Min"), attr<Description>("Visible value-axis range minimum."),
          attr<Category>("Layout")});
  proto->addField(
      "value_max"_rkey,
      field{
          1.0f, attr<DisplayName>("Value Max"), attr<Description>("Visible value-axis range maximum."),
          attr<Category>("Layout")});
  proto->addField(
      "target_component_class"_rkey,
      field{
          key_t{0U},
          attr<DisplayName>("Target Component Class"),
          attr<Description>("The commit target's component class."),
          attr<Category>("Data")});
  proto->addField(
      "target_field"_rkey,
      field{
          key_t{0U}, attr<DisplayName>("Target Field"), attr<Description>("The commit target's field name."),
          attr<Category>("Data")});
  proto->addField(
      "width"_rkey,
      field{
          240.0f, attr<DisplayName>("Width"), attr<Description>("Plot area width in pixels; negative: the rest of the column."),
          attr<Category>("Layout")});
  proto->addField(
      "height"_rkey,
      field{
          120.0f, attr<DisplayName>("Height"), attr<Description>("Plot area height in pixels."),
          attr<Category>("Layout")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Curve Editor"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Drag-editable keyframe-curve widget, stamped by the Inspector for a "
                        "ParticleCurve-tagged field."));
  dynamic::addClass(
      "wish"_key, std::move(proto), "Element"_key,
      dynamic::make_factory<wish::ui_element>("wish"_key, "CurveEditor"_key));
}

} // namespace bdg::genie
