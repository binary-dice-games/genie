// MIT License © 2026 Binary Dice Games
/**
 * @file viewport.hpp
 * @brief Registers "Viewport" as a wish UI element -- a scene-rendering
 *        widget with parent "Element" in the "wish" bison namespace.
 */
#pragma once

namespace bdg::genie {

/**
 * @brief Register `Viewport` as `"Viewport"` in the `"wish"` bison namespace,
 *        with parent `"Element"_key`.
 *
 * `Viewport` is a `wish`-namespace class -- not a `"genie"`-namespace one --
 * because bison's class registry is strictly single-namespace: a class
 * registered with a parent from a different namespace silently fails to
 * inherit that parent's fields/methods (see spec/06_viewport/DESIGN.md's
 * "Namespace" section). Registering in `"wish"` with parent `"Element"_key`
 * lets `Viewport` inherit `visible`/`children`/`order`/`font_path`/`font_size`
 * exactly like every built-in wish widget, and be instantiated as the same
 * `bdg::wish::ui_element` C++ type they all share.
 *
 * Fields (beyond those inherited from `Element`):
 *  - `"scene"` (`std::string`) -- name of the scene to render, looked up via
 *    `genie::context::scene_manager`.
 *  - `"camera_position"` (`vec2`, a single vector field -- see
 *    `spec/02_math/DESIGN.md`, default `{0, 0}`) -- world-space camera center.
 *  - `"camera_zoom"` (`float`, default `1.0`).
 *  - `"width"`/`"height"` (`int32_t`) -- viewport size in pixels, same
 *    convention as `Image`.
 *  - `"gamma"` (`float`, default `1.0`) -- post-process knob applied by
 *    `render_viewport()` (Step 12).
 *  - `"render_mode"` (`key_t`, default `"Deferred"_key`) -- `"Deferred"_key`
 *    (G-buffer + lighting pass; requires a renderer implementing
 *    `genie::deferred_capable_renderer`, see spec/07_rendering/DESIGN.md's
 *    "Deferred pipeline" section) or `"Forward"_key` (classic textured-quad
 *    draw list). A `"Deferred"` viewport rendered by a renderer that doesn't
 *    implement that interface is a safe no-op (reserves layout space, draws
 *    nothing), the same contract `render_viewport()` already has for a headless
 *    renderer.
 *
 * Must be called after `wish::registry::register_all()` so `"Element"_key`
 * already exists -- `register_engine_classes()` (`genie_registry.cpp`) calls
 * `wish::registry::register_all()` itself before `register_viewport()` for
 * exactly this reason. Safe to call more than once (see `register_asset()`).
 */
void register_viewport();

} // namespace bdg::genie
