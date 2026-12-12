// MIT License © 2026 Binary Dice Games
/**
 * @file font_asset.hpp
 * @brief genie::font_asset -- a TTF/OTF font resource, registered as
 *        "FontAsset" in the "genie" bison namespace.
 */
#pragma once

#include "src/assets/asset.hpp"

#include <imgui.h>

namespace bdg::genie {

/**
 * @brief A TTF/OTF font resource loaded from disk.
 *
 * Fields (registered by `register_font_asset()`):
 *  - `"path"` (`std::string`) -- resource-relative file path, sandboxed the
 *    same way `texture_asset::"path"` is.
 *  - `"size"` (`float`, default `16.0f`) -- base pixel size to rasterize the
 *    font at, before any camera/object-transform scaling a consumer (e.g.
 *    `text_component`) applies on top.
 *
 *  - `"rendering"` (`key`, `Sdf`/`Bitmap`, default `Sdf`) -- how glyphs
 *    are rasterized into the renderer's glyph atlas
 *    (spec/34_post_processing/DESIGN.md section 3.8).
 *  - `"fallback_fonts"` (`std::string`, default empty) -- `|`-separated
 *    font file paths consulted, in order, for codepoints this font lacks
 *    (spec/44_game_ui/DESIGN.md section 8.4).
 *
 * The glyph atlas is per-renderer state owned by the renderer
 * (`genie_ui_renderer.cpp`), not by this asset.
 */
class font_asset : public asset {
 public:
  explicit font_asset(bison::dynamic&& base) : asset(std::move(base)) {}

  /// @brief Manual `clone_ptr()` override so a `font_asset` clone stays a
  ///        `font_asset` (see `bison::cloneable_dynamic`'s doc comment on
  ///        multi-level hierarchies).
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<font_asset>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /// @brief Whether `"rendering"` is `Bitmap` (else signed-distance glyphs).
  bool bitmap_rendering() const {
    return get_as<bison::key_t>(bison::key_t{"rendering"}, bison::key_t{"Sdf"}).id == bison::key_t{"Bitmap"}.id;
  }

  /**
   * @brief Validate that @p resolved_path looks like a real SFNT/OpenType
   *        font file.
   *
   * Checks the file's leading bytes against the known TrueType/OpenType
   * signatures (`0x00010000`, `"OTTO"`, `"true"`, `"typ1"`, `"ttcf"`) --
   * deliberately not a full font parse: real glyph rasterization can only
   * happen later, on the render thread, through a renderer's own font atlas
   * (`wish::imgui_renderer::get_or_load_font()`), never on
   * `asset_manager`'s background worker. This mirrors
   * `texture_asset::load_contents()`'s role as a cheap validity gate.
   */
  bool load_contents(const std::filesystem::path& resolved_path) override;
};

/**
 * @brief Register `font_asset` as `"FontAsset"` in the `"genie"` bison
 *        namespace, with parent `"Asset"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_font_asset();

} // namespace bdg::genie
