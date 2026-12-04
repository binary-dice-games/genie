// MIT License © 2026 Binary Dice Games
/// @file text_component.cpp
/// @brief Registers the TextComponent prototype and implements
///        text_component's local box and cached font resolution.
#include "src/scene/text_component.hpp"
#include "src/net/net_attributes.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/assets/asset_ref.hpp"
#include "src/editor/editor_icons.hpp"

#include <stdexcept>

#include "src/math/field_vector_view.hpp"

namespace bdg::genie {

using namespace bdg::bison;

rect text_component::local_rect() const {
  float width = cached_field_or<float>(*this, width_field_, "width"_key, 0.0f);
  float height = cached_field_or<float>(*this, height_field_, "height"_key, 0.0f);
  return rect{{-width * 0.5f, -height * 0.5f}, {width * 0.5f, height * 0.5f}};
}

color4 text_component::color() const {
  return static_cast<color4>(color4_field_view(*cached_field(*this, color_field_, "color"_key)));
}

void text_component::set_font_name(const std::string& name) {
  *ensured_field(*this, font_name_field_, "font_name"_key) = name;
  resolved_font_.reset();
}

font_asset* text_component::resolved_font(asset_manager& manager) {
  if (!resolved_font_) {
    const auto& name = cached_field(*this, font_name_field_, "font_name"_key)->as<std::string>();
    if (name.empty())
      return nullptr;
    try {
      resolved_font_ = std::dynamic_pointer_cast<font_asset>(manager.load(name, "FontAsset"_key));
    } catch (const std::runtime_error&) {
      return nullptr; // sandbox-escaping path
    }
  }
  return resolved_font_.get();
}

void register_text_component() {
  auto proto = dynamic_ptr{"TextComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("text"));
  proto->addField(
      "width"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Width"),
          attr<Description>("World-space width of the text box."),
          attr<Range>(0.0, 100000.0),
          attr<Step>(1.0),
          attr<Category>("Geometry")});
  proto->addField(
      "height"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Height"),
          attr<Description>("World-space height of the text box."),
          attr<Range>(0.0, 100000.0),
          attr<Step>(1.0),
          attr<Category>("Geometry")});
  proto->addField(
      "text"_rkey,
      field{
          std::string{""},
          attr<Replicated>(),
          attr<DisplayName>("Text"),
          attr<Description>("The string to render."),
          attr<Category>("Content"),
          attr<Multiline>(4)});
  proto->addField(
      "font_size"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Font Size"),
          attr<Description>("Glyph size in world units (0 = the font asset's own size)."),
          attr<Range>(0.0, 10000.0),
          attr<Step>(0.5),
          attr<Category>("Content")});
  proto->addField(
      "font_name"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Font"),
          attr<Description>("Lookup name of the font_asset this component references."),
          attr<Category>("Content"),
          attr<Hidden>(), // assigned through the Inspector's drop slot
          attr<AssetRef>("FontAsset", "set_font_name")});
  proto->addField(
      "color"_rkey,
      field{
          std::vector<float>{1.0f, 1.0f, 1.0f, 1.0f},
          attr<Replicated>(),
          attr<DisplayName>("Color"),
          attr<Description>("Tint."),
          attr<Category>("Appearance"),
          attr<ColorField>()});
  // Drawn in the frame since spec/34_post_processing (DESIGN section 3.8).
  proto->addField(
      "lit"_rkey,
      field{false, attr<DisplayName>("Lit"),
          attr<Description>("Lit by scene lights like a sprite; off = always shows its own colour."),
          attr<Category>("Appearance")});
  proto->addField(
      "align"_rkey,
      field{"Left"_key, attr<DisplayName>("Align"), attr<Description>("Horizontal alignment of each line."),
          attr<Enum>(Enum::table{{"Left", 0}, {"Center", 1}, {"Right", 2}}), attr<Category>("Appearance")});
  proto->addField(
      "outline_width"_rkey,
      field{float{0.0f}, attr<DisplayName>("Outline Width"),
          attr<Description>("Outline thickness as a fraction of the glyph size (SDF fonts only)."),
          attr<Range>(0.0, 0.4), attr<Category>("Appearance")});
  proto->addField(
      "outline_color"_rkey,
      field{std::vector<float>{0.0f, 0.0f, 0.0f, 1.0f}, attr<DisplayName>("Outline Color"),
          attr<Category>("Appearance"), attr<ColorField>()});
  proto->addField(
      "shadow_offset"_rkey,
      field{std::vector<float>{0.0f, 0.0f}, attr<DisplayName>("Shadow Offset"),
          attr<Description>("Drop shadow offset in local units; zero = no shadow."), attr<Category>("Appearance")});
  proto->addField(
      "shadow_color"_rkey,
      field{std::vector<float>{0.0f, 0.0f, 0.0f, 0.5f}, attr<DisplayName>("Shadow Color"),
          attr<Category>("Appearance"), attr<ColorField>()});
  proto->addMethod(
      "set_font_name"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<text_component&>(self).set_font_name(p.as<std::string>("name"_key));
            return dynamic{};
          },
          attr<DisplayName>("set_font_name"),
          attr<Description>("Set the font lookup name and invalidate the cached resolved font. Params: "
                            "\"name\" (string).")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Text Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Rendering"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("text"), 75));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("A world-space text label: a box, a string, a tint, and a font reference."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Component"_key,
      dynamic::make_factory<text_component>("genie"_key, "TextComponent"_key));
}

} // namespace bdg::genie
