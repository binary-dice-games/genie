// MIT License © 2026 Binary Dice Games
/**
 * @file genie_registry.hpp
 * @brief Registers every genie-defined bison class.
 */
#pragma once

namespace bdg::genie {

/**
 * @brief Register every genie class (assets, scene graph, ...) in the
 *        `"genie"` bison namespace, plus `Viewport` in `"wish"`.
 *
 * Mirrors `wish::registry::register_all()`. Called from
 * `genie::server::start()`/`genie::standalone::start()` before they delegate
 * to their wish base class, and by a client that authors scenes locally.
 * Safe to call
 * more than once: each individual `register_*()` it delegates to is itself
 * idempotent (`bison::dynamic::addClass` returns `false`, not an exception,
 * on a duplicate registration).
 *
 * Currently registers the Step 4/5 asset classes, the Step 6 scene graph
 * classes, the Step 8 `scene_manager`, the Step 13 `event_manager`, and the
 * Step 9 `Viewport` UI element.
 */
void register_engine_classes();

} // namespace bdg::genie
