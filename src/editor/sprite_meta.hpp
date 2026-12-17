// MIT License © 2026 Binary Dice Games
/**
 * @file sprite_meta.hpp
 * @brief Edits of one atlas image's own entries in its atlas `.meta`
 *        (spec/27_sprite_sorting/DESIGN.md sections 3.6, 3.7): the ground
 *        pivot, named pivot points and the collider, written by the
 *        Inspector's sprite section and its `SpritePivotEditor` preview.
 *
 * Every function edits only the entries whose `"image"` is exactly the
 * logical image name; broader entries (a base or animation name) are
 * inherited by the image and left alone. Positions are image pixels from
 * the top-left (`"pivot_px"`, `"box_px"`, `"circle_px"`).
 */
#pragma once

#include "src/assets/atlas_asset.hpp"
#include "src/editor/editor_command.hpp"
#include "src/math/vec2.hpp"

#include <nlohmann/json.hpp>

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace bdg::genie {

class context;

namespace sprite_meta {

using ojson = nlohmann::ordered_json;

/// @brief Whether @p meta has a `"pivots"` entry for exactly @p image and
///        point @p name (`""` = the ground pivot).
bool has_pivot(const ojson& meta, const std::string& image, const std::string& name);

/// @brief Sets (adding it if needed) the exact entry of point @p name of
///        @p image to @p px pixels, rounded to 1/100 pixel.
void set_pivot(ojson& meta, const std::string& image, const std::string& name, vec2 px);

/// @brief Removes the exact entry of point @p name of @p image.
/// @return false if there is none.
bool remove_pivot(ojson& meta, const std::string& image, const std::string& name);

/// @brief Renames point @p from of @p image to @p to.
/// @return false if @p to is empty or already used by @p image, or @p from
///         has no exact entry.
bool rename_pivot(ojson& meta, const std::string& image, const std::string& from, const std::string& to);

/// @brief A point name not yet used by @p image: `"pivot"`, `"pivot2"`, ...
std::string unused_pivot_name(const ojson& meta, const std::string& image, const atlas_image_entry* entry);

/// @brief Sets @p image's collider: an exact `"box_px"`/`"circle_px"`
///        entry, or with no @p collider an exact `{"none": true}` entry
///        when another image's entry could be inherited, else no entry.
void set_collider(ojson& meta, const std::string& image, const std::optional<atlas_collider>& collider);

/// @brief Whether @p meta has a `"colliders"` entry for exactly @p image.
bool has_collider(const ojson& meta, const std::string& image);

/// @brief Sets @p image's light occluder (spec/50_light_occlusion DESIGN
///        3.2.1), a box or circle like `set_collider()`: an exact
///        `"box_px"`/`"circle_px"` entry, or with no @p occluder
///        an exact `{"none": true}` entry when another image's entry could be
///        inherited, else no entry.
void set_occluder(ojson& meta, const std::string& image, const std::optional<atlas_occluder>& occluder);

/// @brief Whether @p meta has an `"occluders"` entry for exactly @p image.
bool has_occluder(const ojson& meta, const std::string& image);

/**
 * @brief Recomputes @p entry's pivot, named points, collider and occluder from @p meta,
 *        matched as the atlas toolchain does (most specific entry wins): what
 *        a rebake of @p image would give. Used while the atlas is not rebaked.
 */
void apply_to_entry(const ojson& meta, const std::string& image, atlas_image_entry& entry);

} // namespace sprite_meta

/**
 * @brief @p entry of atlas image @p path (`"<atlas>#<image>"`) as the editor
 *        shows it: with the `.meta`'s pivots and collider when the atlas has
 *        edits waiting for a rebuild.
 */
atlas_image_entry current_sprite_entry(context& ctx, const std::string& path, atlas_image_entry entry);

/**
 * @brief The traced alpha outline of atlas image @p path (`"<atlas>#<image>"`),
 *        in image pixels (`trace_alpha()` on the image's rect of the baked
 *        albedo page; spec/50_light_occlusion DESIGN 3.2.1).
 * @return Empty when the atlas or its page cannot be read, or the image has
 *         no opaque pixels.
 */
std::vector<vec2> trace_image_outline(context& ctx, const std::string& path);

/**
 * @brief An undoable edit of the `.meta` of atlas image @p path
 *        (`"<atlas>#<image>"`): @p mutate changes the parsed `.meta`, the
 *        file is written (`set_asset_files_command`); the atlas waits for a
 *        rebuild.
 * @param setting  What changes, for the history label (e.g. `pivot "fist"`).
 * @return Null if the atlas has no `.meta`, @p path names no image, or
 *         @p mutate returns false.
 */
std::unique_ptr<editor_command> make_sprite_meta_command(context& ctx, const std::string& path,
    const std::string& setting, const std::function<bool(nlohmann::ordered_json& meta, const std::string& image)>& mutate);

} // namespace bdg::genie
