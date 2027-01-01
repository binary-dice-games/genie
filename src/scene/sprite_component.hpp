// MIT License © 2026 Binary Dice Games
/**
 * @file sprite_component.hpp
 * @brief genie::sprite_component -- quad/grid geometry component, registered
 *        as "SpriteComponent" in the "genie" bison namespace.
 */
#pragma once

#include "src/assets/atlas_ref.hpp"
#include "src/math/rect.hpp"
#include "src/scene/mesh_slicing.hpp"
#include "src/math/color.hpp"
#include "src/math/vec2.hpp"
#include "src/scene/component.hpp"
#include "src/scene/texture_filter_field.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace bdg::genie {

class asset_manager;
class shader_asset;

/**
 * @brief World-space quad (or grid of quads) an `object` renders as.
 *
 * Fields (registered by `register_sprite_component()`):
 *  - `"grid_cols"`/`"grid_rows"` (`int32_t`, default `1`) -- a value `>1`
 *    produces a grid of quads rather than a single quad.
 *  - `"size_mode"` (key, `"Sprite"` or `"Manual"`, default `"Sprite"`) --
 *    `"Sprite"` gives the mesh the pixel size of the image it shows (pushed in
 *    by `sync_image_pivots()`), falling back to `"width"`/`"height"` while no
 *    image is known; `"Manual"` always uses `"width"`/`"height"`.
 *  - `"width"`/`"height"` (`float`, default `0`) -- world-space size of the
 *    full mesh (see `"size_mode"`).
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
 *    `"emissive"`, `"texture_filter"` (spec/73_texture_filtering),
 *    `"shader_name"` and the shader's `"shader_params"`/
 *    `"shader_textures"` (texture paths). An `animated_sprite_component`
 *    shows its current frame through `show_frame()`, a runtime-only
 *    override of `"image"`.
 *
 * `grid_cols()`/`grid_rows()`/`width()`/`height()` below are cached
 * accessors (`component.hpp`'s "Hot field pointer cache" section) -- every
 * mesh cell of every object is read via `cell_count()`/`local_cell_rect()`
 * on (nearly) every render/picking pass, so both route through them rather
 * than `get_as()`.
 */
class sprite_component : public component {
 public:
  explicit sprite_component(bison::dynamic&& base) : component(std::move(base)) {}

  /// @brief Manual `clone_ptr()` override so a `sprite_component` clone stays
  ///        a `sprite_component` (see `component`'s doc comment).
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<sprite_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /// @brief Cached `get_as<int32_t>("grid_cols"_key, 1)`.
  int32_t grid_cols() const { return cached_field_or<int32_t>(*this, grid_cols_field_, bison::key_t{"grid_cols"}, 1); }

  /// @brief Cached `get_as<int32_t>("grid_rows"_key, 1)`.
  int32_t grid_rows() const { return cached_field_or<int32_t>(*this, grid_rows_field_, bison::key_t{"grid_rows"}, 1); }

  /// @brief Whether `"size_mode"` is `"Sprite"`: the image gives the size.
  bool sizes_from_image() const {
    return cached_field_or<bison::key_t>(*this, size_mode_field_, bison::key_t{"size_mode"}, bison::key_t{"Sprite"})
               .id == bison::key_t{"Sprite"}.id;
  }

  /// @brief The mesh width: the shown image's when sizes_from_image() and it
  ///        is known, else `"width"`.
  float width() const {
    if (image_pixel_size_.x > 0.0f && sizes_from_image())
      return image_pixel_size_.x;
    return cached_field_or<float>(*this, width_field_, bison::key_t{"width"}, 0.0f);
  }

  /// @brief The mesh height, as width().
  float height() const {
    if (image_pixel_size_.y > 0.0f && sizes_from_image())
      return image_pixel_size_.y;
    return cached_field_or<float>(*this, height_field_, bison::key_t{"height"}, 0.0f);
  }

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

  // ── Draw modes and fill (spec/44_game_ui/DESIGN.md sections 9.1, 9.2) ──

  /// @brief Whether the mesh draws build_mesh_pieces() pieces (a `Sliced`
  ///        or `Tiled` draw mode, or a fill) rather than its plain grid.
  bool uses_pieces() const;
  /// @brief Piece @p cell_index (corners and image UVs), for any mode: a
  ///        grid cell in `Simple` mode. An index past cell_count() (a stale
  ///        quad-tree entry) gives a zero-size piece.
  mesh_piece cell_piece(int cell_index) const;

  /// @brief The bounds of a cell for culling: `local_cell_rect()`, or
  ///        `shown_bounds()` when the views of a direction set show quads of
  ///        different sizes, so that turning a view never re-indexes.
  rect local_cull_rect(int cell_index) const {
    return extras_ && extras_->view_bounds ? *extras_->view_bounds : local_cell_rect(cell_index);
  }

