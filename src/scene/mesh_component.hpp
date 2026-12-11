// MIT License © 2026 Binary Dice Games
/**
 * @file mesh_component.hpp
 * @brief genie::mesh_component -- quad/grid geometry component, registered
 *        as "MeshComponent" in the "genie" bison namespace.
 */
#pragma once

#include "src/math/rect.hpp"
#include "src/math/color.hpp"
#include "src/math/vec2.hpp"
#include "src/scene/component.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

namespace bdg::genie {

class asset_manager;
class atlas_asset;
class shader_asset;

/**
 * @brief World-space quad (or grid of quads) an `object` renders as.
 *
 * Fields (registered by `register_mesh_component()`):
 *  - `"grid_cols"`/`"grid_rows"` (`int32_t`, default `1`) -- a value `>1`
 *    produces a grid of quads rather than a single quad.
 *  - `"width"`/`"height"` (`float`, default `0`) -- world-space size of the
 *    full mesh.
 *  - `"pivot"` (`vec2`, a single vector field, default `{0.5, 0.5}`) -- the
 *    normalized point of the mesh (`{0, 0}` top-left, `{1, 1}`
 *    bottom-right, +y down) placed at the owning object's origin.
 *  - `"pivot_source"` (key, `"Mesh"` or `"Image"`, default `"Mesh"`) --
 *    `"Mesh"` uses `"pivot"`; `"Image"` uses the pivot of the atlas image
 *    the object currently shows (`atlas_image_entry::pivot`, pushed in by
 *    `sync_image_pivots()`), falling back to `"pivot"` until one is known.
 *    See spec/27_sprite_sorting/DESIGN.md section 3.5.
 *  - The sprite surface (spec/42_sprite_surface/DESIGN.md section 3.1):
 *    `"image"` (`"<atlas path>#<image name>"`), `"color"` (the only tint),
 *    `"emissive"`, `"shader_name"` and the shader's `"shader_params"`/
 *    `"shader_textures"` (texture paths). An `animated_mesh_component`
 *    shows its current frame through `set_frame_image()`, a runtime-only
 *    override of `"image"`.
 *
 * `grid_cols()`/`grid_rows()`/`width()`/`height()` below are cached
 * accessors (`component.hpp`'s "Hot field pointer cache" section) -- every
 * mesh cell of every object is read via `cell_count()`/`local_cell_rect()`
 * on (nearly) every render/picking pass, so both route through them rather
 * than `get_as()`.
 */
class mesh_component : public component {
 public:
  explicit mesh_component(bison::dynamic&& base) : component(std::move(base)) {}

  /// @brief Manual `clone_ptr()` override so a `mesh_component` clone stays
  ///        a `mesh_component` (see `component`'s doc comment).
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<mesh_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /// @brief Cached `get_as<int32_t>("grid_cols"_key, 1)`.
  int32_t grid_cols() const { return cached_field_or<int32_t>(*this, grid_cols_field_, bison::key_t{"grid_cols"}, 1); }

  /// @brief Cached `get_as<int32_t>("grid_rows"_key, 1)`.
  int32_t grid_rows() const { return cached_field_or<int32_t>(*this, grid_rows_field_, bison::key_t{"grid_rows"}, 1); }

  /// @brief Cached `get_as<float>("width"_key, 0.0f)`.
  float width() const { return cached_field_or<float>(*this, width_field_, bison::key_t{"width"}, 0.0f); }

  /// @brief Cached `get_as<float>("height"_key, 0.0f)`.
  float height() const { return cached_field_or<float>(*this, height_field_, bison::key_t{"height"}, 0.0f); }

  /// @brief `grid_cols() * grid_rows()`, the number of mesh cells
  ///        `layer`'s quad-tree culling index (spec/07_rendering/DESIGN.md's
  ///        "Quad-tree culling" section) inserts one entry per, for an `object`
  ///        carrying this component.
  int cell_count() const;

