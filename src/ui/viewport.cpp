// MIT License © 2026 Binary Dice Games
/// @file viewport.cpp
/// @brief Registers the Viewport prototype in the "wish" bison namespace.
#include "src/ui/viewport.hpp"

#include "src/bison/bison_object.hpp"

#include <ui/ui_element.hpp>

namespace bdg::genie {

using namespace bdg::bison;

void register_viewport() {
  auto proto = dynamic_ptr{"Viewport"_rkey, {}};
  proto->addField(
      "scene"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Scene"),
          attr<Description>("Name of the scene to render, looked up via the session's scene_manager."),
          attr<Category>("Content")});
  proto->addField(
      "camera_position"_rkey,
      field{
          std::vector<float>{0.0f, 0.0f}, attr<DisplayName>("Camera Position"),
          attr<Description>("World-space camera center."), attr<Category>("Camera")});
  proto->addField(
      "camera_zoom"_rkey,
      field{
          1.0f, attr<DisplayName>("Camera Zoom"), attr<Description>("World-space camera zoom factor."),
          attr<Category>("Camera")});
  proto->addField(
      "width"_rkey,
      field{
          int32_t{0}, attr<DisplayName>("Width"), attr<Description>("Viewport width in pixels."),
          attr<Category>("Layout")});
  proto->addField(
      "height"_rkey,
      field{
          int32_t{0}, attr<DisplayName>("Height"), attr<Description>("Viewport height in pixels."),
          attr<Category>("Layout")});
  proto->addField(
      "gamma"_rkey,
      field{
          1.0f, attr<DisplayName>("Gamma"), attr<Description>("Post-process gamma applied to the rendered scene."),
          attr<Category>("Post-process")});
  proto->addField(
      "game_view"_rkey,
      field{
          false,
          attr<DisplayName>("Game View"),
          attr<Description>("Render through the scene's active CameraComponent (position, size, background, "
                            "post-processing) and hide all editor overlays: the in-game view."),
          attr<Category>("Camera")});
  proto->addField(
      "render_mode"_rkey,
      field{
          "Deferred"_key,
          attr<DisplayName>("Render Mode"),
          attr<Description>("\"Deferred\" (default, G-buffer + lighting pass, requires a renderer "
                            "implementing genie::deferred_capable_renderer -- see "
                            "spec/07_rendering/DESIGN.md's \"Deferred pipeline\" section) or "
                            "\"Forward\" (classic textured-quad draw list)."),
          attr<Category>("Rendering")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Viewport"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("Renders a scene into the UI tree."));
  dynamic::addClass(
      "wish"_key, std::move(proto), "Element"_key,
      dynamic::make_factory<wish::ui_element>("wish"_key, "Viewport"_key));
}

} // namespace bdg::genie
