// MIT License © 2026 Binary Dice Games
/**
 * @file atlas_asset.hpp
 * @brief genie::atlas_asset -- a parsed `.atlas` texture-atlas manifest
 *        (baked by the `"texture_atlas"` build-time toolchain,
 *        `src/toolchains/texture_atlas_toolchain.hpp`), registered as
 *        "AtlasAsset" in the "genie" bison namespace.
 */
#pragma once

#include "src/assets/asset.hpp"
#include "src/baked/baked_atlas.hpp"
#include "src/math/rect.hpp"
#include "src/render/deferred_renderer.hpp"

#include <imgui.h>

#include <array>
#include <cstdint>
#include <optional>
#include <string>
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
  /// Named pivot points (the `.meta`'s named `"pivots"`), sorted by name.
  std::vector<atlas_point> points;
  /// Collider shape (the `.meta`'s `"colliders"`), if any.
  std::optional<atlas_collider> collider;
  /// Light occluder polygon (the `.meta`'s `"occluders"`), if any.
  std::optional<atlas_occluder> occluder;
};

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

  /// @return The page/UV entry for logical image @p name, or `std::nullopt`
  ///         if this atlas has no image with that name.
  std::optional<atlas_image_entry> find_image(const std::string& name) const;

  /// @brief Every distinct animation name found for @p base_name -- i.e.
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
  ///        `"<base>_<anim>"`), sorted by frame number; cached per name.
  ///        Empty if no image has that animation.
  const std::vector<std::string>& animation_frames(const std::string& full_anim) const;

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
    return page_size_;
  }

  /// @brief How this atlas's pages are sampled: the manifest's `"filter"`
  ///        (`"nearest"` for pixel art, `"linear"` otherwise and by default).
  texture_filter filter() const {
    return filter_;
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

 private:
  vec2 page_size_{0, 0};
  texture_filter filter_ = texture_filter::Linear;
  int32_t albedo_pages_ = 0;
  int32_t normal_pages_ = 0;
  std::unordered_map<std::string, atlas_image_entry> images_;
  // Per-renderer/per-session GPU handles -- like texture_asset::texture_id_,
  // deliberately not a bison field (never serialized/cloned; see clone_ptr()
  // above, which leaves this default-constructed empty on a clone).
  std::unordered_map<uint64_t, ImTextureID> page_texture_cache_;
  mutable std::unordered_map<std::string, std::vector<std::string>> animation_frames_cache_;
};

/**
 * @brief Register `atlas_asset` as `"AtlasAsset"` in the `"genie"` bison
 *        namespace, with parent `"Asset"_key`.
 *
 * Safe to call more than once (see `register_asset()`).
 */
void register_atlas_asset();

} // namespace bdg::genie
