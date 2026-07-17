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
 * @brief Renders a `Viewport` node: queries its scene's visible layers'
 * mesh cells, draws them as textured quads into an offscreen render target,
 * applies the `"gamma"` post-process, then composites the result into the
 * `Viewport`'s position in the UI (DESIGN.md §7.3-7.5).
 *
 * Matches `bdg::wish::render_fn`'s uniform signature, so it is passed as an
 * `extra_render_fns` entry (`{"Viewport"_key.id, render_viewport}`) at
 * renderer construction time (DESIGN.md §6) -- never registered anywhere.
 *
 * A no-op that reserves the declared width/height via a `Dummy` item (same
 * convention as `wish::render_image`) if: `"width"`/`"height"` are
 * non-positive, the node's `"scene"` field is empty or doesn't name a scene
 * currently loaded in `genie::context::scene_manager`, or the renderer
 * doesn't support offscreen render targets (`begin_render_target()` returns
 * a null handle -- the base headless `imgui_renderer`/`web_renderer`,
 * DESIGN.md §7.1).
 *
 * @param s  Must actually be a `genie::context` (the session established by
 *           `genie::server`/`genie::standalone`) -- statically downcast
 *           internally to reach `scene_manager`/`asset_manager`/
 *           `event_manager`. A plain `wish::context` (no genie services
 *           attached) is undefined behavior here, same as any other
 *           genie-specific render function would require.
 */
void render_viewport(bdg::wish::imgui_renderer& r, const bdg::wish::ui_element& node, const bdg::wish::context& s);

} // namespace bdg::genie

#endif // WISH_IMGUI_ENABLED
