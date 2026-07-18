// MIT License © 2026 Binary Dice Games
/// @file viewport.cpp
/// @brief Registers the Viewport prototype in the "wish" bison namespace.
#include "src/ui/viewport.hpp"

#include "src/bison/bison_object.hpp"

#include <ui/ui_element.hpp>

namespace bdg::genie {

using namespace bdg::bison;

void register_viewport() {
  auto proto = dynamic_ptr{"Viewport"_key, {}};
  proto->addField(
      "scene"_key,
      field{
          std::string{""},
          attr<DisplayName>("Scene"),
          attr<Description>("Name of the scene to render, looked up via the session's scene_manager."),
          attr<Category>("Content")});
  proto->addField(
      "camera_x"_key,
      field{
          0.0f, attr<DisplayName>("Camera X"), attr<Description>("World-space camera center X."),
          attr<Category>("Camera")});
  proto->addField(
      "camera_y"_key,
      field{
          0.0f, attr<DisplayName>("Camera Y"), attr<Description>("World-space camera center Y."),
          attr<Category>("Camera")});
  proto->addField(
      "camera_zoom"_key,
      field{
          1.0f, attr<DisplayName>("Camera Zoom"), attr<Description>("World-space camera zoom factor."),
          attr<Category>("Camera")});
  proto->addField(
      "width"_key,
      field{
          int32_t{0}, attr<DisplayName>("Width"), attr<Description>("Viewport width in pixels."),
          attr<Category>("Layout")});
  proto->addField(
      "height"_key,
      field{
          int32_t{0}, attr<DisplayName>("Height"), attr<Description>("Viewport height in pixels."),
          attr<Category>("Layout")});
  proto->addField(
      "gamma"_key,
      field{
          1.0f, attr<DisplayName>("Gamma"), attr<Description>("Post-process gamma applied to the rendered scene."),
          attr<Category>("Post-process")});
  proto->addField(
      "render_mode"_key,
      field{
          "Forward"_key,
          attr<DisplayName>("Render Mode"),
          attr<Description>("\"Forward\" (default, classic textured-quad draw list) or \"Deferred\" "
                            "(G-buffer + lighting pass, requires a renderer implementing "
                            "genie::deferred_capable_renderer -- see DESIGN.md §12)."),
          attr<Category>("Rendering")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Viewport"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("Renders a scene into the UI tree."));
  dynamic::addClass(
      "wish"_key, std::move(proto), "Element"_key,
      dynamic::make_factory<wish::ui_element>("wish"_key, "Viewport"_key));
}

} // namespace bdg::genie
