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
#include "src/math/color.hpp"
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
 *  - `"text"` (`std::string`, default `""`) -- the string to render. May
 *    contain `'\n'` line breaks; lines also word-wrap at the box width.
 *  - `"font_size"` (`float`, default `0`) -- glyph size in world units
 *    (`0` = the font asset's base size). The text is drawn at this size
 *    times the object's scale and rotates with the object; the box never
 *    changes the glyph size.
 *  - `"font_name"` (`std::string`, default `""`) -- the same lookup name
 *    passed as `path`/`name` to `asset_manager::load()`/`find()` for the
 *    `"FontAsset"_key` class.
 *  - `"color"` (`color4`, a single vector field -- see
 * `spec/02_math/DESIGN.md`, default `{1, 1, 1, 1}`) -- tint, mirroring
 * `material_asset`'s own tint field.
 *
 * `"font_name"` is deliberately **not** a `dynamic_ptr` to the `font_asset`
 * itself, for the same reason `material_component::"material_name"` isn't:
 * `asset_manager` caches exactly one `font_asset` instance per name, and a
 * `dynamic_ptr` field would break that sharing on (de)serialization/
 * `clone_ptr()`. See spec/04_scene_graph/DESIGN.md's "Referencing assets from
 * the scene tree" section.
 *
 * `resolved_font()` resolves the name to the actual `font_asset` lazily,
 * caching the result in a non-serialized, non-cloned C++ member
 * (`resolved_font_`), invalidated by `set_font_name()` -- mirrors
 * `material_component::resolved_material()` exactly.
 *
 * `text()`/`color()` are cached read accessors (`component.hpp`'s "Hot
 * field pointer cache" section), as are `"width"`/`"height"` internally for
 * `local_rect()` -- the text overlay render pass reads all of them from
 * every visible TextComponent every frame. `"font_name"` stays a plain
 * field access in `resolved_font()`/`set_font_name()`: it's read once per
 * name change, not once per frame.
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

  /// @brief Cached `get_as<std::string>("text"_key, "")`. Returns a
  ///        reference into the cached field's own storage -- no copy, same
  ///        as `animated_mesh_component::base_name()`'s pattern -- since
  ///        `"text"` is always a registered default and thus never absent.
  const std::string& text() const { return cached_field(*this, text_field_, bison::key_t{"text"})->as<std::string>(); }
  /// @brief Cached read of `"color"` via `color4_field_view`.
  color4 color() const;

  /// @brief Cached `"font_size"`: the glyph height in world units. `0` (the
  ///        default) means "use the font asset's own base size".
  float font_size() const { return cached_field_or<float>(*this, font_size_field_, bison::key_t{"font_size"}, 0.0f); }

 private:
  mutable bison::field* font_size_field_ = nullptr;
  std::shared_ptr<font_asset> resolved_font_;

  mutable bison::field* font_name_field_ = nullptr;
  mutable bison::field* width_field_ = nullptr;
  mutable bison::field* height_field_ = nullptr;
  mutable bison::field* text_field_ = nullptr;
  mutable bison::field* color_field_ = nullptr;
};

/**
 * @brief Register `text_component` as `"TextComponent"` in the `"genie"`
 *        bison namespace, with parent `"Component"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_text_component();

} // namespace bdg::genie
