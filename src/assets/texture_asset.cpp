// MIT License © 2026 Binary Dice Games
/// @file texture_asset.cpp
/// @brief Registers the TextureAsset prototype in the "genie" bison namespace.
#include "src/assets/texture_asset.hpp"

namespace bdg::genie {

using namespace bdg::bison;

void register_texture_asset() {
  auto proto = dynamic_ptr{"TextureAsset"_key, {}};
  proto->addField(
      "path"_key,
      field{
          std::string{""},
          attr<DisplayName>("Path"),
          attr<Description>("Resource-relative file path of the image to load."),
          attr<Category>("Content"),
          attr<Required>()});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Texture Asset"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("An image resource loaded from disk."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Asset"_key,
      dynamic::make_factory<texture_asset>("genie"_key, "TextureAsset"_key));
}

} // namespace bdg::genie
