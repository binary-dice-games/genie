// MIT License © 2026 Binary Dice Games
/**
 * @file baked_atlas.hpp
 * @brief The texture-atlas manifest schema: binary baked `.atlas`
 *        (spec/40_binary_baked_assets/DESIGN.md). Pages stay PNG files beside
 *        it. The source is an image folder; the JSON form below is the
 *        former manifest layout, kept for tests and tools that describe an
 *        atlas by hand.
 */
#pragma once

#include "src/math/facing.hpp"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace bdg::genie::baked {

/// @brief Version of the baked `.atlas` format.
inline constexpr uint32_t kAtlasFormatVersion = 6; // 4: direction sets, 5: 16 directions, 6: members of sets, diamonds

/// @brief One piece of a sliced source image (spec/30_tilemaps section 3.5).
struct atlas_slice_record {
  std::string source;
  int32_t col = 0;
  int32_t row = 0;
  int32_t cols = 1;
  int32_t rows = 1;
  bool operator==(const atlas_slice_record&) const = default;
};

/// @brief A named pivot point of an image (spec/27_sprite_sorting/DESIGN.md
///        section 3.6): normalized to the image like the ground pivot
///        (`{0, 0}` top-left, `{1, 1}` bottom-right, +y down), and may lie
///        outside `[0, 1]`.
struct atlas_point_record {
  std::string name;
  float x = 0.5f;
  float y = 0.5f;
  bool operator==(const atlas_point_record&) const = default;
};

/// @brief An image's collider shape in image pixels (spec/27_sprite_sorting
///        section 3.7): `"box"` uses `values` `[x, y, w, h]` (top-left and
///        size), `"circle"` uses `[cx, cy, radius]`.
struct atlas_collider_record {
  std::string shape;
  std::vector<float> values;
  bool operator==(const atlas_collider_record&) const = default;
};

/// @brief An image's light occluder (spec/50_light_occlusion/DESIGN.md
///        section 3.2.1): a box or circle in image pixels, stored exactly like
///        a collider.
using atlas_occluder_record = atlas_collider_record;

/// @brief One logical image: its pixel rect on a page and metadata.
struct atlas_image_record {
  std::string name;
  int32_t page = 0;
  int32_t x = 0;
  int32_t y = 0;
  int32_t w = 0;
  int32_t h = 0;
  std::string anim;  ///< "<base>_<animation>", or empty.
  int32_t frame = -1; ///< Frame number, -1 when not animated.
  float pivot_x = 0.5f;
  float pivot_y = 0.5f;
  std::optional<atlas_slice_record> slice;
  /// Nine-slice border in pixels: left, top, right, bottom
  /// (spec/44_game_ui/DESIGN.md section 9.1). Stored only when not zero.
  std::array<int32_t, 4> border{};
  /// Named pivot points, sorted by name. Stored only when not empty.
  std::vector<atlas_point_record> points;
  /// Collider shape; stored only when set.
  std::optional<atlas_collider_record> collider;
  /// Light occluder polygon; stored only when set.
  std::optional<atlas_occluder_record> occluder;
  /// The 2:1 picture of a flat cell: on the ground its edges' middles take
  /// the cell's corners (spec/75_buildings/DESIGN.md section 3.7).
  bool diamond = false;
  bool operator==(const atlas_image_record&) const = default;
};

/// @brief One animation (spec/64_directional_sprites/DESIGN.md section 5.1):
///        its frames are `count` images in a row from `first`, in order.
struct atlas_sequence_record {
  std::string name; ///< The images' `anim`.
  int32_t first = 0;
  int32_t count = 0;
  bool operator==(const atlas_sequence_record&) const = default;
};