  /// @brief Set by `sync_image_pivots()` to `shown_bounds()`; a change
  ///        re-indexes the object.
  void set_view_bounds(const std::optional<rect>& bounds);
  /// @brief The current inputs of build_mesh_pieces().
  mesh_slice_params slice_params() const;
  /// @brief The size (pixels) and nine-slice border of the image the mesh
  ///        shows, pushed in each frame by `sync_image_pivots()` for meshes
  ///        that use pieces or take their size from the image. Runtime-only.
  void set_image_metrics(vec2 pixel_size, std::array<float, 4> border);
  /// @brief The current image's pixel size (set_image_metrics()); zero
  ///        before the first sync or without an image.
  vec2 image_pixel_size() const { return image_pixel_size_; }

  /// @brief Set `"width"`/`"height"` and `"pivot"` (UI layout,
  ///        spec/44_game_ui section 5.2), re-cutting pieces and marking the
  ///        owner dirty on change.
  /// @return The number of fields that changed (0 when nothing did).
  int set_box(float width, float height, vec2 pivot);
  /// @brief Rebuilds the cached pieces if their inputs changed, marking the
  ///        owner's culling cells dirty when the pieces did. Called each
  ///        frame outside quad-tree rebuilds (`sync_image_pivots()`).
  void refresh_pieces();
  /// @brief Record @p obj as this component's owner (a scene loaded from
  ///        disk has no back-pointers until then), so mark_owner_dirty()
  ///        reaches its layer. Called by `layer` when it indexes @p obj.
  void bind_owner(object& obj);

  /// @brief `"color"`: the sprite's tint and opacity, default white.
  color4 color() const;
  /// @brief Sets `"color"`.
  void set_color(const color4& value);

  /// @brief `"pivot_source"` (`"Mesh"` or `"Image"`), cached.
  bison::key_t pivot_source() const {
    return cached_field_or<bison::key_t>(*this, pivot_source_field_, bison::key_t{"pivot_source"}, bison::key_t{"Mesh"});
  }

  /// @brief Whether `pivot_source()` is `"Image"`.
  bool uses_image_pivot() const { return pivot_source().id == bison::key_t{"Image"}.id; }

  /// @brief Cached `"texture_filter"`: how the image is sampled; none
  ///        (`"Inherit"`): as the layer says (spec/73_texture_filtering).
  std::optional<genie::texture_filter> filter() const {
    return texture_filter_of(*this, texture_filter_field_);
  }

