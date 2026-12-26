// MIT License © 2026 Binary Dice Games
/**
 * @file sound_asset.hpp
 * @brief genie::sound_asset -- an audio resource, registered as
 *        "SoundAsset" in the "genie" bison namespace.
 */
#pragma once

#include "src/assets/asset.hpp"

namespace bdg::genie {

/**
 * @brief An audio resource (WAV/MP3/FLAC/Ogg Vorbis) loaded from disk.
 *
 * Field (registered by `register_sound_asset()`):
 *  - `"path"` (`std::string`) -- resource-relative file path, sandboxed the
 *    same way `texture_asset::path` is.
 *
 * Deliberately has no `is_music`/default-volume field: whether a
 * `sound_asset` is played spatially (`audio_source`, spec/10_audio/DESIGN.md's
 * "`audio_source`" section) or as background music
 * (`audio_manager::play_music()`, spec/10_audio/DESIGN.md's "`audio_manager`"
 * section) is decided purely by which API plays it, not an asset-level property
 * -- the same clip can be used either way.
 *
 * `load_contents()` is a cheap magic-bytes validation only (mirroring
 * `font_asset::load_contents()`'s SFNT-signature check), not a real
 * miniaudio decode: the actual, expensive audio engine resource is created
 * later, lazily, by whichever thread actually plays it (`audio_manager`'s
 * tick, spec/10_audio/DESIGN.md's "`audio_manager`" section), never on
 * `asset_manager`'s background worker. Unlike `texture_asset`/`font_asset`,
 * this asset holds no plain-C++ "resolved handle" member of its own --
 * `audio_manager` owns all live playback state itself (the rationale in
 * spec/10_audio/DESIGN.md's "`audio_source`" section), so there is nothing for
 * `sound_asset` to cache beyond its own bison fields.
 */
class sound_asset : public asset {
 public:
  explicit sound_asset(bison::dynamic&& base) : asset(std::move(base)) {}

  /// @brief Manual `clone_ptr()` override so a `sound_asset` clone stays a
  ///        `sound_asset` (see `bison::cloneable_dynamic`'s doc comment on
  ///        multi-level hierarchies).
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<sound_asset>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /**
   * @brief Validate that @p resolved_path looks like a real WAV, MP3, FLAC or
   *        Ogg Vorbis file, by its leading magic bytes.
   *
   * Checks for the WAV `"RIFF"`/`"WAVE"` chunk headers, the FLAC `"fLaC"`
   * signature, an Ogg page starting a Vorbis stream (not Opus or Theora, which
   * share the container), an ID3v2-tagged MP3 (`"ID3"`), or a bare MPEG frame sync
   * (`0xFF` followed by a byte with its top 3 bits set) -- deliberately not
   * a real decode: see the class doc comment.
   */
  bool load_contents(const std::filesystem::path& resolved_path) override;
};

/**
 * @brief Register `sound_asset` as `"SoundAsset"` in the `"genie"` bison
 *        namespace, with parent `"Asset"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_sound_asset();

} // namespace bdg::genie
