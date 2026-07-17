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
 * Mirrors `wish::registry::register_all()`. Called once from `genie::server`
 * construction, before delegating to `wish::server::start()`. Safe to call
 * more than once: each individual `register_*()` it delegates to is itself
 * idempotent (`bison::dynamic::addClass` returns `false`, not an exception,
 * on a duplicate registration).
 *
 * Currently only registers the Step 4/5 asset classes; scene graph classes
 * (Step 6) and `Viewport` (Step 9) are added here as those steps land.
 */
void register_engine_classes();

} // namespace bdg::genie
