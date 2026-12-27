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

#include <cstdint>
#include <memory>
#include <optional>
#include <vector>
#include <string>

namespace bdg::genie {

/**
 * @brief A world-space text label: a box, a string, a tint, and a font
 *        reference.
 *
 * Fields (registered by `register_text_component()`):
 *  - `"width"`/`"height"` (`float`, default `0`) -- world-space size of the
 *    text box, centered on the owning object's local origin, same
 *    convention as `sprite_component::"width"`/`"height"` (position/rotation/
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
 * `sprite_component`'s own `"color"`.
 *
 * Game UI and localization fields (spec/44_game_ui/DESIGN.md section 6.11):
 *  - `"vertical_align"` (`Top`/`Middle`/`Bottom`, default `Top`) and
 *    `"overflow"` (`Wrap`/`Clip`/`Ellipsis`/`Shrink`/`Overflow`, default
 *    `Wrap`), with `"min_font_size"` (for `Shrink`) and `"line_spacing"`.
 *  - `"pivot"` (`vec2`, default `(0.5, 0.5)`) -- the box point at the origin.
 *  - `"text_args"` (`|`-separated), `"plural_count"` (`-1` = none) and
 *    `"uppercase"` -- how a `$$KEY` text is translated and formatted by
 *    display_text(). The displayed string is runtime-only; `"text"` keeps
 *    the key.
 *
 * `"font_name"` is deliberately **not** a `dynamic_ptr` to the `font_asset`
 * itself, for the same reason `sprite_component::"image"` isn't:
 * `asset_manager` caches exactly one `font_asset` instance per name, and a
 * `dynamic_ptr` field would break that sharing on (de)serialization/
 * `clone_ptr()`. See spec/04_scene_graph/DESIGN.md's "Referencing assets from
 * the scene tree" section.
 *
 * `resolved_font()` resolves the name to the actual `font_asset` lazily,
 * caching the result in a non-serialized, non-cloned C++ member
 * (`resolved_font_`), invalidated by `set_font_name()`.
 *
 * `text()`/`color()` are cached read accessors (`component.hpp`'s "Hot
 * field pointer cache" section), as are `"width"`/`"height"` internally for
 * `local_rect()` -- the text overlay render pass reads all of them from
 * every visible TextComponent every frame. `"font_name"` stays a plain
 * field access in `resolved_font()`/`set_font_name()`: it's read once per
 * name change, not once per frame.
 */
class localization_manager;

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

  /// @brief Local-space box the text renders into: `width` x `height`
  ///        placed so that `"pivot"` (default centre, `{0, 0}` top-left,
  ///        +y down) is at the object's origin -- `[-width/2, -height/2]` to
  ///        `[width/2, height/2]` for the default, same shape as
  ///        `sprite_component::local_cell_rect()`'s full-mesh extent.
  rect local_rect() const;
  /// @brief Whether `"ground_orientation"` is `"Flat"`: the text lies in the
  ///        ground under camera perspective (spec/49_fake_perspective)
  ///        instead of standing on it (the default, `"Upright"`).
  bool flat_on_ground() const {
    return cached_field_or<bison::key_t>(
               *this, ground_orientation_field_, bison::key_t{"ground_orientation"}, bison::key_t{"Upright"})
               .id == bison::key_t{"Flat"}.id;
  }


  /// @brief Set `"width"`/`"height"` (UI layout, spec/44_game_ui section
  ///        5.2); no-op when unchanged.
  void set_box_size(float width, float height);
  /// @brief Set `"pivot"` (UI layout); no-op when unchanged.
  /// @return Whether it changed.
  bool set_pivot(vec2 pivot);

  // ── Localization (spec/44_game_ui/DESIGN.md sections 6.11, 7.4) ─────────

