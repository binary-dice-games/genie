// MIT License © 2026 Binary Dice Games
/**
 * @file atlas_asset.hpp
 * @brief genie::atlas_asset -- a parsed `.atlas` texture-atlas manifest
 *        (baked by the `"texture_atlas"` build-time toolchain,
 *        `src/toolchains/texture_atlas_toolchain.hpp`), registered as
 *        "AtlasAsset" in the "genie" bison namespace.
 */
#pragma once

#include "src/assets/published.hpp"
#include "src/assets/asset.hpp"
#include "src/baked/baked_atlas.hpp"
#include "src/math/rect.hpp"
#include "src/render/deferred_renderer.hpp"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace bdg::genie {

/// @brief Which page set a sampled channel comes from. Mirrors
///        `toolchains::atlas_channel` (`texture_atlas_toolchain.hpp`) in
///        spirit only, not by shared type -- the two live in independent
///        targets (`genie_toolchains` has no `wish`/`genie_server`
///        dependency) and, like the shader-manifest toolchain/runtime pair
///        before this, only share a JSON text contract, never a C++ type.
///        There is no depth channel: a manifest's `"channels": {"depth": n}`
///        (written before spec/28_unified_deferred_rendering) is ignored.
enum class atlas_channel { Albedo, Normal };

/// @brief Where a piece of a sliced image sits in its source
///        (spec/30_tilemaps/DESIGN.md section 3.5): the manifest's
///        `"slice"` entry, written by the atlas toolchain's `"slices"`
///        option.
struct atlas_slice {
  std::string source;  ///< The source image's base name, e.g. `"house"`.
  int32_t col = 0;
  int32_t row = 0;
  int32_t cols = 0;    ///< Pieces per row of the whole source image.
  int32_t rows = 0;
};

/// @brief A named pivot point of an image (spec/27_sprite_sorting/DESIGN.md
///        section 3.6), e.g. `"fist"`: normalized like
///        `atlas_image_entry::pivot`, possibly outside `[0, 1]`.
struct atlas_point {
  std::string name;
  vec2 pos{0.5f, 0.5f};
};

/// @brief An image's collider shape (spec/27_sprite_sorting section 3.7), in
///        the image's pixels (+y down).
struct atlas_collider {
  enum class kind { Box, Circle };
  kind shape = kind::Box;
  rect box;             ///< Box: top-left `min`, bottom-right `max`.
  vec2 centre{0, 0};    ///< Circle centre.
  float radius = 0.0f;  ///< Circle radius.
};

/// @brief An image's light occluder (spec/50_light_occlusion/DESIGN.md
///        section 3.2.1): a box or circle in the image's pixels (+y down),
///        drawn like the collider in the Inspector's sprite preview.
using atlas_occluder = atlas_collider;

/// @brief One logical image's location within its atlas: which page (per
///        channel -- every channel of one logical image shares the same
///        page index and rect, see `texture_atlas_toolchain.hpp`) and its
///        normalized `[0,1]` UV sub-rect within that page.
struct atlas_image_entry {
  std::string name;
  int32_t page = -1;
  rect uv;
  /// `"<base_name>_<anim_name>"` (e.g. `"enemy_attack"`), or empty if this
  /// logical image is not part of an animation -- mirrors the manifest's
  /// own optional `"anim"` field (`texture_atlas_toolchain.hpp`'s
  /// `serialize_images()`).
  std::string anim;
  /// Frame number within `anim`, or -1 if `anim` is empty or the source
  /// image had no numeric frame suffix.
  int32_t frame = -1;
  /// Normalized pivot within the image (`{0, 0}` top-left, `{1, 1}`
  /// bottom-right, +y down): the manifest's optional `"pivot"`, baked from
  /// the atlas `.meta`'s `"pivots"` (spec/27_sprite_sorting/DESIGN.md
  /// section 3.4). The centre when the manifest has none.
  vec2 pivot{0.5f, 0.5f};
  /// Set when this image is a piece of a sliced source image.
  std::optional<atlas_slice> slice;
  /// The image's size in pixels.
  vec2 pixel_size{0.0f, 0.0f};
  /// Nine-slice border in pixels: left, top, right, bottom (all zero when
  /// none; spec/44_game_ui/DESIGN.md section 9.1).
  std::array<float, 4> border{};
  /// The 2:1 picture of a flat cell in isometric art (the `.meta`'s
  /// `"diamonds"`, spec/75_buildings/DESIGN.md section 3.7).
  bool diamond = false;
  /// Named pivot points (the `.meta`'s named `"pivots"`), sorted by name.
  std::vector<atlas_point> points;
  /// Collider shape (the `.meta`'s `"colliders"`), if any.
  std::optional<atlas_collider> collider;
  /// Light occluder polygon (the `.meta`'s `"occluders"`), if any.
  std::optional<atlas_occluder> occluder;
};

