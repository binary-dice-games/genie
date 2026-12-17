// MIT License © 2026 Binary Dice Games
/**
 * @file tileset_editor.hpp
 * @brief The `TilesetEditor` UI element: the Inspector's editor of a selected
 *        tileset asset (spec/51_tileset_editor/DESIGN.md). It lists the
 *        tileset's terrains, transitions, loose tiles and stamps as
 *        thumbnails and paints tile properties (collision, occluder,
 *        navigation cost, weight, custom ones) onto them with the mouse.
 */
#pragma once

#include <context/context.hpp>
#include <imgui/imgui_renderer.hpp>
#include <ui/ui_element.hpp>

namespace bdg::genie {

/// @brief Register the "TilesetEditor" element in the "wish" bison
///        namespace. Field: `"tileset"`, the tileset's resource-relative path.
///        Safe to call more than once.
void register_tileset_editor_element();

/**
 * @brief Draws and drives a `TilesetEditor`: a brush (a property and its
 *        value, on tiles or whole groups), a filter and overlay choice, the
 *        tiles as thumbnails with their collision, occluder, cost and weight
 *        drawn on them, and the selected tile's resolved properties. Left
 *        mouse paints, right mouse clears the override so the value is
 *        inherited again; one stroke is one undo step. Edits go to the
 *        tileset's `.meta` (`make_tileset_meta_command()`) and show at once;
 *        they reach the baked tileset at the next rebuild.
 * @param s  Must be a `genie::context`.
 */
void render_tileset_editor(
    bdg::wish::imgui_renderer& r, const bdg::wish::ui_element& node, const bdg::wish::context& s);

} // namespace bdg::genie
