// MIT License © 2026 Binary Dice Games
/**
 * @file genie_ui_renderer.hpp
 * @brief render_viewport -- ImGui render function for the Viewport wish
 *        element, implementing the query/draw/post-process/composite
 *        pipeline in spec/07_rendering/DESIGN.md's "Forward pipeline" section.
 */
#pragma once

#include <cstdint>
#include <utility>

#ifdef WISH_IMGUI_ENABLED

#include <context/context.hpp>
#include <imgui/imgui_renderer.hpp>
#include <ui/ui_element.hpp>

namespace bdg::genie {

/**
 * @brief Ticks every session-scoped manager exactly once for this frame:
 * `input_manager`/`coroutine_manager` once each (session-global, no scene),
 * then `animation_manager`/`particle_manager`/`video_manager`/
 * `physics_manager`/`nav_manager`/`audio_manager` once each for every scene
 * currently loaded in `genie::context::scene_manager` -- regardless of how
 * many (if any) `Viewport` widgets currently display each scene.
 *
 * Must be called exactly once per frame, before any `Viewport` in the
 * session's UI tree renders -- each of `sdl3_gpu_renderer`/
 * `sdl3_gl_renderer`/`web_deferred_renderer`'s `render_server_frame()`
 * override calls this once per session, since `wish::renderer::
 * render_server_frame()` is itself already called exactly once per frame,
 * before any session's UI tree is rendered (see `wish::server::
 * render_loop()`). `render_viewport()`/`render_viewport_forward()`/
 * `render_viewport_deferred()` (below) only ever draw whatever state this
 * call left the scene in -- they never advance simulation themselves, so a
 * scene shown by zero, one, or several `Viewport`s in the same frame is
 * simulated exactly once either way.
 *
 * @param r  The active renderer -- forwarded to `input_manager` for
 *           `web_input_source`-capable backends (`web_deferred_renderer`)
 *           to bridge browser-reported touch/motion samples in before
 *           `input_manager::tick()` resolves this frame's actions.
 * @param s  Must actually be a `genie::context`, same requirement
 *           `render_viewport()` documents below.
 */
void update_session(bdg::wish::imgui_renderer& r, const bdg::wish::context& s);

/**
 * @brief Renders a `Viewport` node, dispatching on its `"render_mode"` field
 * to `render_viewport_forward()` (default) or `render_viewport_deferred()`
 * (spec/06_viewport/DESIGN.md's "Render dispatch" section).
 *
 * Matches `bdg::wish::render_fn`'s uniform signature, so it is passed as an
 * `extra_render_fns` entry (`{"Viewport"_key.id, render_viewport}`) at
 * renderer construction time (spec/06_viewport/DESIGN.md's "Render dispatch"
 * section) -- never registered anywhere.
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
 * choice, not an implementation detail: spec/01_core_architecture/DESIGN.md's
 * "Render-mode parity policy" section requires every renderable scene-graph
 * capability to work under every `"render_mode"`, and a single shared
 * implementation is how that's enforced here rather than by remembering to
 * duplicate logic in both functions.
 * `render_grid_overlay()`/`render_wireframe_overlay()` (also
 * `genie_ui_renderer.cpp`, driven by
 * `editor_manager::show_grid()`/`current_debug_view()`,
 * `spec/09_editor/DESIGN.md`) follow the exact same shared-overlay shape.
 * `render_viewport_deferred()` additionally composites a raw G-buffer channel
 * instead of the lit result for
 * `viewport_debug_view::color_buffer`/`normal_buffer`/`depth_buffer` --
 * meaningless under `render_viewport_forward()` (no G-buffer exists there), so
 * those three degrade to the ordinary composite there, same as `"render_mode":
 * "Deferred"` itself degrading for a non-deferred-capable renderer.
 *
 * @param s  Must actually be a `genie::context` (the session established by
 *           `genie::server`) -- statically downcast
 *           internally to reach `scene_manager`/`asset_manager`/
 *           `event_manager`. A plain `wish::context` (no genie services
 *           attached) is undefined behavior here, same as any other
 *           genie-specific render function would require.
 */
void render_viewport(bdg::wish::imgui_renderer& r, const bdg::wish::ui_element& node, const bdg::wish::context& s);

/**
 * @brief A `Viewport`'s on-screen size this frame: its `"width"`/`"height"`
 *        fields, where a negative axis fills the remaining content region of
 *        the current ImGui window (fill mode). Also publishes the result as
 *        `"__view_width"`/`"__view_height"` on @p node for server-side
 *        consumers (e.g. the editor's Frame Selected). Must be called inside
 *        an ImGui frame, from the render thread.
 */
std::pair<int32_t, int32_t> resolve_viewport_size(const bdg::wish::ui_element& node);

/**
 * @brief The classic forward path (spec/07_rendering/DESIGN.md's "Forward
 * pipeline" section): queries the scene's visible layers' mesh cells, draws
 * them as alpha-blended textured quads into an offscreen render target obtained
 * from `imgui_renderer::begin_render_target()`, applies the `"gamma"`
 * post-process, then composites the result into the `Viewport`'s position in
 * the UI.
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
 * @brief The deferred path (spec/07_rendering/DESIGN.md's "Deferred pipeline"
 * section): a geometry pass writes albedo/normal/depth G-buffers (real
 * per-pixel depth = the drawn object's `pose_component::"depth"` plus a
 * per-pixel offset sampled from the material's `"depth_texture"`, so
 * overlapping quads interleave correctly via a real depth test), then a
 * lighting pass combines them using the scene's `light_component`s, and the lit
 * result is composited into the `Viewport`'s position in the UI exactly like
 * the forward path's single offscreen texture.
 *
 * A no-op (on top of `render_viewport()`'s own checks) if the active
 * renderer doesn't implement `deferred_capable_renderer` -- i.e. every
 * renderer except `sdl3_gpu_renderer` for now (spec/07_rendering/DESIGN.md's
 * "Deferred pipeline" section). Do not silently fall back to
 * `render_viewport_forward()`: a visibly blank reserved space is less confusing
 * during debugging than a silently different visual pipeline than what the
 * scene author configured.
 *
 * Exposed directly (not just through `render_viewport()`'s dispatch) so
 * tests can exercise it without depending on a `Viewport` node's
 * `"render_mode"` field.
 */
void render_viewport_deferred(
    bdg::wish::imgui_renderer& r, const bdg::wish::ui_element& node, const bdg::wish::context& s);

/**
 * @brief Renders a `CurveEditor` node (milestone (g),
 * `spec/19_particles/DESIGN.md`): a drag-editable keyframe plot for a
 * `ParticleCurve`-tagged bison field (currently
 * `particle_emitter_component::"frame_curve"`/`"tint_curve"`), stamped by the
 * Inspector (`src/editor/inspector_window.cpp`).
 *
 * Mirrors the transform gizmo's (`genie_ui_renderer.cpp`) live-drag-then-
 * commit-once shape: while a keyframe node is being dragged, its new value
 * is written directly into this node's own `"keyframes"` field for
 * immediate visual feedback (no undo entry); on mouse release, the change
 * commits exactly once via `editor_command::set_field_command`, resolving
 * the target object through `editor_manager::current_selection()` captured
 * at drag-begin (see `curve_drag_state`, `genie_ui_renderer.cpp`) --
 * `"target_component_class"`/`"target_field"` (the widget's own fields)
 * supply the rest of the commit address.
 *
 * v1 scope: only an existing keyframe's *value* is drag-editable; its time
 * stays fixed as authored, and keyframes can't be added/removed through
 * this widget yet (`spec/19_particles/DESIGN.md` flags both as future work).
 *
 * Matches `bdg::wish::render_fn`'s uniform signature, passed as an
 * `extra_render_fns` entry (`{"CurveEditor"_key.id, render_curve_editor}`)
 * at renderer construction time, alongside `render_viewport`'s own entry.
 *
 * @param s  Must actually be a `genie::context` -- statically downcast
 *           internally to reach `editor_manager`, same requirement
 *           `render_viewport()` documents.
 */
void render_curve_editor(bdg::wish::imgui_renderer& r, const bdg::wish::ui_element& node, const bdg::wish::context& s);

} // namespace bdg::genie

#endif // WISH_IMGUI_ENABLED
