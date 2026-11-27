// MIT License © 2026 Binary Dice Games
/**
 * @file asset_ref.hpp
 * @brief genie::AssetRef -- field attribute marking a `std::string` field as a
 *        reference to a file asset, so the Inspector shows a drop target for
 *        it instead of a free-text row.
 */
#pragma once

#include "src/bison/bison_object.hpp"

#include <string>

namespace bdg::genie {

/**
 * Marks a string field as naming an asset of one kind. The Inspector hides
 * the plain text row (pair it with `Hidden`) and builds a drop slot that
 * accepts Assets-panel tiles whose drag class equals @p drag_class
 * ("MaterialAsset", "FontAsset", "SoundAsset", "VideoAsset", "AtlasImage").
 * A drop sets the field through @p setter (a component method taking
 * `"name"`, so the component's cache is invalidated) or, when @p setter is
 * empty, as a plain undoable field edit.
 */
class AssetRef : public bison::attribute {
 public:
  AssetRef(std::string drag_class, std::string setter = {})
      : drag_class_(std::move(drag_class)), setter_(std::move(setter)) {}

  /// Drag class an Assets-panel tile must carry to be accepted.
  const std::string& drag_class() const { return drag_class_; }

  /// Component method that assigns the reference, or empty for a field set.
  const std::string& setter() const { return setter_; }

 private:
  std::string drag_class_;
  std::string setter_;
};

} // namespace bdg::genie
