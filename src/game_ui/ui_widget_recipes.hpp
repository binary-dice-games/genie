// MIT License © 2026 Binary Dice Games
/**
 * @file ui_widget_recipes.hpp
 * @brief Built-in game UI widgets as ready-made object subtrees
 *        (spec/44_game_ui/DESIGN.md section 6.14).
 *
 * Each recipe builds a plain, unlinked object hierarchy (a root with
 * `UiRectComponent`, its widget component and the child parts the widget's
 * path fields name) drawn with untextured, tinted meshes, so it works in
 * any project without art. The editor's Create > UI submenu inserts them;
 * a game restyles the result (images, nine-slice borders, fonts) and saves
 * it as its own prefab to reuse it.
 */
#pragma once

#include "src/scene/object.hpp"

#include <memory>
#include <string>
#include <vector>

namespace bdg::genie {

/// @brief The built-in widget names, in menu order ("Panel", "Text",
///        "Button", ..., "Modal Dialog").
const std::vector<std::string>& ui_widget_recipe_names();

/**
 * @brief Build the widget @p name (one of ui_widget_recipe_names()).
 *
 * Every object of the subtree has a fresh id, a `PoseComponent` and a
 * `UiRectComponent`; children are ordered by `"sibling_order"`. Parent
 * back-pointers are linked.
 * @return The subtree's root, or null for an unknown name.
 */
std::shared_ptr<object> build_ui_widget(const std::string& name);

/// @brief A screen-space canvas root (`UiCanvasComponent` with the default
///        1280x720 reference resolution) named "Canvas".
std::shared_ptr<object> build_ui_canvas();

} // namespace bdg::genie