  /// @brief Local-space rect of grid cell @p cell_index (row-major:
  ///        `cell_index = row * grid_cols + col`). The full mesh spans
  ///        `[-width * pivot.x, -height * pivot.y]` to
  ///        `[width * (1 - pivot.x), height * (1 - pivot.y)]` in the owning
  ///        object's local space (`pivot()`; `[-width/2, -height/2]` to
  ///        `[width/2, height/2]` for the default centre pivot), split evenly
  ///        into `grid_cols` x `grid_rows` equal cells. Composed with
  ///        `object::world_transform()` (via `transform2d::transform_rect()`)
  ///        to get a cell's world AABB.
  rect local_cell_rect(int cell_index) const;

  /// @brief `"color"`: the sprite's tint and opacity, default white.
  color4 color() const;

  /// @brief `"pivot_source"` (`"Mesh"` or `"Image"`), cached.
  bison::key_t pivot_source() const {
    return cached_field_or<bison::key_t>(*this, pivot_source_field_, bison::key_t{"pivot_source"}, bison::key_t{"Mesh"});
  }

  /// @brief Whether `pivot_source()` is `"Image"`.
  bool uses_image_pivot() const { return pivot_source().id == bison::key_t{"Image"}.id; }

  /// @brief `"cast_shadows"`: the object projects a shadow
  ///        (spec/33_2d_shadows/DESIGN.md section 5.2).
  bool casts_shadows() const {
    return cached_field_or<bool>(*this, cast_shadows_field_, bison::key_t{"cast_shadows"}, false);
  }
  /// @brief `"receive_shadows"`: shadows falling on the object darken it.
  bool receives_shadows() const {
    return cached_field_or<bool>(*this, receive_shadows_field_, bison::key_t{"receive_shadows"}, true);
  }
  /// @brief Whether `"shadow_surface"` is `"Flat"` (a floor decal, never casts).
  bool shadow_surface_flat() const {
    return cached_field_or<bison::key_t>(
               *this, shadow_surface_field_, bison::key_t{"shadow_surface"}, bison::key_t{"Upright"})
               .id == bison::key_t{"Flat"}.id;
  }
  /// @brief The shadow card height `H` in world units, before the object's
  ///        scale (DESIGN 3.1): `"shadow_height"` when > 0, else the mesh
  ///        height above the pivot (`height() * pivot().y`); 0 for `"Flat"`.
  float shadow_card_height() const;
  /// @brief The raw `"shadow_height"` field (0 = auto).
  float shadow_height_override() const {
    return cached_field_or<float>(*this, shadow_height_field_, bison::key_t{"shadow_height"}, 0.0f);
  }

  /// @brief The `"pivot"` field (default `{0.5, 0.5}`).
  vec2 field_pivot() const;

  /// @brief The effective pivot: the last image pivot set via
  ///        `set_image_pivot()` when `uses_image_pivot()`, else
  ///        `field_pivot()`.
  vec2 pivot() const;

  /// @brief Stores the pivot of the image this mesh currently shows (used
  ///        when `uses_image_pivot()`), and marks the owning layer's cells
  ///        for this object dirty when the effective pivot changes -- the
  ///        same dirty-tracking contract as `pose_component::set_position()`.
  ///        Runtime-only: never serialized or cloned.
  void set_image_pivot(vec2 image_pivot);

  /// @brief The pivot last passed to `set_image_pivot()`, if any.
  const std::optional<vec2>& image_pivot() const { return image_pivot_; }

  // ── Surface (spec/42_sprite_surface/DESIGN.md section 3.1) ──────────────

  /// @brief The `"image"` field: `"<atlas path>#<image name>"`, or empty.
  std::string image() const;
  /// @brief Set `"image"`. Marks the owner's culling cells dirty when the
  ///        image the mesh shows changes (its pivot may follow the image).
  ///        Also the field's script/`AssetRef` setter.
  void set_image(const std::string& reference);
  /// @brief The image the mesh shows now: the runtime frame override
  ///        (`set_frame_image()`) when set, else the language's override of
  ///        `"image"` (set_localized_image()), else `"image"`.
  std::string current_image() const;
  /// @brief Runtime-only replacement of `"image"` for the current language
  ///        (spec/44_game_ui/DESIGN.md section 7.7), set by
  ///        `localize_mesh_images()`; ignored once `"image"` changes. Never
  ///        serialized or cloned. `std::nullopt` drops it.
  void set_localized_image(std::optional<std::string> reference);
  /// @brief The localized image, if one applies to the current `"image"`.
  std::optional<std::string> localized_image() const;
  /// @brief Runtime-only override of the shown image, set by
  ///        `animation_manager` for the current animation frame. Never
  ///        serialized, cloned, replicated or undone.
  void set_frame_image(const std::string& reference);
  /// @brief Drop the runtime frame override (back to `"image"`).
  void clear_frame_image();
  /// @brief The current frame override, if any.
  const std::optional<std::string>& frame_image() const { return frame_image_; }

