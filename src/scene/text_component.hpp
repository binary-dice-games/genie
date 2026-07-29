// MIT License © 2026 Binary Dice Games
/**
 * @file text_component.hpp
 * @brief genie::text_component -- a text label box referencing a font_asset
 *        by name, registered as "TextComponent" in the "genie" bison
 *        namespace.
 */
#pragma once

#include "src/assets/asset_manager.hpp"
#include "src/assets/font_asset.hpp"
#include "src/math/rect.hpp"
#include "src/scene/component.hpp"

#include <memory>
#include <string>

namespace bdg::genie {

/**
 * @brief A world-space text label: a box, a string, a tint, and a font
 *        reference.
 *
 * Fields (registered by `register_text_component()`):
 *  - `"width"`/`"height"` (`float`, default `0`) -- world-space size of the
 *    text box, centered on the owning object's local origin, same
 *    convention as `mesh_component::"width"`/`"height"` (position/rotation/
 *    scale come from `pose_component`, not a separate offset field).
 *  - `"text"` (`std::string`, default `""`) -- the string to render.
 *  - `"font_name"` (`std::string`, default `""`) -- the same lookup name
 *    passed as `path`/`name` to `asset_manager::load()`/`find()` for the
 *    `"FontAsset"_key` class.
 *  - `"color"` (`color4`, a single vector field -- see `src/math/DESIGN.md`,
 *    default `{1, 1, 1, 1}`) -- tint, mirroring `material_asset`'s own tint
 *    field.
 *
 * `"font_name"` is deliberately **not** a `dynamic_ptr` to the `font_asset`
 * itself, for the same reason `material_component::"material_name"` isn't:
 * `asset_manager` caches exactly one `font_asset` instance per name, and a
 * `dynamic_ptr` field would break that sharing on (de)serialization/
 * `clone_ptr()`. See DESIGN.md §5, "Referencing assets from the scene tree."
 *
 * `resolved_font()` resolves the name to the actual `font_asset` lazily,
 * caching the result in a non-serialized, non-cloned C++ member
 * (`resolved_font_`), invalidated by `set_font_name()` -- mirrors
 * `material_component::resolved_material()` exactly.
 */
class text_component : public component {
 public:
  explicit text_component(bison::dynamic&& base) : component(std::move(base)) {}

  /// @brief Manual `clone_ptr()` override so a `text_component` clone stays
  ///        a `text_component` (see `component`'s doc comment).
  ///        `resolved_font_` is intentionally not copied: it's a lazy
  ///        cache, not part of the component's data.
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<text_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /// @brief Local-space box the text renders into:
  ///        `[-width/2, -height/2]` to `[width/2, height/2]`, same shape as
  ///        `mesh_component::local_cell_rect()`'s full-mesh extent.
  rect local_rect() const;

  /// @brief Set the font lookup name and invalidate the cached pointer.
  void set_font_name(const std::string& name);

  /// @brief The referenced `font_asset`, resolving and caching it via
  ///        @p manager on first access (or after `set_font_name()` changes
  ///        the name).
  /// @return The resolved asset, or `nullptr` if `"font_name"` is empty or
  ///         `manager` has no matching entry.
  font_asset* resolved_font(asset_manager& manager);

 private:
  std::shared_ptr<font_asset> resolved_font_;
};

/**
 * @brief Register `text_component` as `"TextComponent"` in the `"genie"`
 *        bison namespace, with parent `"Component"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_text_component();

} // namespace bdg::genie
