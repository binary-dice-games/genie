// MIT License © 2026 Binary Dice Games
/// @file sound_asset.cpp
/// @brief Registers the SoundAsset prototype in the "genie" bison namespace,
///        and implements its magic-bytes validation step.
#include "src/assets/sound_asset.hpp"
#include "src/packaging/vfs.hpp"
#include "src/editor/editor_icons.hpp"

#include <array>
#include <cstring>
#include <fstream>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

// Enough for the longest check: an Ogg page header (27 bytes), its one-entry
// segment table and the start of the first packet.
using magic_bytes = std::array<unsigned char, 35>;

// Reads up to @p buf.size() bytes into @p buf, returning the number of bytes
// actually read (may be fewer than requested for a short file).
std::size_t read_leading_bytes(const std::filesystem::path& path, magic_bytes& buf) {
  return vfs::read_prefix(path, buf.data(), buf.size());
}

bool looks_like_wav(const magic_bytes& magic, std::size_t n) {
  return n >= 12 && std::memcmp(magic.data(), "RIFF", 4) == 0 && std::memcmp(magic.data() + 8, "WAVE", 4) == 0;
}

bool looks_like_flac(const magic_bytes& magic, std::size_t n) {
  return n >= 4 && std::memcmp(magic.data(), "fLaC", 4) == 0;
}

// The first page of an Ogg stream holds the codec's identification packet
// alone, so Opus or Theora in an Ogg container is told apart here.
bool looks_like_ogg_vorbis(const magic_bytes& magic, std::size_t n) {
  return n == magic.size() && std::memcmp(magic.data(), "OggS", 4) == 0 && magic[26] == 1 &&
      std::memcmp(magic.data() + 28, "\x01vorbis", 7) == 0;
}

bool looks_like_mp3(const magic_bytes& magic, std::size_t n) {
  if (n >= 3 && std::memcmp(magic.data(), "ID3", 3) == 0)
    return true;
  // Bare MPEG frame sync: 11 set bits (0xFF followed by a byte with its top
  // three bits set) -- the same check a minimal MP3 sniffer uses when no
  // ID3v2 tag is present.
  return n >= 2 && magic[0] == 0xFF && (magic[1] & 0xE0) == 0xE0;
}

} // namespace

bool sound_asset::load_contents(const std::filesystem::path& resolved_path) {
  magic_bytes magic{};
  std::size_t n = read_leading_bytes(resolved_path, magic);
  if (n == 0)
    return false;
  return looks_like_wav(magic, n) || looks_like_flac(magic, n) || looks_like_ogg_vorbis(magic, n) ||
      looks_like_mp3(magic, n);
}

void register_sound_asset() {
  auto proto = dynamic_ptr{"SoundAsset"_rkey, {}};
  proto->addField(
      "path"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Path"),
          attr<Description>("Resource-relative file path of the WAV/MP3/FLAC/Ogg Vorbis audio to load."),
          attr<Category>("Content"),
          attr<Required>()});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Sound Asset"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(wish_icon("audio")));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("An audio resource (WAV/MP3/FLAC/Ogg Vorbis) loaded from disk."));
  dynamic::addClass(
      "genie"_key, std::move(proto), "Asset"_key, dynamic::make_factory<sound_asset>("genie"_key, "SoundAsset"_key));
}

} // namespace bdg::genie
