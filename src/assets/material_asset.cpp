// MIT License © 2026 Binary Dice Games
/// @file material_asset.cpp
/// @brief Registers the MaterialAsset prototype in the "genie" bison namespace.
#include "src/assets/material_asset.hpp"

namespace bdg::genie {

using namespace bdg::bison;

void register_material_asset() {
  auto proto = dynamic_ptr{"MaterialAsset"_key, {}};
  proto->addField(
      "texture"_key,
      field{
          dynamic_ptr{},
          attr<DisplayName>("Texture"),
          attr<Description>("Reference to the texture_asset this material draws."),
          attr<Category>("Content")});
  proto->addField(
      "normal_texture"_key,
      field{
          dynamic_ptr{},
          attr<DisplayName>("Normal Texture"),
          attr<Description>("Optional reference to a texture_asset supplying per-pixel normals "
                            "for the deferred lighting pass. Null means a flat (0,0,1) normal."),
          attr<Category>("Content")});
  proto->addField(
      "depth_texture"_key,
      field{
          dynamic_ptr{},
          attr<DisplayName>("Depth Texture"),
          attr<Description>("Optional reference to a texture_asset supplying a per-pixel depth "
                            "offset added to this quad's pose_component depth in the deferred "
                            "geometry pass. Null means a zero offset."),
          attr<Category>("Content")});
  proto->addField(
      "r"_key,
      field{
          float{1.0f},
          attr<DisplayName>("Red"),
          attr<Description>("Tint red channel, multiplied over the texture."),
          attr<Category>("Appearance")});
  proto->addField(
      "g"_key,
      field{
          float{1.0f},
          attr<DisplayName>("Green"),
          attr<Description>("Tint green channel, multiplied over the texture."),
          attr<Category>("Appearance")});
  proto->addField(
      "b"_key,
      field{
          float{1.0f},
          attr<DisplayName>("Blue"),
          attr<Description>("Tint blue channel, multiplied over the texture."),
          attr<Category>("Appearance")});
  proto->addField(
      "a"_key,
      field{
          float{1.0f},
          attr<DisplayName>("Alpha"),
          attr<Description>("Tint alpha channel, multiplied over the texture."),
          attr<Category>("Appearance")});
  proto->addField(
      "shader"_key,
      field{
          key_t{0U},
          attr<DisplayName>("Shader"),
          attr<Description>("Placeholder shader selector; unused this iteration -- every "
                            "material renders as an alpha-blended textured quad. Reserved "
                            "as the extension point for iteration 2."),
          attr<Category>("Advanced")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Material Asset"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("A texture reference plus a tint."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Asset"_key,
      dynamic::make_factory<material_asset>("genie"_key, "MaterialAsset"_key));
}

} // namespace bdg::genie
