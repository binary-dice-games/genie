// MIT License © 2026 Binary Dice Games
/// @file video_asset.cpp
/// @brief Registers the VideoAsset prototype in the "genie" bison namespace,
///        and implements its magic-bytes validation step.
#include "src/assets/video_asset.hpp"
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
  std::ifstream file(path, std::ios::binary);
  file.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(buf.size()));
  return static_cast<std::size_t>(file.gcount());
}

bool looks_like_mp4(const std::array<unsigned char, 12>& magic, std::size_t n) {
  // ISO base media file format (MP4/MOV/M4V/...): a 32-bit box size followed
  // by an "ftyp" box type at byte offset 4.
  return n >= 8 && std::memcmp(magic.data() + 4, "ftyp", 4) == 0;
}

bool looks_like_webm(const std::array<unsigned char, 12>& magic, std::size_t n) {
  // EBML header, shared by WebM and Matroska containers.
  return n >= 4 && magic[0] == 0x1A && magic[1] == 0x45 && magic[2] == 0xDF && magic[3] == 0xA3;
}

bool looks_like_ogg(const std::array<unsigned char, 12>& magic, std::size_t n) {
  return n >= 4 && std::memcmp(magic.data(), "OggS", 4) == 0;
}

bool looks_like_avi(const std::array<unsigned char, 12>& magic, std::size_t n) {
  // RIFF container, "AVI " form type at offset 8 -- same RIFF structure as
  // WAV (sound_asset::looks_like_wav()), distinguished only by the form
  // type ("WAVE" there, "AVI " here).
  return n == magic.size() && std::memcmp(magic.data(), "RIFF", 4) == 0 && std::memcmp(magic.data() + 8, "AVI ", 4) == 0;
}

} // namespace

bool video_asset::load_contents(const std::filesystem::path& resolved_path) {
  std::array<unsigned char, 12> magic{};
  std::size_t n = read_leading_bytes(resolved_path, magic);
  if (n == 0)
    return false;
  return looks_like_mp4(magic, n) || looks_like_webm(magic, n) || looks_like_ogg(magic, n) || looks_like_avi(magic, n);
}

void register_video_asset() {
  auto proto = dynamic_ptr{"VideoAsset"_rkey, {}};
  proto->addField(
      "path"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Path"),
          attr<Description>("Resource-relative file path of the MP4/WebM/Ogg/AVI video to load."),
          attr<Category>("Content"),
          attr<Required>()});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Video Asset"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("video")));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("A video resource (MP4/WebM/Ogg/AVI) loaded from disk."));
  dynamic::addClass(
      "genie"_key, std::move(proto), "Asset"_key, dynamic::make_factory<video_asset>("genie"_key, "VideoAsset"_key));
}

} // namespace bdg::genie