/// @brief Images in a row of an atlas: the frames of an animation in order,
///        or one still image. Frame `f` is image `first + f`.
struct atlas_sequence {
  int32_t first = -1;
  int32_t count = 0;
  bool operator==(const atlas_sequence&) const = default;
};

/**
 * @brief What an image or animation name of an atlas stands for, as numbers
 *        (spec/64_directional_sprites/DESIGN.md section 5.2). Valid while the
 *        atlas's `generation()` is the handle's: a reload may renumber the
 *        images, so a handle is never saved.
 */
struct atlas_handle {
  uint64_t generation = 0;
  atlas_sequence sequence; ///< Of slot 0 for a direction set.
  int32_t set = -1;        ///< The direction set, or -1 for one image or animation.
  /// @brief Whether the name was found.
  explicit operator bool() const { return sequence.count > 0; }
  bool operator==(const atlas_handle&) const = default;
};

/// @brief @p shape of an image @p image_width pixels wide as it is when the
///        image is drawn mirrored left to right.
inline atlas_collider mirrored_shape(atlas_collider shape, float image_width) {
  const float left = shape.box.min.x;
  shape.box.min.x = image_width - shape.box.max.x;
  shape.box.max.x = image_width - left;
  shape.centre.x = image_width - shape.centre.x;
  return shape;
}

/// @brief The local-space position of image point @p uv (normalized, +y
///        down) on a quad of @p size whose normalized pivot is @p pivot
///        (the quad's origin): `(uv - pivot) * size`.
inline vec2 image_point_local(vec2 uv, vec2 pivot, vec2 size) {
  return {(uv.x - pivot.x) * size.x, (uv.y - pivot.y) * size.y};
}

/// @brief Splits a `"<atlas path>#<image name>"` reference (the form the
///        editor's Asset window drags onto a mesh's `"image"` slot, and
///        the form `sprite_component::"image"` stores) into its two
///        parts. Splits on the **first** `#` before any sandbox path
///        resolution is attempted -- mirrors the existing
///        `"<class>|<path>"` drag-payload split precedent
///        (`inspector_window.cpp`'s `on_asset_dropped()`), never asking
///        `wish::file_service::resolve_path()` to understand `#` itself.
/// @return `{atlas_path, image_name}`, or `std::nullopt` if @p reference
///         has no `#`, or either half would be empty.
std::optional<std::pair<std::string, std::string>> split_atlas_reference(const std::string& reference);

/// @brief The resource-relative path of one packed page image, derived
///        purely from @p atlas_relative_path's own stem -- no data from a
///        loaded `atlas_asset` is needed, since `texture_atlas_toolchain`'s
///        page-naming convention (`<atlas stem>.<channel>.<page>.png`,
///        sibling to the `.atlas` file) is fixed. E.g.
///        `atlas_page_relative_path("textures/demo.atlas",
///        atlas_channel::Albedo, 0)` -> `"textures/demo.albedo.0.png"`.
std::string atlas_page_relative_path(const std::string& atlas_relative_path, atlas_channel channel, int32_t page_index);

/**
 * @brief A parsed `.atlas` manifest: page size, which channels are present,
 *        and each logical image's page/UV-rect. The file is a binary baked
 *        manifest (`src/baked/baked_atlas.hpp`) written by
 *        `texture_atlas_toolchain`.
 *
 * Like `shader_asset`, `load_contents()` only parses/indexes the manifest
 * text -- it never touches page pixel data or GPU state, and runs on
 * `asset_manager`'s background worker with no `wish::file_service`/
 * `asset_manager` access of its own. Unlike `shader_asset`, it needs no
 * sibling-path safety check of its own: page paths are derived purely by
 * naming convention (`atlas_page_relative_path()` above) from the *caller's*
 * already-sandboxed atlas path, not from anything read out of the manifest
 * itself.
 */