  /// @brief `"cast_shadows"`: the object projects a shadow
  ///        (spec/33_2d_shadows/DESIGN.md section 5.2).
  bool casts_shadows() const {
    return cached_field_or<bool>(*this, cast_shadows_field_, bison::key_t{"cast_shadows"}, false);
  }
  /// @brief `"receive_shadows"`: shadows falling on the object darken it.
  bool receives_shadows() const {
    return cached_field_or<bool>(*this, receive_shadows_field_, bison::key_t{"receive_shadows"}, true);
  }
  /// @brief Whether `"ground_orientation"` is `"Flat"`: part of the ground
  ///        (a rug or puddle; foreshortened by perspective, never casts
  ///        shadows) rather than standing on it.
  bool flat_on_ground() const {
    return cached_field_or<bison::key_t>(
               *this, ground_orientation_field_, bison::key_t{"ground_orientation"}, bison::key_t{"Upright"})
               .id == bison::key_t{"Flat"}.id;
  }
  /// @brief `"ground_depth"`: how far the picture of an upright sprite runs
  ///        away from the viewer, in world units before the object's scale
  ///        (spec/49_fake_perspective/DESIGN.md section 3.10); 0 for `"Flat"`.
  float ground_depth() const {
    const float depth = cached_field_or<float>(*this, ground_depth_field_, bison::key_t{"ground_depth"}, 0.0f);
    return depth > 0.0f && !flat_on_ground() ? depth : 0.0f;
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
  /// @brief The image the mesh shows now, as a reference: the runtime frame
  ///        override (`show_frame()`) when set, else the language's override
  ///        of `"image"` (set_localized_image()), else `"image"`. Builds a
  ///        string: engine code asks `shown_image()` (shown_image.hpp).
  std::string current_image() const;
  /// @brief Runtime-only replacement of `"image"` for the current language
  ///        (spec/44_game_ui/DESIGN.md section 7.7), set by
  ///        `localize_mesh_images()`; ignored once `"image"` changes. Never
  ///        serialized or cloned. `std::nullopt` drops it.
  void set_localized_image(std::optional<std::string> reference);
  /// @brief The localized image, if one applies to the current `"image"`.
  std::optional<std::string> localized_image() const;
  /// @brief Runtime-only override of the shown image: frame @p frame of
  ///        @p source, set by `animation_manager` for the animation it plays.
  ///        Never serialized, cloned, replicated or undone.
  void show_frame(const atlas_ref& source, int32_t frame);
  /// @brief As show_frame(), with an image reference.
  void set_frame_image(const std::string& reference);
  /// @brief Drop the runtime frame override (back to `"image"`).
  void clear_frame_image();
  /// @brief Whether an animation's frame is shown (`show_frame()`).
  bool shows_animation() const { return frame_ && frame_->reference.empty(); }
  /// @brief Whether any frame override is set.
  bool frame_image_set() const { return frame_ != nullptr; }
  /// @brief The current frame override as a reference, if any.
  std::optional<std::string> frame_image() const;

  /// @brief What the mesh shows now, resolved
  ///        (spec/64_directional_sprites/DESIGN.md section 5.2): the frame
  ///        override's source, else the image. The names are compared with
  ///        the resolved ones on every call, so a raw write to `"image"` is
  ///        picked up.
  const atlas_ref& source(asset_manager& manager);
  /// @brief What the last `source()` returned, without comparing the names
  ///        again: for code without an asset manager, after the frame's
  ///        `sync_image_pivots()`.
  const atlas_ref& last_source() const { return frame_ ? frame_->source : image_ref_; }
  /// @brief The frame of `source()` shown; 0 for an image.
  int32_t frame() const { return frame_ ? frame_->frame : 0; }

  /// @brief `"emissive"` in [0, 1]: 0 lit, 1 unlit full albedo.
  float emissive() const;
  /// @brief The `"shader_name"` field (empty: built-in shader).
  std::string shader_name() const;
  /// @brief Set `"shader_name"`; the parameter/texture slots are rebuilt by
  ///        the next `resolved_shader()`. Also the field's setter.
  void set_shader_name(const std::string& name);

  /**
   * @brief The atlas of `source()`, loaded through @p manager on first use
   *        (`asset_manager::load()`: nothing else primes an atlas).
   * @return The atlas, or `nullptr` when the image is empty or malformed or
   *         the path is outside the sandbox.
   */
  atlas_asset* resolved_atlas(asset_manager& manager);
  /// @brief The image name part of `current_image()` (after `#`).
  std::string current_image_name() const;
  /// @brief The atlas path part of `current_image()` (before `#`).
  std::string current_atlas_path() const;

  /**
   * @brief The `"shader_name"` shader, loaded through @p manager on first
   *        use as `atlas()` is, rebuilding `"shader_params"`/
   *        `"shader_textures"` (`rebuild_shader_bindings()`) whenever the
   *        resolved shader or its loading state changed since they were last
   *        built. Values of same-named slots carry over.
   * @return The shader, which may still be loading or have failed to, or
   *         `nullptr` for the built-in one (empty or invalid name).
   */
  shader_asset* resolved_shader(asset_manager& manager);

 private:
  /// @brief The own image: the language's override or `"image"`.
  const std::string& own_image() const;

  /// @brief The cached pieces for the current slice_params().
  const std::vector<mesh_piece>& pieces() const;

  /// What most sprites never use (spec/66 CPU-6): made on first use.
  struct extras {
    std::optional<rect> view_bounds;
    std::array<float, 4> image_border{};
    std::vector<mesh_piece> pieces;
    std::optional<mesh_slice_params> pieces_params; ///< What `pieces` was made from.
    std::optional<std::string> localized_image;
    std::string localized_from; ///< The `"image"` localized_image replaces.
    std::shared_ptr<shader_asset> shader;
    std::string shader_name;
    shader_asset* last_bound_shader = nullptr;
  };
  extras& ensure_extras() const {
    if (!extras_)
      extras_ = std::make_unique<extras>();
    return *extras_;
  }

  std::optional<vec2> image_pivot_;
  vec2 image_pixel_size_{0.0f, 0.0f};
  // Surface caches (spec/42 section 3.1): runtime-only, never cloned; each
  // remembers what it was resolved for and is checked on every call.
  /// The frame override. `reference` is empty for an animation's frame.
  struct frame_override {
    atlas_ref source;
    int32_t frame = 0;
    std::string reference;
  };
  std::unique_ptr<frame_override> frame_;
  atlas_ref image_ref_; ///< The own image, resolved.
  mutable std::unique_ptr<extras> extras_;
  mutable bison::field_cache image_field_;
  mutable bison::field_cache emissive_field_;
  mutable bison::field_cache shader_name_field_;
  mutable bison::field_cache pivot_field_;
  mutable bison::field_cache pivot_source_field_;
  mutable bison::field_cache texture_filter_field_;
  mutable bison::field_cache cast_shadows_field_;
  mutable bison::field_cache receive_shadows_field_;
  mutable bison::field_cache ground_orientation_field_;
  mutable bison::field_cache shadow_height_field_;
  mutable bison::field_cache ground_depth_field_;
  mutable bison::field_cache grid_cols_field_;
  mutable bison::field_cache grid_rows_field_;
  mutable bison::field_cache size_mode_field_;
  mutable bison::field_cache width_field_;
  mutable bison::field_cache height_field_;
  mutable bison::field_cache color_field_;
  mutable bison::field_cache draw_mode_field_;
  mutable bison::field_cache fill_method_field_;
};

/**
 * @brief Register `sprite_component` as `"SpriteComponent"` in the `"genie"`
 *        bison namespace, with parent `"Component"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_sprite_component();

} // namespace bdg::genie
