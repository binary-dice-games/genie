// MIT License © 2026 Binary Dice Games
/**
 * @file animation_asset.hpp
 * @brief genie::animation_asset -- a baked `.anim` file: named property
 *        animations (spec/37_animation_system/DESIGN.md section 2),
 *        registered as "AnimationAsset".
 */
#pragma once

#include "src/animation/animation_data.hpp"
#include "src/assets/asset.hpp"

#include <filesystem>
#include <memory>
#include <mutex>

namespace bdg::genie {

/**
 * @brief A loaded animation asset.
 *
 * Fields: `"path"`, `"revision"` (read-only, bumped on every content change)
 * and `"animations"` (read-only bison tree of the content, for hosts and RMI
 * clients). The engine reads the immutable snapshot returned by data();
 * every edit replaces it, so readers never see a half-edited animation.
 *
 * Bison methods mirror the model's editing operations; a method's `"target"`
 * is the object-name path joined by `/`.
 */
class animation_asset : public asset {
 public:
  explicit animation_asset(bison::dynamic&& base) : asset(std::move(base)) {}

  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<animation_asset>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /// @brief Read a baked `.anim`. @return false (keeping any previous content)
  ///        if unreadable or malformed.
  bool load_contents(const std::filesystem::path& resolved_path) override;

  /// @brief The current content; never null (empty until loaded).
  std::shared_ptr<const animation_data> data() const;

  /// @brief Replace the content and bump `"revision"`.
  void set_data(animation_data data);

  /// @brief Current `"revision"`; 0 until there is content.
  int32_t revision() const;

 private:
  void publish(animation_data data); ///< set_data() without the asset lock.

  mutable std::mutex data_mutex_;
  std::shared_ptr<const animation_data> data_ = std::make_shared<animation_data>();
};

/// @brief Write @p data to @p path as a baked `.anim`. @return false on error.
bool save_animation_binary(const animation_data& data, const std::filesystem::path& path);

void register_animation_asset();

} // namespace bdg::genie