class atlas_asset : public asset {
 public:
  explicit atlas_asset(bison::dynamic&& base) : asset(std::move(base)) {}

  /// @brief Manual `clone_ptr()` override so an `atlas_asset` clone stays
  ///        an `atlas_asset` (see `texture_asset::clone_ptr()`'s comment).
  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<atlas_asset>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /// @brief Load a binary baked `.atlas`. @return false (logged) for a
  ///        missing, stale or corrupt file, or one with no usable image.
  bool load_contents(const std::filesystem::path& resolved_path) override;

  /// @brief Index @p manifest (as load_contents() does after decoding).
  ///        Caller holds `write_lock()`. @return false with no albedo page
  ///        or no usable image.
  bool apply(const baked::atlas_data& manifest);

  // ── Images by number (spec/64_directional_sprites/DESIGN.md section 5) ──

  /// @brief Changes on every load, never the same for two atlases; 0 before
  ///        the first one. Handles and image numbers of another generation
  ///        are stale.
  uint64_t generation() const { return content_->generation; }

  /// @brief Atlas loads of the whole process so far. What is read from an
  ///        atlas after asking is at least as new as this count, so it is
  ///        up to date until the count changes.
  static uint64_t load_count();
  /// @brief As load_count(), but counted before a load's images appear: equal
  ///        to an earlier load_count(), no atlas changed since then.
  static uint64_t started_load_count();

  /// @brief Number of images.
  int32_t image_count() const { return static_cast<int32_t>(content_->images.size()); }

  /// @brief Image @p index, in `[0, image_count())`. The reference outlives a
  ///        reload by `published::kGrace`; the index does not (`generation()`).
  const atlas_image_entry& image(int32_t index) const { return content_->images[static_cast<size_t>(index)]; }

  /// @brief The number of image @p name, or of the image a set of still
  ///        images with that name shows at slot 0, or -1. A binary search: keep the
  ///        result (with `generation()`) instead of asking every frame.
  int32_t image_index(std::string_view name) const;

  /// @brief The handle of still image @p name, a sequence of one, or of the
  ///        direction set of still images with that name.
  atlas_handle find_still(std::string_view name) const;

  /// @brief The handle of animation @p full_anim (`"<base>_<anim>"`), or of
  ///        the direction set of animations with that name.
  atlas_handle find_animation(std::string_view full_anim) const;

  /// @brief Frame @p frame (a position, clamped to the sequence) of
  ///        @p handle, or null for a stale or empty one.
  /// @param slot  The direction (`direction_slot()`) of a set to show;
  ///              ignored for anything else.
  const atlas_image_entry* image_of(const atlas_handle& handle, int32_t frame = 0, int slot = 0) const {
    const content& c = *content_;
    if (!handle || handle.generation != c.generation)
      return nullptr;
    const int32_t first = handle.set < 0 ? handle.sequence.first
                                         : c.sets[static_cast<size_t>(handle.set)].first[static_cast<size_t>(slot)];
    return &c.images[static_cast<size_t>(first + std::clamp(frame, 0, handle.sequence.count - 1))];
  }

  /// @brief Direction set @p index (`atlas_handle::set`); valid until a
  ///        reload.
  const baked::atlas_set_record& direction_set(int32_t index) const {
    return content_->sets[static_cast<size_t>(index)];
  }

  // ── Images by name, for tools and scripts ─────────────────────────────

  /// @return The page/UV entry for logical image @p name (a copy), or
  ///         `std::nullopt` if this atlas has no image with that name.
  std::optional<atlas_image_entry> find_image(const std::string& name) const;

  /// @brief The names of @p base_name's direction sets of animations, then
  ///        every distinct animation name found for it -- i.e.
  ///        every image entry whose `anim` field is `"<base_name>_<X>"`,
  ///        with the `"<base_name>_"` prefix stripped, deduplicated and
  ///        sorted. Used by `animated_sprite_component`'s Inspector dropdown
  ///        (spec/14_animation/DESIGN.md) to list the animations available for
  ///        a given referenced image.
  /// @param base_name  The image's base name, e.g. `"enemy"` for source
  ///                    files named `enemy_color_attack_01.png` etc.
  std::vector<std::string> animation_names(const std::string& base_name) const;

