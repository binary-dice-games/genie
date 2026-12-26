// MIT License © 2026 Binary Dice Games
/// @file atlas_ref.cpp
#include "src/assets/atlas_ref.hpp"

#include "src/assets/asset_manager.hpp"

#include <stdexcept>

namespace bdg::genie {

using namespace bdg::bison;

bool atlas_ref::update(asset_manager& manager, const std::string& reference, const std::string& animation) {
  if (reference == reference_ && animation == animation_)
    return atlas_ != nullptr;
  const std::string old_path = std::move(path_);
  reference_ = reference;
  animation_ = animation;
  path_.clear();
  name_.clear();
  handle_ = {};
  const auto split = split_atlas_reference(reference);
  if (!split) {
    atlas_.reset();
    return false;
  }
  path_ = split->first;
  name_ = animation.empty() ? split->second : split->second + "_" + animation;
  if (!atlas_ || path_ != old_path) {
    try {
      atlas_ = std::dynamic_pointer_cast<atlas_asset>(manager.load(path_, "AtlasAsset"_key));
    } catch (const std::runtime_error&) {
      atlas_.reset(); // a path outside the sandbox
    }
  }
  return atlas_ != nullptr;
}

const atlas_handle& atlas_ref::handle() const {
  if (atlas_ && handle_.generation != atlas_->generation())
    handle_ = animated() ? atlas_->find_animation(name_) : atlas_->find_still(name_);
  return handle_;
}

} // namespace bdg::genie
