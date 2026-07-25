// MIT License © 2026 Binary Dice Games
/**
 * @file genie_ui_renderer.hpp
 * @brief render_viewport -- ImGui render function for the Viewport wish
 *        element, implementing DESIGN.md §7.3-7.5's query/draw/post-process/
 *        composite pipeline.
 */
#pragma once

#ifdef WISH_IMGUI_ENABLED

#include <context/context.hpp>
#include <imgui/imgui_renderer.hpp>
#include <ui/ui_element.hpp>

namespace bdg::genie {

/**
 * @brief Renders a `Viewport` node, dispatching on its `"render_mode"` field
 * to `render_viewport_forward()` (default) or `render_viewport_deferred()`
 * (DESIGN.md §12).
 *
 * Matches `bdg::wish::render_fn`'s uniform signature, so it is passed as an
 * `extra_render_fns` entry (`{"Viewport"_key.id, render_viewport}`) at
 * renderer construction time (DESIGN.md §6) -- never registered anywhere.
 *
 * A no-op that reserves the declared width/height via a `Dummy` item (same
 * convention as `wish::render_image`) if `"width"`/`"height"` are
 * non-positive, or the node's `"scene"` field is empty or doesn't name a
 * scene currently loaded in `genie::context::scene_manager`. The forward/
 * deferred functions each apply their own further no-op contract on top of
 * this shared check (see their own doc comments).
 *
 * Both `render_viewport_forward()` and `render_viewport_deferred()` draw
 * any `TextComponent`s in the scene via the same shared, mode-agnostic text
 * overlay pass (`render_text_overlay()`, `genie_ui_renderer.cpp`), called
 * right after each one's own composite. This is a deliberate structural
 * choice, not an implementation detail: DESIGN.md §1's render-mode parity
 * policy requires every renderable scene-graph capability to work under
 * every `"render_mode"`, and a single shared implementation is how that's
 * enforced here rather than by remembering to duplicate logic in both
 * functions. `render_grid_overlay()`/`render_wireframe_overlay()` (also
 * `genie_ui_renderer.cpp`, driven by `editor_manager::show_grid()`/
 * `current_debug_view()`, `src/editor/DESIGN.md`) follow the exact same
 * shared-overlay shape. `render_viewport_deferred()` additionally composites
 * a raw G-buffer channel instead of the lit result for
 * `viewport_debug_view::color_buffer`/`normal_buffer`/`depth_buffer` --
 * meaningless under `render_viewport_forward()` (no G-buffer exists there),
 * so those three degrade to the ordinary composite there, same as
 * `"render_mode": "Deferred"` itself degrading for a non-deferred-capable
 * renderer.
 *
 * @param s  Must actually be a `genie::context` (the session established by
 *           `genie::server`/`genie::standalone`) -- statically downcast
 *           internally to reach `scene_manager`/`asset_manager`/
 *           `event_manager`. A plain `wish::context` (no genie services
 *           attached) is undefined behavior here, same as any other
 *           genie-specific render function would require.
 */
void render_viewport(bdg::wish::imgui_renderer& r, const bdg::wish::ui_element& node, const bdg::wish::context& s);

/**
 * @brief The classic forward path (DESIGN.md §7.3-7.5): queries the
 * scene's visible layers' mesh cells, draws them as alpha-blended textured
 * quads into an offscreen render target obtained from
 * `imgui_renderer::begin_render_target()`, applies the `"gamma"`
 * post-process, then composites the result into the `Viewport`'s position
 * in the UI.
 *
 * A no-op (on top of `render_viewport()`'s own checks) if the renderer
 * doesn't support offscreen render targets (`begin_render_target()` returns
 * a null handle -- the base headless `imgui_renderer`/`web_renderer`).
 *
 * Exposed directly (not just through `render_viewport()`'s dispatch) so
 * tests can exercise it without depending on a `Viewport` node's
 * `"render_mode"` field.
 */
void render_viewport_forward(
    bdg::wish::imgui_renderer& r, const bdg::wish::ui_element& node, const bdg::wish::context& s);

/**
 * @brief The deferred path (DESIGN.md §12): a geometry pass writes albedo/
 * normal/depth G-buffers (real per-pixel depth = the drawn object's
 * `pose_component::"depth"` plus a per-pixel offset sampled from the
 * material's `"depth_texture"`, so overlapping quads interleave correctly
 * via a real depth test), then a lighting pass combines them using the
 * scene's `light_component`s, and the lit result is composited into the
 * `Viewport`'s position in the UI exactly like the forward path's single
 * offscreen texture.
 *
 * A no-op (on top of `render_viewport()`'s own checks) if the active
 * renderer doesn't implement `deferred_capable_renderer` -- i.e. every
 * renderer except `sdl3_gpu_renderer` for now (DESIGN.md §12). Do not
 * silently fall back to `render_viewport_forward()`: a visibly blank
 * reserved space is less confusing during debugging than a silently
 * different visual pipeline than what the scene author configured.
 *
 * Exposed directly (not just through `render_viewport()`'s dispatch) so
 * tests can exercise it without depending on a `Viewport` node's
 * `"render_mode"` field.
 */
void render_viewport_deferred(
    bdg::wish::imgui_renderer& r, const bdg::wish::ui_element& node, const bdg::wish::context& s);

} // namespace bdg::genie

#endif // WISH_IMGUI_ENABLED
