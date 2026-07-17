// MIT License © 2026 Binary Dice Games
/**
 * @file texture_asset.hpp
 * @brief genie::texture_asset -- an image resource, registered as
 *        "TextureAsset" in the "genie" bison namespace.
 */
#pragma once

#include "src/assets/asset.hpp"

#include <imgui.h>

namespace bdg::genie {

/**
 * @brief An image resource loaded from disk.
 *
 * Field (registered by `register_texture_asset()`):
 *  - `"path"` (`std::string`) -- resource-relative file path, sandboxed the
 *    same way `wish::Image::src` is.
 *
 * The resolved `ImTextureID` is deliberately **not** a bison field: texture
 * handles are per-session/per-renderer and meaningless to serialize. It is
 * held as a plain C++ member, defaulting to `0` (no texture uploaded yet)
 * until the asset manager's loader (Step 5) or a renderer sets it.
 */
class texture_asset : public asset {
 public:
  explicit texture_asset(bison::dynamic&& base) : asset(std::move(base)) {}

  /// @brief Manual `clone_ptr()` override so a `texture_asset` clone stays a
  ///        `texture_asset` (see `bison::cloneable_dynamic`'s doc comment on
  ///        multi-level hierarchies -- `asset`'s mixin only covers `asset`
  ///        itself). The C++-only `texture_id_` member is intentionally not
  ///        copied: it's per-renderer state, not part of the asset's data.
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<texture_asset>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /// @brief Set the resolved GPU texture handle once uploaded.
  void set_texture_id(ImTextureID id) { texture_id_ = id; }

  /// @brief The resolved GPU texture handle, or `0` if not yet uploaded.
  ImTextureID texture_id() const { return texture_id_; }

  /**
   * @brief Validate that @p resolved_path decodes as an image via `stb_image`.
   *
   * Mirrors `web_renderer::get_or_load_texture()`'s own read-then-decode
   * step: reads the whole file into memory, decodes it, then immediately
   * frees the decoded pixels. GPU upload happens later, synchronously on the
   * render thread, via that same `get_or_load_texture()`-style cache, which
   * re-decodes from this same sandboxed path -- this method's only job is to
   * determine whether the file is a valid, decodable image.
   */
  bool load_contents(const std::filesystem::path& resolved_path) override;

 private:
  ImTextureID texture_id_ = 0;
};

/**
 * @brief Register `texture_asset` as `"TextureAsset"` in the `"genie"` bison
 *        namespace, with parent `"Asset"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_texture_asset();

} // namespace bdg::genie
