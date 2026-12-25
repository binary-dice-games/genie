// MIT License © 2026 Binary Dice Games
/**
 * @file world_view.hpp
 * @brief Drawing worlds in the editor (docs/worlds.md): the `WorldEditor` UI
 *        element the World panel is made of, and the scene's bounds and
 *        neighbours in the Scene view.
 */
#pragma once

#include "src/math/view_2d.hpp"

#include <context/context.hpp>
#include <imgui.h>
#include <imgui/imgui_renderer.hpp>
#include <ui/ui_element.hpp>

namespace bdg::genie {

class scene;

/// @brief Register the "WorldEditor" element in the "wish" bison namespace.
///        No fields: it edits `editor_manager::world_path()`. Safe to call
///        more than once.
void register_world_editor_element();

/**
 * @brief Draws and drives the `WorldEditor`: a bar to pick or create the
 *        world, the selected scene's fields, and the map.
 *
 * On the map, dragging over an empty spot draws the bounds of a new scene,
 * dragging a rectangle moves it and dragging its edges resizes it, snapped to
 * the world's grid; a double click opens the scene in the editor. Rectangles
 * show their scene's preview (scene_preview.hpp). Every gesture is one undo
 * step (`edit_world_command`), written to disk at once.
 * @param s  Must be a `genie::context`.
 */
void render_world_editor(
    bdg::wish::imgui_renderer& r, const bdg::wish::ui_element& node, const bdg::wish::context& s);

/// @brief Register the "WorldPreview" element in the "wish" bison namespace.
///        Fields: `"asset"` (path of a `.world`), `"height"` (in pixels,
///        default 240). Safe to call more than once.
void register_world_preview_element();

/// @brief Draws a `WorldPreview`: the whole map of a world, as the World panel
///        shows it, but only to look at. @p s must be a `genie::context`.
void render_world_preview(
    bdg::wish::imgui_renderer& r, const bdg::wish::ui_element& node, const bdg::wish::context& s);

/**
 * @brief Draws the previews of the other scenes of the edited world at their
 *        place around @p sc, for a Scene view.
 *        Nothing if @p sc is not in the world, or the view looks at the
 *        world's map edge on.
 * @param view    The Scene view, in screen pixels.
 * @param behind  True before the scene is drawn: only the scenes that overlap
 *                @p sc's bounds. False after it: only the others.
 * @param s       Must be a `genie::context`.
 */
void render_world_neighbours(bdg::wish::imgui_renderer& r, const bdg::wish::context& s, const scene& sc,
    const view_2d& view, bool behind, ImDrawList* dl);

/// @brief Draws the bounds @p sc has in the edited world, and the bounds and
///        names of the world's other scenes, over a Scene view. Same terms as
///        `render_world_neighbours()`.
void render_world_bounds(const bdg::wish::context& s, const scene& sc, const view_2d& view, ImDrawList* dl);

} // namespace bdg::genie
