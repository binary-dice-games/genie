// MIT License © 2026 Binary Dice Games
/**
 * @file texture_atlas_toolchain.hpp
 * @brief genie::toolchains::texture_atlas_toolchain -- packs a directory of
 *        loose per-image-per-channel source PNGs into a small number of
 *        texture atlas pages (spec/13_asset_toolchains/DESIGN.md's
 *        "`texture_atlas_toolchain`" section), registered under the name
 *        `"texture_atlas"`.
 */
#pragma once

#include "src/toolchains/toolchain.hpp"
#include "src/toolchains/toolchain_registry.hpp"

#include <optional>
#include <string>

namespace bdg::genie::toolchains {

/// @brief Which texture channel a source image supplies. `Color` and
///        `Albedo` are the same channel spelled two ways in a source
///        filename (`chair_color.png`/`chair_albedo.png` both mean the same
///        thing) -- `parse_atlas_image_name()` normalizes both to `Albedo`.
///        `Depth` is only recognized so legacy `*_depth` sources can be
///        skipped: depth maps are no longer baked
///        (spec/28_unified_deferred_rendering).
enum class atlas_channel { Albedo, Normal, Depth };

/// @brief One source filename, decoded per the naming convention
///        `<base_name>_<channel>[_<anim_name>_<frame>]` (e.g. `chair_color`,
///        `chair_normal`, `enemy_color_attack_01`) or a pattern of the
///        `.meta` (`atlas_naming`).
struct parsed_atlas_image_name {
  std::string base_name;
  atlas_channel channel = atlas_channel::Albedo;
  /// Empty for a non-animated image.
  std::string anim_name;
  /// -1 for a non-animated image (no trailing all-digit token after the
  /// channel token, or nothing follows the channel token at all).
  int frame = -1;
  /// The direction set a pattern's `{direction}` makes this a member of
  /// (`<base>` or `<base>_<animation>`), empty otherwise. The names above
  /// already end in the direction.
  std::string direction_set;
};

/**
 * @brief Parses @p file_stem (a filename with its extension already
 *        stripped) per the convention above.
 *
 * The channel token is the first token (splitting @p file_stem on `_`,
 * scanning left to right) matching `color`/`albedo`/`normal`/`depth`;
 * everything before it joins back into `base_name` (with `_`). A channel
 * token at position 0 (no base name) is invalid. If further tokens follow
 * the channel token, the last one is treated as `frame` if it is entirely
 * digits (and everything between the channel and that last token joins into
 * `anim_name`); otherwise every trailing token joins into `anim_name` and
 * `frame` stays -1 (not a strict error -- an image with a descriptive
 * suffix but no numeric frame is still a valid, distinctly-named logical
 * image, just not an animation frame).
 *
 * @return `std::nullopt` if no token in @p file_stem matches a known
 *         channel name, or the channel token is the first token (empty
 *         `base_name`).
 */
std::optional<parsed_atlas_image_name> parse_atlas_image_name(const std::string& file_stem);

/// @brief The manifest/thumbnail-file name for a logical image: `base_name`
///        alone for a non-animated image, or
///        `base_name_anim_name_<frame, zero-padded to 2 digits>` for an
///        animation frame (matching the spec's own `enemy_color_attack_01`
///        example's suffix shape).
std::string atlas_logical_image_name(const parsed_atlas_image_name& parsed);

/**
 * @brief Packs every source image in a `.meta`-declared directory source
 *        into the fewest pages of one size, one page set per
 *        channel (albedo always; normal only if any source image supplies
 *        it), both channels of one logical image sharing the same packed
 *        rect across their respective pages. `*_depth` sources are skipped.
 *
 * Registered as `"texture_atlas"`. Expects an `"images"` source role naming
 * a directory (not a file -- see `asset_processor.cpp`'s directory-source
 * handling) of loose PNGs named by `parse_atlas_image_name()`'s convention,
 * or by the `.meta`'s `"name_pattern"` and `"direction_names"`
 * (`atlas_naming`), and reads the largest page allowed off the `.meta`:
 * optional `"page_width"` and `"page_height"` (`int32_t`), each defaulting to
 * `"page_size"` (default 4096). The images are packed at that size, then the
 * pages shrink to the smallest area, each side a power of two or its maximum,
 * that needs no more pages. `"filter"`, `"padding"` and `"mipmaps"` say how
 * the pages are sampled and how far the images lie apart
 * (spec/73_texture_filtering/DESIGN.md). Writes:
 *  - `<output_name>.albedo.<n>.png` / `.normal.<n>.png`
 *    for each page `<n>` and each channel actually used anywhere in this
 *    atlas.
 *  - `<output_name>.thumbnails/<image name>.png` -- a small, standalone,
 *    downscaled crop per logical image, referenced directly by the editor's
 *    Asset window (no cropped-subrect `Image` widget support needed).
 *  - `<output_name>.atlas` -- a binary baked manifest (`page_width`, `page_height`,
 *    filter, mipmaps, channel page counts and each logical image's page index,
 *    pixel rect, animation, pivot and slice -- `src/baked/baked_atlas.hpp`).
 *
 * **Pivots** (spec/27_sprite_sorting/DESIGN.md section 3.4). Two optional
 * `.meta` fields set each image's pivot, a point normalized to the image
 * (`{0, 0}` top-left, `{1, 1}` bottom-right):
 *  - `"default_pivot"`: `[x, y]` for images no entry matches (default
 *    `[0.5, 0.5]`).
 *  - `"pivots"`: an array of `{"image": <name>, "pivot": [x, y]}` or
 *    `{"image": <name>, "pivot_px": [x, y]}` (pixels from the source
 *    image's top-left, normalized per matched image). `<name>` is a base
 *    name (`fire`), an animation (`fire_burn`) or a logical image
 *    (`fire_burn_02`); the most specific match wins.
 *
 *    A `"pivots"` entry with a `"name"` (e.g. `"fist"`) defines a named
 *    pivot point instead of the ground pivot (spec/27_sprite_sorting/
 *    DESIGN.md section 3.6), matched per name the same way; points may lie
 *    outside the image.
 *
 * Each image's manifest entry records its pivot (centre by default) and
 * named points. `process()` fails on an entry matching no image, a
 * duplicate (image, name) entry, both/neither pivot forms, or a value that
 * is not two finite numbers.
 *
 * **Colliders** (spec/27_sprite_sorting/DESIGN.md section 3.7). An optional
 * `"colliders"` array of `{"image": <name>, "box_px": [x, y, w, h]}`,
 * `{"image": <name>, "circle_px": [cx, cy, r]}` or `{"image": <name>,
 * "none": true}` (image pixels, `<name>` matched like `"pivots"`) records
 * each image's collider shape. Pieces of sliced images carry no named
 * pivots, collider or occluder.
 *
 * **Occluders** (spec/50_light_occlusion/DESIGN.md section 3.2.1). An
 * optional `"occluders"` array with exactly the entries of `"colliders"`
 * (`box_px`, `circle_px` or `none`) records each image's light occluder
 * shape. `process()` fails on a malformed entry or one matching no image.
 *
 * **Diamonds** (spec/75_buildings/DESIGN.md section 3.7). An optional
 * `"diamonds"` array of names (matched like `"pivots"`, or by the image a
 * piece was sliced from; a final `*` stands for any ending) marks the 2:1
 * pictures of flat cells in isometric art. Floors draw them fitted to the cell.
 * Pixels along the diamond's edge are made opaque and its normals are turned to
 * the cell's axes. `process()` fails on a name matching no image and on an
 * image that is not twice as wide as high.
 *
 * **Borders** (spec/44_game_ui/DESIGN.md section 9.1). An optional
 * `"borders"` array of `{"image": <name>, "border": [left, top, right,
 * bottom]}` (pixels, `<name>` matched like `"pivots"`) records nine-slice
 * borders, read by `SpriteComponent`'s `Sliced`/`Tiled` draw modes.
 *
 * **Directions** (spec/64_directional_sprites/DESIGN.md section 2.2). Images
 * or animations whose names differ only in a `-<direction>` ending
 * (`tree-down`, `tree-right`) form a direction set, stored in the manifest
 * under the name they share. An optional `"directions"` array of
 * `{"image": <set name>, "mirror": <bool>}` names a set that would be read
 * another way (a clip called `go-up`) or lets missing directions show their
 * left-right opposite mirrored. A `{direction}` in `"name_pattern"` names its
 * sets by itself. `process()` fails on a malformed or duplicate
 * entry or one matching no image.
 *
 * **Slices** (spec/30_tilemaps/DESIGN.md section 3.5). An optional `.meta`
 * `"slices"` array of `{"image": <name>, "tile_size": [w, h]}` (`<name>`
 * matched like `"pivots"`; optional `"offset": [x, y]` of the first piece and
 * `"spacing": [x, y]` between pieces) cuts each matched image -- every channel, so
 * normals line up -- into `w x h` pieces, row-major from the top-left,
 * each packed (and padded) as its own logical image named
 * `<base>@<col>,<row>` (an animation frame keeps its `_<anim>_<frame>`
 * suffix after that). A piece whose albedo is fully transparent is not
 * packed. Each piece's manifest entry carries its slice: source base name,
 * column, row and the source's column/row counts. `process()`
 * fails on an image whose size is not a multiple of its `tile_size`, an
 * entry matching no image, a duplicate entry, a malformed `tile_size`, or
 * any source file name containing `@` or `,` (reserved for pieces). With an
 * offset or spacing, pixels left over are ignored.
 *
 * **Named pieces** (spec/13_asset_toolchains/DESIGN.md "Slices"). An entry may
 * have `"pieces": [{"name": <name>, "rect": [x, y, w, h]}]` instead of
 * `"tile_size"`, or beside it: each rectangle becomes an image called `<name>`
 * that other lists (`"borders"`, `"pivots"`, `"colliders"`) can name. It carries no
 * slice. The source is not packed. `process()` fails on a rectangle outside the image
 * and on a name that is taken or contains `@ , _ # / \`.
 */
class texture_atlas_toolchain : public toolchain {
 public:
  /// An atlas is browsed as its images' own `.thumbnails/` crops, not as one tile.
  bool supports_thumbnail() const override {
    return false;
  }

  std::string name() const override {
    return "texture_atlas";
  }

  /// 1: binary `.atlas` (spec/40_binary_baked_assets). 2: pages shrink to fit.
  /// 3: rectangular pages. 5: lookup tables, 6: direction sets
  /// (spec/64_directional_sprites), 7: 16 directions.
  /// 8, 9: mipmaps (spec/73_texture_filtering). 10: diamonds (spec/75_buildings).
  uint32_t output_version() const override {
    return 10;
  }

  bool process(
      const toolchain_input& input,
      std::vector<std::filesystem::path>& outputs,
      std::string& error) const override;
};

/// @brief Registers a `texture_atlas_toolchain` under the name
///        `"texture_atlas"` into @p registry.
void register_texture_atlas_toolchain(toolchain_registry& registry);

} // namespace bdg::genie::toolchains