  /// @brief `"emissive"` in [0, 1]: 0 lit, 1 unlit full albedo.
  float emissive() const;
  /// @brief The `"shader_name"` field (empty: built-in shader).
  std::string shader_name() const;
  /// @brief Set `"shader_name"`; the parameter/texture slots are rebuilt by
  ///        the next `resolved_shader()`. Also the field's setter.
  void set_shader_name(const std::string& name);

  /**
   * @brief The atlas of `current_image()`, loaded through @p manager on first
   *        use (`asset_manager::load()`: nothing else primes an atlas) and
   *        cached per atlas path, so frame changes within one atlas never
   *        re-resolve. A raw write to `"image"` is picked up too: the cache is
   *        checked against the current path on every call.
   * @return The atlas, or `nullptr` when the image is empty or malformed or
   *         the path is outside the sandbox.
   */
  atlas_asset* resolved_atlas(asset_manager& manager);
  /// @brief The image name part of `current_image()` (after `#`).
  std::string current_image_name() const;
  /// @brief The atlas path part of `current_image()` (before `#`).
  std::string current_atlas_path() const;

  /**
   * @brief The `"shader_name"` shader, found through @p manager (it is
   *        loaded by whoever assigns it), rebuilding `"shader_params"`/
   *        `"shader_textures"` (`rebuild_shader_bindings()`) whenever the
   *        resolved shader or its loading state changed since they were last
   *        built. Values of same-named slots carry over.
   * @return The shader, or `nullptr` for the built-in one (empty or not yet
   *         known name).
   */
  shader_asset* resolved_shader(asset_manager& manager);

 private:
  /// @brief Marks this component's owning object dirty in its layer's
  ///        quad-tree (no-op when not linked to a layer).
  void mark_owner_dirty() const;

  std::optional<vec2> image_pivot_;
  // Surface caches (spec/42 section 3.1): runtime-only, never cloned; each
  // remembers what it was resolved for and is checked on every call.
  std::optional<std::string> frame_image_;
  std::optional<std::string> localized_image_;
  std::string localized_from_; ///< The `"image"` localized_image_ replaces.
  std::shared_ptr<atlas_asset> resolved_atlas_;
  std::string resolved_atlas_path_;
  std::shared_ptr<shader_asset> resolved_shader_;
  std::string resolved_shader_name_;
  shader_asset* last_bound_shader_ = nullptr;
  mutable bison::field* image_field_ = nullptr;
  mutable bison::field* emissive_field_ = nullptr;
  mutable bison::field* shader_name_field_ = nullptr;
  mutable bison::field* pivot_field_ = nullptr;
  mutable bison::field* pivot_source_field_ = nullptr;
  mutable bison::field* cast_shadows_field_ = nullptr;
  mutable bison::field* receive_shadows_field_ = nullptr;
  mutable bison::field* shadow_surface_field_ = nullptr;
  mutable bison::field* shadow_height_field_ = nullptr;
  mutable bison::field* grid_cols_field_ = nullptr;
  mutable bison::field* grid_rows_field_ = nullptr;
  mutable bison::field* width_field_ = nullptr;
  mutable bison::field* height_field_ = nullptr;
  mutable bison::field* color_field_ = nullptr;
};

/**
 * @brief Register `mesh_component` as `"MeshComponent"` in the `"genie"`
 *        bison namespace, with parent `"Component"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_mesh_component();

} // namespace bdg::genie
