// MIT License © 2026 Binary Dice Games
/**
 * @file atlas_coverage_map.hpp
 * @brief The `AtlasCoverageMap` UI element: an atlas's pages drawn to scale,
 *        with sprites, padding and unused space told apart
 *        (spec/38_performance_panel/DESIGN.md section 9).
 */
#pragma once

#include <context/context.hpp>
#include <imgui/imgui_renderer.hpp>
#include <ui/ui_element.hpp>

namespace bdg::genie {

/// @brief Register the "AtlasCoverageMap" element in the "wish" bison
///        namespace. Field: `"image"` (`"<atlas>#<image>"`): the atlas shown
///        and the image outlined in it. Safe to call more than once.
void register_atlas_coverage_map_element();

/**
 * @brief Draws an `AtlasCoverageMap`: a stacked bar of sprite, padding and
 *        unused pixels, then every albedo page fitted to the width. Unused
 *        space is hatched magenta, padding amber, sprites show their pixels.
 *        Hovering a sprite names it; clicking selects it.
 * @param s  Must be a `genie::context`.
 */
void render_atlas_coverage_map(bdg::wish::imgui_renderer& r, const bdg::wish::ui_element& node,
    const bdg::wish::context& s);

} // namespace bdg::genie
