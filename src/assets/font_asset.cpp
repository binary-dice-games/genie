// MIT License © 2026 Binary Dice Games
/// @file font_asset.cpp
/// @brief Registers the FontAsset prototype in the "genie" bison namespace,
///        and implements its SFNT-signature validation step.
#include "src/assets/font_asset.hpp"
#include "src/packaging/vfs.hpp"
#include "src/editor/editor_icons.hpp"

#include <array>
#include <fstream>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

/// @brief Known SFNT/OpenType leading 4-byte signatures: TrueType
///        (`0x00010000`), OpenType with CFF outlines (`"OTTO"`), older Mac
///        TrueType (`"true"`/`"typ1"`), and TrueType Collection (`"ttcf"`).
bool has_known_font_signature(const std::array<unsigned char, 4>& magic) {
  static constexpr std::array<std::array<unsigned char, 4>, 5> kSignatures{{
      {0x00, 0x01, 0x00, 0x00},
      {'O', 'T', 'T', 'O'},
      {'t', 'r', 'u', 'e'},
      {'t', 'y', 'p', '1'},
      {'t', 't', 'c', 'f'},
  }};
  for (const auto& sig : kSignatures) {
    if (magic == sig)
      return true;
  }
  return false;
}

} // namespace

bool font_asset::load_contents(const std::filesystem::path& resolved_path) {
  std::array<unsigned char, 4> magic{};
  if (vfs::read_prefix(resolved_path, magic.data(), magic.size()) != magic.size())
    return false;
  return has_known_font_signature(magic);
}

void register_font_asset() {
  auto proto = dynamic_ptr{"FontAsset"_rkey, {}};
  proto->addField(
      "path"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Path"),
          attr<Description>("Resource-relative file path of the TTF/OTF font to load."),
          attr<Category>("Content"),
          attr<Required>()});
  proto->addField(
      "size"_rkey,
      field{
          float{16.0f},
          attr<DisplayName>("Size"),
          attr<Description>("Base pixel size to rasterize the font at, before camera/object scaling."),
          attr<Category>("Content")});
  proto->addField(
      "rendering"_rkey,
      field{
          "Sdf"_key,
          attr<DisplayName>("Rendering"),
          attr<Description>("Sdf: signed-distance glyphs, sharp at any zoom, with outlines. Bitmap: glyphs "
                            "rasterized at the on-screen size and sampled nearest (pixel fonts)."),
          attr<Enum>(Enum::table{{"Sdf", 0}, {"Bitmap", 1}}),
          attr<Category>("Content")});
  proto->addField(
      "fallback_fonts"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Fallback Fonts"),
          attr<Description>("'|'-separated font file paths consulted, in order, for characters this font "
                            "lacks (e.g. a CJK font behind a Latin one)."),
          attr<Category>("Content")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Font Asset"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("font")));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("A TTF/OTF font resource loaded from disk."));
  dynamic::addClass(
      "genie"_key, std::move(proto), "Asset"_key, dynamic::make_factory<font_asset>("genie"_key, "FontAsset"_key));
}

} // namespace bdg::genie