/// @brief A direction set (spec/64_directional_sprites/DESIGN.md sections
///        2.2, 5.1): one still image or animation drawn from several sides.
struct atlas_set_record {
  std::string name;      ///< What its members' names share.
  bool animated = false; ///< Of animations rather than still images.
  int32_t count = 1;     ///< Frames of every member.
  /// First image of each slot (`kDirectionNames`), all filled.
  std::array<int32_t, kDirectionSlots> first{};
  uint16_t mirrored = 0; ///< Bit `s`: slot `s` is drawn mirrored left to right.
  /// Bit `s`: slot `s` shows a picture of that direction, drawn or (with
  /// `"mirror"`) mirrored, and not the nearest one in its place.
  uint16_t members = 0;
  int32_t directions = 8; ///< Turns that show a difference (`directions_shown()`): 8 or 16.
  /// In every frame all slots share size and pivot, as drawn.
  bool same_box = false;
  /// `same_box`, and all slots share the collider as well.
  bool same_collider = false;
  bool operator==(const atlas_set_record&) const = default;
};

/// @brief An entry of the `.meta`'s `"directions"`: a set named by hand.
struct atlas_direction_rule {
  std::string image;   ///< The set's name, `<base>` or `<base>_<animation>`.
  bool mirror = false; ///< Missing directions take their mirrored opposite.
  /// Whether an image must match. False for sets a name pattern implies.
  bool required = true;
};

/// @brief The content of one atlas manifest.
struct atlas_data {
  int32_t page_width = 0;  ///< Of every page.
  int32_t page_height = 0;
  std::string filter = "linear"; ///< "linear", "nearest" or "pixel_art".
  int32_t mip_levels = 0; ///< Mipmaps in which the padding keeps the images apart.
  int32_t albedo_pages = 0;
  int32_t normal_pages = 0;
  /// The frames of an animation lie next to each other, in order.
  std::vector<atlas_image_record> images;
  // Lookup tables, made by build_atlas_tables().
  std::vector<int32_t> images_by_name;          ///< Image numbers, sorted by image name.
  std::vector<atlas_sequence_record> sequences; ///< Sorted by name.
  std::vector<atlas_set_record> sets;           ///< Sorted by name, stills first.
  bool operator==(const atlas_data&) const = default;
};

/**
 * @brief Make @p data ready to use: drops images that cannot be shown (no
 *        name, page or size; of two with one name, the first), moves the
 *        frames of each animation together, in frame order, to where its
 *        first image is, and fills the lookup tables. Whoever builds an
 *        `atlas_data` calls it once, so that loading computes nothing
 *        (spec/64_directional_sprites/DESIGN.md section 5.1).
 *
 * Names that differ only in a `-<direction>` ending form a direction set. One
 * that shares its name with a real image or animation, or whose animations
 * have different frame numbers, is left out with a warning.
 * @param rules     Declared sets. Their members join no other set.
 * @param warnings  Appended to when given.
 * @throws std::runtime_error for a required rule that no image matches.
 */
void build_atlas_tables(atlas_data& data, const std::vector<atlas_direction_rule>& rules = {},
    std::vector<std::string>* warnings = nullptr);

/// @brief The baked `.atlas` bytes of @p data (after build_atlas_tables()).
std::vector<uint8_t> encode_atlas(const atlas_data& data);

/// @brief Inverse of encode_atlas().
/// @throws baked_error on a bad or stale file.
atlas_data decode_atlas(const uint8_t* bytes, size_t size);

/**
 * @brief Parse the JSON manifest form (`page_width` and `page_height`, or
 *        `page_size` for a square page; `filter`, `channels`
 *        `{albedo, normal}`, `images` `[{name, page, x, y, w, h, anim,
 *        frame, pivot, slice, border, points, collider, occluder}]`; `points` is an
 *        array of `{name, pivot: [x, y]}`, `collider` an object
 *        `{shape, values}`, `occluder` an object `{points, closed}`;
 *        `directions` as in the `.meta`). Malformed images are skipped, as the
 *        engine always did. The lookup tables are built.
 * @throws std::runtime_error on invalid JSON, a missing page size or a
 *         direction set without images.
 */
atlas_data atlas_from_json(const std::string& text);

} // namespace bdg::genie::baked
