// MIT License © 2026 Binary Dice Games
/**
 * @file sprite_pivot_editor.hpp
 * @brief The `SpritePivotEditor` UI element: the Inspector's preview of a
 *        selected atlas image, with its ground pivot, named pivot points and
 *        collider drawn as draggable handles
 *        (spec/27_sprite_sorting/DESIGN.md section 3.8).
 */
#pragma once

#include "src/assets/atlas_asset.hpp"
#include "src/math/vec2.hpp"

#include <context/context.hpp>
#include <imgui/imgui_renderer.hpp>
#include <ui/ui_element.hpp>

#include <optional>
#include <string>

namespace bdg::genie {

class context;

/// @brief Register the "SpritePivotEditor" element in the "wish" bison
///        namespace. Fields: `"image"` (`"<atlas>#<image>"`), `"height"`
///        (pixels, default 240), `"inherited"` (point names, one per line,
///        that the image inherits from a broader `.meta` entry: drawn
///        hollow). Safe to call more than once.
void register_sprite_pivot_editor_element();

/// @brief What a handle of the preview edits.
struct sprite_handle {
  /// The `box_*`/`circle_*` kinds edit the collider, the `occluder_*` ones the
  /// light occluder.
  enum class kind {
    ground,
    point,
    box_min,
    box_max,
    circle_centre,
    circle_radius,
    occluder_min,
    occluder_max,
    occluder_centre,
    occluder_radius
  };
  kind what = kind::ground;
  std::string name; ///< The point's name (`point` only).
  vec2 px{0, 0};    ///< Position in image pixels.
};

/**
 * @brief Draws and drives a `SpritePivotEditor`: the image (fitted with a
 *        margin so points outside it stay visible) on a checkerboard, its
 *        bounds, the collider (green), the ground pivot (orange cross) and
 *        named points (cyan, labelled). Dragging a handle moves it, snapped
 *        to whole pixels (Shift: 1/4 pixel); on release the change is one
 *        undoable `.meta` edit (`make_sprite_meta_command()`), rebaking the
 *        atlas. A box collider is dragged by its corners, a circle by its
 *        centre and right-hand rim.
 * @param s  Must be a `genie::context`.
 */
void render_sprite_pivot_editor(bdg::wish::imgui_renderer& r, const bdg::wish::ui_element& node,
    const bdg::wish::context& s);

/**
 * @brief @p shape (a collider or occluder box/circle) after its handle
 *        @p what is dragged to @p px: a box corner moves (the box stays
 *        normalised), a circle's centre moves, or its rim sets the radius.
 * @return nullopt when the result would be empty (zero-size box, zero radius).
 */
std::optional<atlas_collider> dragged_sprite_shape(const atlas_collider& shape, sprite_handle::kind what, vec2 px);

/**
 * @brief Writes the edit of dragging @p handle to @p px into the `.meta` of
 *        atlas image @p path, as one undoable command (what a drag commits
 *        on release; also used by tests).
 * @param collider  The image's current collider (box/circle handles).
 * @param occluder  The image's current light occluder (`occluder_*` handles).
 * @return Whether a command ran.
 */
bool commit_sprite_handle(context& ctx, const std::string& path, const sprite_handle& handle, vec2 px,
    const std::optional<atlas_collider>& collider, const std::optional<atlas_collider>& occluder = std::nullopt);

} // namespace bdg::genie
