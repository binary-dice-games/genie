// MIT License © 2026 Binary Dice Games
/**
 * @file genie_ui_renderer.hpp
 * @brief render_viewport -- ImGui render function for the Viewport wish
 *        element, implementing the query/draw/post-process/composite
 *        pipeline in spec/07_rendering/DESIGN.md's "Forward pipeline" section.
 */
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#ifdef WISH_IMGUI_ENABLED

#include "src/math/view_2d.hpp"

#include <context/context.hpp>
#include <imgui/imgui_renderer.hpp>
#include <ui/ui_element.hpp>

namespace bdg::genie {

class atlas_asset;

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
 * `sdl3_gl_renderer`'s `render_server_frame()`
 * override calls this once per session, since `wish::renderer::
 * render_server_frame()` is itself already called exactly once per frame,
 * before any session's UI tree is rendered (see `wish::server::
 * render_loop()`). `render_viewport()`/`render_viewport_deferred()`
 * (below) only ever draw whatever state this
 * call left the scene in -- they never advance simulation themselves, so a
 * scene shown by zero, one, or several `Viewport`s in the same frame is
 * simulated exactly once either way.
 *
 * @param r  The active renderer (video textures are created through it).
 * @param s  Must actually be a `genie::context`, same requirement
 *           `render_viewport()` documents below.
 */
void update_session(bdg::wish::imgui_renderer& r, const bdg::wish::context& s);

/**
 * @brief Renders a `Viewport` node through genie's single pipeline,
 * `render_viewport_deferred()` (spec/28_unified_deferred_rendering/DESIGN.md).
 * A legacy `"render_mode"` field on @p node is ignored.
 *
 * Matches `bdg::wish::render_fn`'s uniform signature, so it is passed as an
 * `extra_render_fns` entry (`{"Viewport"_key.id, render_viewport}`) at
 * renderer construction time (spec/06_viewport/DESIGN.md's "Render dispatch"
 * section) -- never registered anywhere.
 *
 * A no-op that reserves the declared width/height via a `Dummy` item (same
 * convention as `wish::render_image`) if `"width"`/`"height"` are
 * non-positive, the node's `"scene"` field is empty or doesn't name a
 * scene currently loaded in `genie::context::scene_manager`, or the
 * renderer doesn't implement `deferred_capable_renderer`.
 *
 * After the lit composite, `TextComponent`s, the grid/wireframe/nav
 * overlays, editor icons, the selection outline and the transform gizmo are
 * drawn onto the window draw list. `viewport_debug_view::color_buffer`/
 * `normal_buffer` composite a raw G-buffer target instead of the lit result.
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
 *        the current ImGui window (fill mode). A Viewport filling
 *        both axes with a `"reference_size"` takes the largest area of that
 *        ratio, centred on black. Also publishes the result as
 *        `"__view_width"`/`"__view_height"` on @p node for server-side
 *        consumers (e.g. the editor's Frame Selected). Must be called inside
 *        an ImGui frame, from the render thread.
 */
std::pair<int32_t, int32_t> resolve_viewport_size(const bdg::wish::ui_element& node);

/**
 * @brief The deferred path (spec/07_rendering/DESIGN.md's "Deferred pipeline"
 * section): a geometry pass writes albedo/normal G-buffers in draw order
 * (spec/28_unified_deferred_rendering: no depth buffer), then a
 * lighting pass combines them using the scene's `light_component`s, and the lit
 * result is composited into the `Viewport`'s position in the UI.
 *
 * A no-op (on top of `render_viewport()`'s own checks) if the active
 * renderer doesn't implement `deferred_capable_renderer` (genie's own
 * backends are `sdl3_gpu_renderer` and `sdl3_gl_renderer`): the reserved
 * space stays blank.
 */
void render_viewport_deferred(
    bdg::wish::imgui_renderer& r, const bdg::wish::ui_element& node, const bdg::wish::context& s);

/// @brief What an offscreen render uses instead of the clock, the mouse and
///        the frame counter, so that it can be repeated exactly
///        (spec/63_shader_thumbnails/DESIGN.md section 5.1).
struct offscreen_inputs {
  double time = 0.0;  ///< Seconds; the delta is taken from the state's last render.
  uint64_t frame = 0; ///< The frame number (and seed) shaders see.
  std::array<float, 4> pointer{0, 0, 0, 0}; ///< uv x, uv y, buttons, inside.
};

/// @brief What happened in an offscreen render.
struct offscreen_report {
  int effects_run = 0;      ///< Post effects that ran.
  int effects_failed = 0;   ///< Post effects passed through: they failed to compile.
  int shader_draws = 0;     ///< Sprite cells drawn by their own shader.
  int shader_fallbacks = 0; ///< Sprite cells whose shader failed or has no form for this backend.
  std::string error;        ///< The last failure's message, if any.
  ImTextureID texture{};    ///< The image in `offscreen_view::output_id`.
};

/// @brief How `render_scene_offscreen()` frames the scene.
struct offscreen_view {
  /// Use the scene's highest-priority enabled `CameraComponent` (as the game
  /// view does); falls back to @ref center / @ref zoom if the scene has none.
  bool use_scene_camera = false;
  float center_x = 0.0f; ///< World-space camera center.
  float center_y = 0.0f;
  float zoom = 1.0f;
  /// Look from the side: the centre's y is minus a height.
  bool side = false;
  /// `side`: the depth row (ground y) looked at; lights are taken there.
  float depth_row = 0.0f;
  /// Which way to look, unless through the scene's camera; a diagonal is an
  /// isometric view.
  view_heading heading = view_heading::north;
  /// Leave out screen-space layers (HUDs), which belong to no place.
  bool skip_screen_space = false;
  /// Fixed inputs for post effects and sprite shader `Time` parameters.
  std::optional<offscreen_inputs> fixed_inputs;
  /// False: nothing is read back, `rgba` stays empty.
  bool readback = true;
  /// Non-zero: the image is copied into this persistent target
  /// (`copy_to_target()`), which the caller releases.
  uint64_t output_id = 0;
  /// Key of the post-processing state (history, feedback); 0: from the
  /// scene's name and the size. See `reset_post_state()`.
  uint64_t state_key = 0;
  /// Pass slot of the shared targets; one view of the same size per slot and
  /// frame.
  int slot = 0;
  /// Filled in when set.
  offscreen_report* report = nullptr;
};

/**
 * @brief Renders the loaded scene named @p scene_name into an offscreen
 *        @p size x @p size target through the normal deferred pipeline
 *        (geometry + lighting passes, no overlays/gizmos) and reads it back.
 *
 * Nothing is drawn to the window and no `Viewport` widget is involved. Must be
 * called on the render thread inside a frame (between `begin_frame()` and
 * `end_frame()`, e.g. from `update_session()`), with the session lock held.
 * A scene with no lights is lit by a white ambient light so unlit content
 * shows. Assets still decoding render as if absent: callers wait until
 * `asset_manager::loading_count()` is 0 and render again.
 *
 * @param[out] rgba  `size * size * 4` bytes, top row first, transparent where
 *                   nothing was drawn.
 * @return `false` if the renderer is not a `deferred_capable_renderer`, the
 *         scene is not loaded, or the readback (if wanted) failed.
 */
bool render_scene_offscreen(bdg::wish::imgui_renderer& r, const bdg::wish::context& s,
    const std::string& scene_name, int size, const offscreen_view& view, std::vector<uint8_t>& rgba);

/// @overload Of @p width x @p height pixels.
bool render_scene_offscreen(bdg::wish::imgui_renderer& r, const bdg::wish::context& s,
    const std::string& scene_name, int width, int height, const offscreen_view& view, std::vector<uint8_t>& rgba);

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
 * A double-click adds a key and Alt+click removes one; a key's time cannot be
 * dragged. Beside the plot are its value range and its time range, and for
 * four channels the letters of the lines and the colours they give. The
 * tooltip has the curve's values at the mouse.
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

/**
 * @brief The GPU texture of page @p page_index of @p atlas's albedo
 *        (loaded and cached on the atlas on first use), for editor widgets
 *        that draw atlas images. 0 if the page cannot be loaded.
 * @param atlas_relative_path  The atlas's resource-relative path.
 */
ImTextureID atlas_albedo_page_texture(bdg::wish::imgui_renderer& r, atlas_asset& atlas,
    const std::string& atlas_relative_path, int32_t page_index, const bdg::wish::context& s);

/**
 * @brief Draws a `TileStampPicker` (the Tiles panel): the tile brush's stamp,
 *        laid out as in its tileset. Dragging over it sets the part of the
 *        stamp the brush paints (`tile_brush::region`). Draws nothing unless
 *        the brush is a stamp of the selected tilemap's tileset.
 */
void render_tile_stamp_picker(
    bdg::wish::imgui_renderer& r, const bdg::wish::ui_element& node, const bdg::wish::context& s);

/// @brief Draws a `BlockPalette` (the Tiles panel in Blocks mode): every block
///        shape in the brush's color, and the selected map's color swatches. A
///        click chooses; a right click on a swatch edits it (undoable).
void render_block_palette(bdg::wish::imgui_renderer& r, const bdg::wish::ui_element& node, const bdg::wish::context& s);

/// @brief Draws a `BlockGuide` (the Tiles panel): the reference tile of the
///        block slot last under the pointer, over the brush's tile.
void render_block_guide(bdg::wish::imgui_renderer& r, const bdg::wish::ui_element& node, const bdg::wish::context& s);

} // namespace bdg::genie

#endif // WISH_IMGUI_ENABLED
