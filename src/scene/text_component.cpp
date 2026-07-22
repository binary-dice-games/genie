// MIT License © 2026 Binary Dice Games
/// @file text_component.cpp
/// @brief Registers the TextComponent prototype and implements
///        text_component's local box and cached font resolution.
#include "src/scene/text_component.hpp"

namespace bdg::genie {

using namespace bdg::bison;

rect text_component::local_rect() const {
  float width = (*this)["width"_key].as<float>(0.0f);
  float height = (*this)["height"_key].as<float>(0.0f);
  return rect{{-width * 0.5f, -height * 0.5f}, {width * 0.5f, height * 0.5f}};
}

void text_component::set_font_name(const std::string& name) {
  (*this)["font_name"_key] = name;
  resolved_font_.reset();
}

font_asset* text_component::resolved_font(asset_manager& manager) {
  if (!resolved_font_) {
    const auto& name = (*this)["font_name"_key].as<std::string>();
    if (name.empty())
      return nullptr;
    resolved_font_ = std::dynamic_pointer_cast<font_asset>(manager.find(name, "FontAsset"_key));
  }
  return resolved_font_.get();
}

void register_text_component() {
  auto proto = dynamic_ptr{"TextComponent"_key, {}};
  proto->addField(
      "width"_key,
      field{
          float{0.0f},
          attr<DisplayName>("Width"),
          attr<Description>("World-space width of the text box."),
          attr<Category>("Geometry")});
  proto->addField(
      "height"_key,
      field{
          float{0.0f},
          attr<DisplayName>("Height"),
          attr<Description>("World-space height of the text box."),
          attr<Category>("Geometry")});
  proto->addField(
      "text"_key,
      field{
          std::string{""},
          attr<DisplayName>("Text"),
          attr<Description>("The string to render."),
          attr<Category>("Content")});
  proto->addField(
      "font_name"_key,
      field{
          std::string{""},
          attr<DisplayName>("Font"),
          attr<Description>("Lookup name of the font_asset this component references."),
          attr<Category>("Content")});
  proto->addField(
      "r"_key, field{float{1.0f}, attr<DisplayName>("Red"), attr<Description>("Tint red channel."),
                     attr<Category>("Appearance")});
  proto->addField(
      "g"_key, field{float{1.0f}, attr<DisplayName>("Green"), attr<Description>("Tint green channel."),
                     attr<Category>("Appearance")});
  proto->addField(
      "b"_key, field{float{1.0f}, attr<DisplayName>("Blue"), attr<Description>("Tint blue channel."),
                     attr<Category>("Appearance")});
  proto->addField(
      "a"_key, field{float{1.0f}, attr<DisplayName>("Alpha"), attr<Description>("Tint alpha channel."),
                     attr<Category>("Appearance")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Text Component"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("A world-space text label: a box, a string, a tint, and a font reference."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<text_component>("genie"_key, "TextComponent"_key));
}

} // namespace bdg::genie
