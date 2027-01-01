// MIT License © 2026 Binary Dice Games
/// @file texture_filter_field.cpp
/// @brief Implementation of texture_filter_field.hpp.
#include "src/scene/texture_filter_field.hpp"

namespace bdg::genie {

using namespace bdg::bison;

void add_texture_filter_field(dynamic& proto, const char* category, int order) {
  (void)"Nearest"_rkey;
  (void)"Linear"_rkey;
  (void)"PixelArt"_rkey;
  proto.addField(
      "texture_filter"_rkey,
      field{
          "Inherit"_rkey,
          attr<DisplayName>("Texture Filter"),
          attr<Description>("How images are sampled. \"Nearest\": whole texels, for pixel art at whole-number zooms "
                            "(a HUD). \"Linear\": smooth. \"PixelArt\": sharp texels with antialiased edges, for "
                            "pixel art in perspective or isometric views, rotated or at any zoom. \"Inherit\": as "
                            "the layer, the project's render.texture_filter, then the atlas."),
          attr<Enum>(Enum::table{{"Inherit", 0}, {"Nearest", 1}, {"Linear", 2}, {"PixelArt", 3}}),
          attr<Category>(category),
          attr<Order>(order)});
}

std::optional<texture_filter> texture_filter_of(const dynamic& self, field_cache& cache) {
  const key_t name = cached_field_or<key_t>(self, cache, "texture_filter"_key, "Inherit"_key);
  if (name.id == "Linear"_key.id)
    return texture_filter::Linear;
  if (name.id == "Nearest"_key.id)
    return texture_filter::Nearest;
  if (name.id == "PixelArt"_key.id)
    return texture_filter::PixelArt;
  return std::nullopt;
}

} // namespace bdg::genie
