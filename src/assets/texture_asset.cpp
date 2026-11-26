// MIT License © 2026 Binary Dice Games
/// @file texture_asset.cpp
/// @brief Registers the TextureAsset prototype in the "genie" bison namespace,
///        and implements its stb_image-based decode/validation step.
#include "src/assets/texture_asset.hpp"
#include "src/editor/editor_icons.hpp"

#include <stb_image.h>

#include <fstream>
#include <iterator>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;

bool texture_asset::load_contents(const std::filesystem::path& resolved_path) {
  std::ifstream file(resolved_path, std::ios::binary);
  std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
  if (!file || bytes.empty())
    return false;

  int w = 0, h = 0, channels = 0;
  unsigned char* pixels = stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &channels, 4);
  if (!pixels)
    return false;
  stbi_image_free(pixels);
  return true;
}

void register_texture_asset() {
  auto proto = dynamic_ptr{"TextureAsset"_rkey, {}};
  proto->addField(
      "path"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Path"),
          attr<Description>("Resource-relative file path of the image to load."),
          attr<Category>("Content"),
          attr<Required>()});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Texture Asset"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(wish_icon("image")));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("An image resource loaded from disk."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      "Asset"_key,
      dynamic::make_factory<texture_asset>("genie"_key, "TextureAsset"_key));
}

} // namespace bdg::genie
