// MIT License © 2026 Binary Dice Games
/**
 * @file video_asset.hpp
 * @brief genie::video_asset -- a video resource, registered as "VideoAsset"
 *        in the "genie" bison namespace.
 */
#pragma once

#include "src/assets/asset.hpp"

namespace bdg::genie {

/**
 * @brief An Ogg Theora video resource (`.ogv`) loaded from disk.
 *
 * Field (registered by `register_video_asset()`):
 *  - `"path"` (`std::string`) -- resource-relative file path, sandboxed the
 *    same way `texture_asset::path`/`sound_asset::path` are.
 *
 * `load_contents()` is a cheap magic-bytes validation only (mirroring
 * `sound_asset::load_contents()`'s exact division of labor), not a real
 * demux: the decoder (`ogg_video_decoder`) is created later, lazily, by
 * whichever decode thread
 * actually plays this video (`video_manager`, spec/16_video/DESIGN.md), never
 * on `asset_manager`'s background worker. Like `sound_asset`, this asset holds
 * no plain-C++ "resolved handle" member of its own -- `video_manager` owns all
 * live decode/playback state itself.
 */
class video_asset : public asset {
 public:
  explicit video_asset(bison::dynamic&& base) : asset(std::move(base)) {}

  /// @brief Manual `clone_ptr()` override so a `video_asset` clone stays a
  ///        `video_asset` (see `bison::cloneable_dynamic`'s doc comment on
  ///        multi-level hierarchies).
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<video_asset>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /**
   * @brief Validate that @p resolved_path starts with the Ogg `"OggS"`
   *        page signature -- deliberately not a real demux: see the class
   *        doc comment. Whether the file holds a Theora stream is found out
   *        when it plays.
   */
  bool load_contents(const std::filesystem::path& resolved_path) override;
};

/**
 * @brief Register `video_asset` as `"VideoAsset"` in the `"genie"` bison
 *        namespace, with parent `"Asset"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_video_asset();

} // namespace bdg::genie
