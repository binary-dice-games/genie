// MIT License © 2026 Binary Dice Games
/// @file video_asset.cpp
/// @brief Registers the VideoAsset prototype in the "genie" bison namespace,
///        and implements its magic-bytes validation step.
#include "src/assets/video_asset.hpp"
#include "src/packaging/vfs.hpp"
#include "src/editor/editor_icons.hpp"

#include <array>
#include <cstring>
#include <fstream>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

// Reads up to @p buf.size() bytes into @p buf, returning the number of bytes
// actually read (may be fewer than requested for a short file).
std::size_t read_leading_bytes(const std::filesystem::path& path, std::array<unsigned char, 12>& buf) {
  return vfs::read_prefix(path, buf.data(), buf.size());
}

bool looks_like_ogg(const std::array<unsigned char, 12>& magic, std::size_t n) {
  return n >= 4 && std::memcmp(magic.data(), "OggS", 4) == 0;
}

} // namespace

bool video_asset::load_contents(const std::filesystem::path& resolved_path) {
  std::array<unsigned char, 12> magic{};
  std::size_t n = read_leading_bytes(resolved_path, magic);
  if (n == 0)
    return false;
  return looks_like_ogg(magic, n);
}

void register_video_asset() {
  auto proto = dynamic_ptr{"VideoAsset"_rkey, {}};
  proto->addField(
      "path"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Path"),
          attr<Description>("Resource-relative file path of the Ogg Theora (.ogv) video to load."),
          attr<Category>("Content"),
          attr<Required>()});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Video Asset"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("video")));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("An Ogg Theora video resource (.ogv) loaded from disk."));
  dynamic::addClass(
      "genie"_key, std::move(proto), "Asset"_key, dynamic::make_factory<video_asset>("genie"_key, "VideoAsset"_key));
}

} // namespace bdg::genie
