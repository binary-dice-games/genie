// MIT License © 2026 Binary Dice Games
/**
 * @file viewport_common.hpp
 * @brief What the Viewport files share: texture resolution, view helpers, the
 *        game camera, picking and UI input.
 */
#pragma once

#include "src/imgui/genie_ui_renderer.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/assets/texture_asset.hpp"
#include "src/math/slice_cut.hpp"
#include "src/math/view_2d.hpp"
#include "src/render/deferred_renderer.hpp"
#include "src/scene/camera_component.hpp"
#include "src/scene/component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/shown_image.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/server/genie_context.hpp"
#include "src/video/video_manager.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/imgui/asset_preview.hpp"
#endif

#include <imgui.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace bdg::genie {
class cull_volume_set;
} // namespace bdg::genie

namespace bdg::genie::viewport {

using namespace bdg::bison;
namespace wish = bdg::wish;

/// What render_scene_offscreen() asks of its render_viewport_deferred() call.
struct offscreen_capture {
  std::vector<uint8_t>* rgba = nullptr;
  bool done = false;
  bool side = false;              ///< `offscreen_view::side`.
  bool skip_screen_space = false; ///< `offscreen_view::skip_screen_space`.
  view_heading heading = view_heading::north; ///< `offscreen_view::heading`.
  const offscreen_view* view = nullptr;
};

/// Kept in the renderer (`deferred_capable_renderer::state()`): the capture
/// of the offscreen render in progress, else null.
struct offscreen_slot {
  offscreen_capture* capture = nullptr;
};

/// Kept in the renderer: the object each Viewport node's pointer is over.
struct pointer_hover {
  std::unordered_map<const wish::ui_element*, std::uint32_t> by_view;
};

const std::vector<std::string>& image_extensions();

/// @brief Resolves and GPU-uploads @p tex's texture if it isn't already
///        cached on the instance, mirroring `wish::render_image()`'s use of
///        `imgui_renderer::get_or_load_texture()` -- see `texture_asset.hpp`'s
///        doc comment on this being the same shared-cache convention.
ImTextureID resolve_texture(wish::imgui_renderer& r, texture_asset& tex, const wish::context& s);

/// @brief Resolves and GPU-uploads one atlas page's texture if it isn't
///        already cached on @p atlas, mirroring `resolve_texture()`'s exact
///        shape -- keyed by (channel, page) instead of a single
///        `texture_asset::"path"`, and deriving the page's resource-relative
///        path purely by naming convention (`atlas_page_relative_path()`)
///        from @p atlas_relative_path rather than any per-instance state.
ImTextureID resolve_atlas_page_texture(wish::imgui_renderer& r, atlas_asset& atlas,
    const std::string& atlas_relative_path, atlas_channel channel, int32_t page_index, const wish::context& s);

/// @brief A mesh's fully resolved atlas image: the GPU handle for each
///        present channel's page (0 if that channel is unused anywhere in
///        the atlas -- callers substitute the shared flat-normal
///        placeholder) plus the normalized UV sub-rect every channel
///        shares.
struct resolved_surface_image {
  ImTextureID albedo = ImTextureID{};
  ImTextureID normal = ImTextureID{};
  rect uv{};
};

/// @brief Resolves image @p entry of @p atlas to its pages' textures: the
///        albedo page and, when the atlas has one, the normal page
///        (spec/42_sprite_surface/DESIGN.md section 4). Sprites and particles
///        are lit alike (spec/28_unified_deferred_rendering section 3.6).
/// @return `std::nullopt` if the albedo page fails to load.
std::optional<resolved_surface_image> resolve_atlas_image(wish::imgui_renderer& r, atlas_asset& atlas,
    const std::string& atlas_path, const atlas_image_entry& entry, const wish::context& s);

/// @brief Resolves @p object_id's currently-decoded video frame
///        (`video_manager::current_frame()`) into up to two live GPU
///        textures (albedo always; normal only when the track's
///        `"channel_layout"` is `"Grid2x2"_key`, spec/16_video/DESIGN.md's
///        "Packed-channel compositing" section) via
///        `resolve_video_channel_texture()` -- mirrors
///        `resolve_atlas_image()`'s shape, but the "atlas page" this
///        pulls from is runtime-decoded rather than baked; a video can
///        supply its own normal channel. Takes precedence over the mesh's
///        image (and an animated sprite's frame) when present (spec/16_video/DESIGN.md's
///        "`video_asset` + `video_component`" section) -- an object with more
///        than one image-producing component is unusual but not rejected; the
///        video always wins.
/// @return `std::nullopt` if @p gpu is null (the active renderer backend
///         doesn't implement `deferred_capable_renderer` -- video only
///         renders on genie's own `sdl3_gpu`/`sdl3_gl` backends), `video_manager` has no decoded
///         frame yet for @p object_id, or the albedo texture handle hasn't
///         resolved to a real `ImTextureID` yet this frame (the same
///         "not ready, skip" contract `resolve_texture()`/`resolve_font()`
///         use).
std::optional<resolved_surface_image> resolve_video_image(
    deferred_capable_renderer* gpu, video_manager& video_mgr, key_t object_id);

/// @brief Adds one `{emitter, kEmitterCell}` cell per particle emitter of
///        @p lyr to @p cells, so `sort_cells()` places each emitter's
///        particles right after its object's own cells
///        (spec/27_sprite_sorting/DESIGN.md section 6.4).
void add_emitter_cells(layer& lyr, const particle_manager& particles, const view_2d& view,
    std::vector<mesh_cell_ref>& cells);

const std::vector<std::string>& font_extensions();

/// @brief Adds one `{object, kTextCell}` cell per `TextComponent` of @p lyr
///        whose box intersects @p visible, so its glyphs are drawn at the
///        object's sort position, after its own mesh cells
///        (spec/34_post_processing/DESIGN.md section 3.8).
void add_text_cells(layer& lyr, const view_2d& view, const rect& visible, std::vector<mesh_cell_ref>& cells);

/// @brief Whether the side face from @p a to @p b (view space) shows its
///        front to @p view: its quad runs clockwise on screen. Seen edge on,
///        only perspective gives it a width.
bool face_in_sight(const view_2d& view, vec2 a, vec2 b, float bottom, float top);

ImVec2 to_im(vec2 v);

vec2 to_vec(ImVec2 v);

/// @brief @p base with its origin moved to the last ImGui item's top-left:
///        the on-screen view of a Viewport image right after its
///        `ImageWithBg()` composite (overlays, gizmo, picking).
view_2d on_item(view_2d base);

/// @brief The part of the last item (a Viewport image drawn with @p view) that
///        is inside the window, and the world rectangle it shows.
view_region window_region(const view_2d& view);

/// @brief The layer @p obj belongs to, via its `object_parent` back-pointer
///        (set by `layer::link_objects()`), or null if it is unlinked.
layer* owning_layer_of(object& obj);

/// @brief Whether @p obj belongs to a locked layer (`layer::locked()`): the
///        editor neither picks it in the viewport nor shows its gizmo.
bool in_locked_layer(object& obj);

/// @brief The view @p obj is drawn with: its owning layer's
///        `layer_view()`, or @p base for an unlinked object.
/// @brief @p obj's floor pivot: the object-local offset from its origin to
///        the floor point it stands on (pose `"sort_offset"`, (0, 0) without a
///        pose). The base camera perspective scales it about, the point it is
///        sorted by and the base of its shadows (spec/49 DESIGN 3.9).
vec2 object_floor_offset(object& obj);

/// @brief Whether the ground point @p floor lies in the depth row a side view
///        focuses on (rows @p level_height deep, spec/55_side_view).
bool in_focus_row(const view_2d& view, vec2 floor, float level_height);

/// @brief @p obj's transform on the vertical plane a side view's shadows are
///        cast in: its floor point at its turned x and at its height. @p lift
///        is its height above the camera, world units.
transform2d shadow_plane_transform(const view_2d& view, object& obj, float lift);

view_2d object_view(const view_2d& base, object& obj);

/// @brief Whether @p obj lies outside @p cut: its world position, by the scene
///        grid's slice rule (spec/56_scene_grid 3.3). Tilemaps are cut face by
///        face instead (`face_sliced_out()`), and screen-space layers never.
bool sliced_out(const slice_cut& cut, object& obj);

/// @brief Whether face @p at of cell @p cell of map @p map lies outside @p cut.
///        A tile sprite's tiles never do: it is cut as one object.
bool face_sliced_out(
    const slice_cut& cut, const tilemap_component& map, const tileset_asset* ts, tile_coord cell, face_ref at);

/// @brief @p view (an `object_view()` of @p obj) set to map points of @p obj as
///        it is drawn: as a billboard standing on its floor point when the view
///        tilts or looks from the side and @p obj is upright.
view_2d standing_view(view_2d view, object& obj);

/// World units added around the view when culling a turned view.
inline constexpr float kTurnedCullMargin = 256.0f;

/// @brief Finds the object drawn at screen point @p screen_point,
///        the same "which object is under the cursor" query a real editor's
///        viewport click needs. Walks every visible layer's mesh cells the
///        quad-tree returns for a zero-size (point) query rect -- the point
///        converted into each layer's own coordinates with that layer's
///        `layer_view()` of @p base (spec/25_camera_parallax/DESIGN.md
///        section 5), so a parallax layer is hit where it is drawn -- the
///        established "a point is a zero-size rect" convention -- then,
///        for each candidate, inverse-transforms @p world_point into the
///        object's local space and tests it against the exact (rotated/
///        scaled) cell rect, not just the quad-tree's conservative AABB
///        (mirrors the corner-by-corner `world.apply(...)` the scene draw
///        loop above already does, just inverted).
///
///        Requires only a `SpriteComponent` for the geometric hit-test, so an
///        untextured object is still selectable by its mesh footprint. Every
///        geometric candidate under the point is then tried in depth order
///        (closest first) against `object_passes_alpha_test()` -- an object
///        whose rendered pixel is transparent at this point is skipped in
///        favor of the next-closest candidate, so a click-through-the-gap of
///        a sprite's alpha border reaches whatever is visibly behind it
///        (spec/09_editor/DESIGN.md's "Click-to-select and alpha-aware picking"
///        section).
///
///        Overlapping objects are tried front to back in draw order
///        (spec/27_sprite_sorting/DESIGN.md section 5): a front layer
///        before a back layer; inside a layer, the reverse of
///        `sort_cells()`'s order, for every sort mode (a text box, drawn in
///        the overlay on top, first).
/// @p accept, if given, is asked before an object is tested at all.
/// @p visited, if given, counts the cells looked at (tests).
/// @p cut, if given and hiding, leaves out what it hides, as do the cull
/// volumes @p volumes (spec/67_cull_volumes).
/// @return The winning object, or `nullptr` if nothing solid is under the
///         point.
object* find_object_at_point(context& gs, scene& sc, const view_2d& base, vec2 screen_point,
                             const std::function<bool(object&)>& accept = {},
                             vec2* hit_layer_point = nullptr, size_t* visited = nullptr,
                             const slice_cut* cut = nullptr, const cull_volume_set* volumes = nullptr);

/// @brief Publishes `pointer_enter`/`pointer_exit`/`pointer_click` for the
///        topmost object under the mouse whose scripts define a pointer
///        callback (spec/23_scripting/DESIGN.md section 8.6), while the
///        simulation runs. Reuses `find_object_at_point()`'s alpha-aware,
///        draw-ordered picking, restricted to those objects, so a click
///        falls through decorative sprites to the clickable one behind.
///        The events are queued; `script_manager` dispatches them at the
///        start of its next tick, never mid-render.
///        The event's `"x"`/`"y"` are the pointer position in the hovered
///        object's layer coordinates (reference-plane coordinates when
///        nothing is hovered; spec/25_camera_parallax/DESIGN.md).
///        When @p ui_consumed (the pointer is over game UI), nothing in the
///        world is hovered or clicked (spec/44_game_ui section 6.1).
void publish_pointer_events(deferred_capable_renderer& gpu, const wish::ui_element& node, const wish::context& s,
    const view_2d& base, scene& sc, bool ui_consumed = false);

/// @brief The pointer over the Game view, whose image must be the last ImGui
///        item: the mouse, or on a touch screen a finger beside the controls.
struct view_pointer {
  vec2 screen{};         ///< In ImGui coordinates.
  bool inside = false;   ///< Over the view and not on a touch control.
  bool down = false;     ///< The left button.
  bool clicked = false;  ///< It went down this frame.
  bool finger = false;   ///< It is not ImGui's mouse (`touch_overlay::pointer()`).
};
view_pointer read_view_pointer(const context& gs);

/// @brief Routes the Game view's pointer to the game UI (spec/44_game_ui
///        section 6.1) while the simulation runs.
/// @return True when the UI consumed the pointer this frame, so world
///         pointer events must not fire.
bool route_ui_input(const wish::context& s, const view_2d& base, scene& sc);

/// What the active camera dictates for one frame.
struct game_camera {
  bool found = false;
  vec2 position{};
  float zoom = 1.0f;
  ImVec4 tint{1, 1, 1, 1};   ///< gamma x exposure x colour filter.
  ImVec4 background{0, 0, 0, 0};
  camera_component* component = nullptr; ///< The active camera (post-processing).
  uint64_t object_id = 0;
  float exposure = 1.0f;      ///< For the post-processing resolve.
  ImVec4 filter_gamma{1, 1, 1, 1}; ///< Colour filter x gamma (resolve, after the tone curve).
  bool clears = true;
  float perspective = 0.0f; ///< Ground perspective strength (spec/49), 0 = orthographic.
  float lean = 0.0f;        ///< Convergence of raised geometry (`view_2d::lean`).
  view_heading heading = view_heading::north; ///< `"view_direction"` (spec/53).
  view_pitch pitch = view_pitch::top;         ///< Top or side (spec/55).
  float horizon = 0.0f;                       ///< World units.
  bool cull_nearer = false;                   ///< Side view: hide rows in front.
  float height = 0.0f;                        ///< The camera's height, world units.
  bool whole_pixels = false;                  ///< `view_2d::whole_pixels`.
};

/// @brief The enabled camera with the highest priority (first wins ties),
///        resolved against a viewport @p height pixels tall. With a non-zero
///        @p reference size a pixel-snapping camera frames what it would on a
///        screen of that size (`camera_component::snap_to_reference()`). With
///        @p expand the view may have another ratio than @p reference: what a
///        view of that ratio frames always stays in it.
game_camera resolve_game_camera(scene& sc, float width, float height, vec2 reference = {}, bool expand = false);

} // namespace bdg::genie::viewport