  /**
   * @brief The string to draw: `"text"` translated through @p l10n (a
   *        `$$KEY`, a plural key with `"plural_count"` >= 0), formatted with
   *        `"text_args"` (`|`-separated; each may be a `$$KEY`) or the
   *        runtime arguments (set_runtime_args()), upper-cased with
   *        `"uppercase"`. Cached: re-resolved only when the text, arguments,
   *        count, flag or @p l10n's revision change. Without @p l10n the
   *        text is shown as it is (formatted when it has arguments).
   */
  const std::string& display_text(const localization_manager* l10n);

  /// @brief Arguments that replace `"text_args"` (value bindings, scripts).
  ///        Runtime-only: not serialized or cloned.
  void set_runtime_args(std::vector<std::string> args);
  /// @brief Drop the runtime arguments (back to `"text_args"`).
  void clear_runtime_args();
  /// @brief Runtime override of `"plural_count"` (value bindings).
  void set_runtime_plural_count(std::optional<int64_t> count);

  /// @brief `"text_args"` split on `|`.
  std::vector<std::string> field_args() const;

  /// @brief Bumped whenever display_text() produced a new string (layout
  ///        caches compare it).
  uint64_t display_revision() const { return display_revision_; }

  /// @brief Set the font lookup name and invalidate the cached pointer.
  void set_font_name(const std::string& name);

  /// @brief The referenced `font_asset`, resolving and caching it via
  ///        @p manager on first access (or after `set_font_name()` changes
  ///        the name).
  /// @return The resolved asset, or `nullptr` if `"font_name"` is empty or
  ///         `manager` has no matching entry.
  font_asset* resolved_font(asset_manager& manager);
  /// @brief Like resolved_font(), with the current language's font
  ///        replacement (spec/44_game_ui section 7.6) when @p l10n has one.
  font_asset* resolved_font(asset_manager& manager, const localization_manager* l10n);

  /// @brief Cached `get_as<std::string>("text"_key, "")`. Returns a
  ///        reference into the cached field's own storage -- no copy, same
  ///        as `animated_sprite_component::base_name()`'s pattern -- since
  ///        `"text"` is always a registered default and thus never absent.
  const std::string& text() const { return cached_field(*this, text_field_, bison::key_t{"text"})->as<std::string>(); }
  /// @brief Cached read of `"color"` via `color4_field_view`.
  color4 color() const;

  /// @brief Cached `"font_size"`: the glyph height in world units. `0` (the
  ///        default) means "use the font asset's own base size".
  float font_size() const { return cached_field_or<float>(*this, font_size_field_, bison::key_t{"font_size"}, 0.0f); }

  /// @brief Runtime multiplier of the drawn and measured glyph size (the
  ///        player's `ui.text_scale` for text on a canvas, spec/44_game_ui
  ///        section 8.2). Not serialized or cloned; 1 by default.
  float size_scale() const { return size_scale_; }
  /// @brief Set size_scale() (values <= 0 become 1).
  /// @return Whether it changed.
  bool set_size_scale(float scale);

  /// @brief A slot for whoever lays this text out to keep its glyphs in
  ///        (spec/66 REN-5); not cloned, and opaque to the scene.
  std::shared_ptr<void>& layout_cache() { return layout_cache_; }

 private:
  std::shared_ptr<void> layout_cache_;
  mutable bison::field* font_size_field_ = nullptr;
  mutable bison::field* ground_orientation_field_ = nullptr;
  float size_scale_ = 1.0f;
  std::shared_ptr<font_asset> resolved_font_;
  std::string resolved_font_name_; ///< The name resolved_font_ was loaded for.

  // display_text() cache (runtime-only, never cloned).
  std::string display_;
  std::string cached_raw_;
  std::string cached_args_;
  std::vector<std::string> runtime_args_;
  bool has_runtime_args_ = false;
  std::optional<int64_t> runtime_count_;
  int64_t cached_count_ = -2;
  bool cached_upper_ = false;
  uint64_t cached_l10n_revision_ = 0;
  const localization_manager* cached_l10n_ = nullptr;
  bool display_valid_ = false;
  uint64_t display_revision_ = 0;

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