  /// @brief Every frame of animation `"<base_name>_<animation_name>"`,
  ///        sorted by frame number ascending -- the exact sequence
  ///        `animated_sprite_component` plays back.
  /// @return Logical image names (pass to `find_image()`), or empty if no
  ///         image entry matches.
  std::vector<std::string> animation_frame_names(const std::string& base_name, const std::string& animation_name) const;

  /// @brief Frames of animation @p full_anim (an entry's `anim` value,
  ///        `"<base>_<anim>"`), sorted by frame number. Empty if no image
  ///        has that animation.
  std::vector<std::string> animation_frames(const std::string& full_anim) const;

  /// @brief Every image name in this atlas, sorted.
  std::vector<std::string> image_names() const;

  /// @brief The pieces of sliced source @p source as
  ///        `{image name, slice}` pairs, row-major (non-animated pieces and
  ///        the first frame of animated ones; transparent pieces the
  ///        toolchain skipped are absent). Empty if @p source was not
  ///        sliced.
  std::vector<std::pair<std::string, atlas_slice>> slices_of(const std::string& source) const;

  /// @brief Every sliced source name in this atlas, sorted, deduplicated.
  std::vector<std::string> slice_sources() const;

  /// @brief Every page's width and height in pixels, or zero if this atlas
  ///        hasn't loaded successfully.
  vec2 page_size() const {
    return content_->page_size;
  }

  /// @brief How this atlas's pages are sampled: the manifest's `"filter"`
  ///        (`"linear"` by default), where the project, the layer and the
  ///        component leave it to the atlas.
  texture_filter filter() const {
    return content_->filter;
  }

  /// @brief Mipmaps of the pages in which the images stay apart, 0-6.
  int32_t mip_levels() const {
    return content_->mip_levels;
  }

  /// @brief Number of pages @p channel has (0 if no source image in this
  ///        atlas supplied that channel -- matches
  ///        `texture_atlas_toolchain`'s "only emit pages a channel actually
  ///        uses" behavior).
  int32_t page_count(atlas_channel channel) const;

  /// @brief The resolved GPU texture handle previously cached via
  ///        `set_cached_page_texture()` for (@p channel, @p page_index), or
  ///        0 if not yet resolved this session -- mirrors
  ///        `texture_asset::texture_id()`'s per-instance cache, just keyed
  ///        by (channel, page) instead of there being only one texture.
  ImTextureID cached_page_texture(atlas_channel channel, int32_t page_index) const;

  /// @brief Caches @p id as the resolved GPU handle for (@p channel,
  ///        @p page_index).
  void set_cached_page_texture(atlas_channel channel, int32_t page_index, ImTextureID id);

  /// @brief Forget the cached page handles if they were got at another
  ///        `deferred_capable_renderer::texture_epoch()` than @p epoch.
  void sync_page_textures(uint64_t epoch) {
    if (epoch != page_texture_epoch_) {
      page_texture_cache_.clear();
      page_texture_epoch_ = epoch;
    }
  }

 private:
  /// What one load read. Never changed after it is published.
  struct content {
    uint64_t generation = 0;
    vec2 page_size{0, 0};
    texture_filter filter = texture_filter::Linear;
    int32_t mip_levels = 0;
    int32_t albedo_pages = 0;
    int32_t normal_pages = 0;
    std::vector<atlas_image_entry> images;
    std::vector<int32_t> images_by_name;
    std::vector<baked::atlas_sequence_record> sequences; ///< Sorted by name.
    std::vector<baked::atlas_set_record> sets;           ///< Sorted by name, stills first.

    int32_t image_index(std::string_view name) const;
  };
  published<content> content_;
  // Per-renderer/per-session GPU handles -- like texture_asset::texture_id_,
  // deliberately not a bison field (never serialized/cloned; see clone_ptr()
  // above, which leaves this default-constructed empty on a clone).
  // Render thread only; of the load `page_texture_generation_`.
  std::unordered_map<uint64_t, ImTextureID> page_texture_cache_;
  uint64_t page_texture_epoch_ = 0;
  uint64_t page_texture_generation_ = 0;
};

/**
 * @brief Register `atlas_asset` as `"AtlasAsset"` in the `"genie"` bison
 *        namespace, with parent `"Asset"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_atlas_asset();

} // namespace bdg::genie
