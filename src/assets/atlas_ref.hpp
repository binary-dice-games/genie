// MIT License © 2026 Binary Dice Games
/**
 * @file atlas_ref.hpp
 * @brief genie::atlas_ref -- the names a component shows, kept resolved to
 *        numbers of the atlas.
 */
#pragma once

#include "src/assets/atlas_asset.hpp"

#include <cstdint>
#include <memory>
#include <string>

namespace bdg::genie {

class asset_manager;

/**
 * @brief An atlas image or animation someone shows, resolved once
 *        (spec/64_directional_sprites/DESIGN.md section 5.2).
 *
 * `update()` is called with the current names wherever the image is needed:
 * while they and the atlas are the ones it resolved last, that is a comparison
 * in place, so raw field writes and reloads are followed without an event.
 * Runtime only: a clone of a component starts with an empty one.
 */
class atlas_ref {
 public:
  /**
   * @brief Follow @p reference (`"<atlas path>#<image>"`) and @p animation:
   *        empty for the image itself, else the animation of that base image.
   * @return Whether the atlas is known; it may still be loading. False for an
   *         empty or malformed reference or a path outside the sandbox.
   */
  bool update(asset_manager& manager, const std::string& reference, const std::string& animation = {});

  /// @brief The atlas of the last `update()`, or null.
  atlas_asset* atlas() const { return atlas_.get(); }
  /// @brief The atlas path, the part of the reference before `#`.
  const std::string& path() const { return path_; }
  /// @brief The image or animation (`"<image>_<animation>"`) name looked up.
  const std::string& name() const { return name_; }
  /// @brief Whether an animation is looked up rather than an image.
  bool animated() const { return !animation_.empty(); }

  /// @brief The handle, resolved again after a reload. False while the atlas
  ///        is loading and for a name it does not have.
  const atlas_handle& handle() const;
  /// @brief Number of frames: 1 for an image, 0 while unresolved.
  int32_t frame_count() const { return handle().sequence.count; }
  /// @brief The entry of frame @p frame, or null while unresolved.
  /// @param slot  Of a direction set: the direction to show.
  const atlas_image_entry* image(int32_t frame = 0, int slot = 0) const {
    return atlas_ ? atlas_->image_of(handle(), frame, slot) : nullptr;
  }

  /// @brief Whether both show the same thing (as resolved now).
  bool same(const atlas_ref& other) const {
    return atlas_ == other.atlas_ && handle() == other.handle() && name_ == other.name_;
  }

 private:
  std::string reference_;
  std::string animation_;
  std::string path_;
  std::string name_;
  std::shared_ptr<atlas_asset> atlas_;
  mutable atlas_handle handle_;
};

} // namespace bdg::genie
