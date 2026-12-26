// MIT License © 2026 Binary Dice Games
/// @file genie_ui_renderer.cpp
/// @brief Implements render_viewport() (spec/07_rendering/DESIGN.md's
///        "Deferred pipeline" section).
#include "src/assets/asset_manager.hpp"
#include "src/events/event_manager.hpp"
#include "src/extensions/extension_host.hpp"
#include "src/game_ui/ui_manager.hpp"
#include "src/i18n/localization_manager.hpp"
#include "src/input/input_manager.hpp"
#include "src/loading/scene_loader.hpp"
#include "src/math/bone_ik.hpp"
#include "src/navigation/nav_manager.hpp"
#include "src/vision/vision_manager.hpp"
#include "src/scene/vision_component.hpp"
#include "src/scene/vision_map_component.hpp"
#include "src/net/network_manager.hpp"
#include "src/perf/perf_monitor.hpp"
#include "src/perf/process_memory.hpp"
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/packaging/vfs.hpp"
#include "src/config/config.hpp"
#include "src/imgui/image_pivot_sync.hpp"
#include "src/imgui/light_selection.hpp"
#include "src/imgui/light_gizmo.hpp"
#include "src/imgui/occlusion_pass.hpp"
#include "src/imgui/shadow_pass.hpp"
#include "src/imgui/pipeline_guard.hpp"
#include "src/imgui/post_processing.hpp"
#include "src/imgui/sight_pass.hpp"
#include "src/logging/genie_log.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/editor/object_templates.hpp"
#include "src/imgui/asset_preview.hpp"
#include "src/imgui/media_preview.hpp"
#include "src/imgui/thumbnail_generator.hpp"
#include "src/imgui/world_view.hpp"
#endif // GENIE_PLAYER_ONLY
#include "src/persistence/save_manager.hpp"
#include "src/persistence/settings_store.hpp"
#include "src/physics/physics_manager.hpp"
#include "src/render/video_settings.hpp"
#include "src/scripting/coroutine_manager.hpp"
#include "src/scripting/script_manager.hpp"
#include "src/server/scene_manager.hpp"

#ifdef WISH_IMGUI_ENABLED

#include "src/animation/animation_manager.hpp"
#include "src/animation/property_animation_manager.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/editor/animation_session.hpp"
#endif // GENIE_PLAYER_ONLY
#include "src/assets/atlas_asset.hpp"
#include "src/assets/font_asset.hpp"
#include "src/assets/post_effect_asset.hpp"
#include "src/assets/shader_asset.hpp"
#include "src/assets/texture_asset.hpp"
#include "src/audio/audio_manager.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/editor/editor_command.hpp"
#endif // GENIE_PLAYER_ONLY
#include "src/editor/editor_icons.hpp"
// Declarations only in a player build (viewport_debug_view).
#include "src/editor/editor_manager.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/editor/prefab_commands.hpp"
#include "src/editor/scene_path.hpp"
#endif // GENIE_PLAYER_ONLY
#include "src/math/field_vector_view.hpp"
#include "src/math/letterbox.hpp"
#include "src/math/facing.hpp"
#include "src/math/view_2d.hpp"
#include "src/render/post_chain.hpp"
#include "src/render/text_layout.hpp"
#include "src/particle/particle_emitter_component.hpp"
#include "src/perf/memory_report.hpp"
#include "src/particle/particle_manager.hpp"
#include "src/render/deferred_renderer.hpp"
#include "src/scene/component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/camera_component.hpp"
#include "src/scene/light_component.hpp"
#include "src/scene/occluder_component.hpp"
#include "src/scene/occluder_index.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/rigidbody_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/shown_image.hpp"
#include "src/scene/sort_order.hpp"
#include "src/scene/text_component.hpp"
#include "src/scene/tilemap_collision.hpp"
#include "src/scene/tilemap_ao.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/tilemap_draw.hpp"
#include "src/scene/trigger_component.hpp"
#include "src/scene/sketch_draw.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/editor/sketch_tool.hpp"
#endif // GENIE_PLAYER_ONLY
#include "src/game_ui/ui_components.hpp"
#include "src/game_ui/ui_layout.hpp"
#include "src/scene/tile_autotile.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/scene/video_component.hpp"
#include "src/server/genie_context.hpp"

#include "src/video/video_manager.hpp"

#include "src/bison/bison_object.hpp"

#include <context/file_service.hpp>

#include <SDL3/SDL_keyboard.h>
#include <imgui.h>
#include <stb_image.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <tuple>
#include <memory>
#include <set>
#include <optional>
#include <string>
#include <string_view>
#include <limits>
#include <unordered_map>
#include <vector>

#ifdef GENIE_SDL3_GPU_ENABLED
#include "src/imgui/genie_shaders.hpp"
#endif
#ifdef GENIE_SDL3_GL_ENABLED
#include "src/render/gl_gbuffer_shaders.hpp"
#include "src/render/post_builtin_shaders.hpp"
#include "src/render/sprite_shader_prelude.hpp"
#endif

namespace bdg::genie {
namespace {

/// Set by render_scene_offscreen() around its render_viewport_deferred() call.
struct offscreen_capture {
  std::vector<uint8_t>* rgba = nullptr;
  bool done = false;
  bool side = false;              ///< `offscreen_view::side`.
  bool skip_screen_space = false; ///< `offscreen_view::skip_screen_space`.
  view_heading heading = view_heading::north; ///< `offscreen_view::heading`.
  const offscreen_view* view = nullptr;
};
thread_local offscreen_capture* g_offscreen = nullptr;

} // namespace


using namespace bdg::bison;
namespace wish = bdg::wish;

namespace {

const std::vector<std::string>& image_extensions() {
  static const std::vector<std::string> kExtensions{"png", "jpg", "jpeg", "bmp", "gif", "webp", "tga"};
  return kExtensions;
}

/// @brief Resolves and GPU-uploads @p tex's texture if it isn't already
///        cached on the instance, mirroring `wish::render_image()`'s use of
///        `imgui_renderer::get_or_load_texture()` -- see `texture_asset.hpp`'s
///        doc comment on this being the same shared-cache convention.
ImTextureID resolve_texture(wish::imgui_renderer& r, texture_asset& tex, const wish::context& s) {
  if (tex.texture_id())
    return tex.texture_id();
  auto path = tex.get_as<std::string>("path"_key, "");
  if (path.empty())
    return ImTextureID{};
  auto full_path =
      wish::file_service::resolve_or_fetch(path, s.resource_dir, s.allow_absolute_paths, s.allow_url_fetch,
          image_extensions());
  if (full_path.empty())
    return ImTextureID{};
  ImTextureID id = r.get_or_load_texture(full_path.string(), s.resource_dir, &s.embedded_crc32s);
  tex.set_texture_id(id);
  return id;
}

/// @brief Resolves and GPU-uploads one atlas page's texture if it isn't
///        already cached on @p atlas, mirroring `resolve_texture()`'s exact
///        shape -- keyed by (channel, page) instead of a single
///        `texture_asset::"path"`, and deriving the page's resource-relative
///        path purely by naming convention (`atlas_page_relative_path()`)
///        from @p atlas_relative_path rather than any per-instance state.
ImTextureID resolve_atlas_page_texture(wish::imgui_renderer& r, atlas_asset& atlas,
    const std::string& atlas_relative_path, atlas_channel channel, int32_t page_index, const wish::context& s) {
  ImTextureID cached = atlas.cached_page_texture(channel, page_index);
  if (cached)
    return cached;
  std::string page_path = atlas_page_relative_path(atlas_relative_path, channel, page_index);
  auto full_path = wish::file_service::resolve_or_fetch(
      page_path, s.resource_dir, s.allow_absolute_paths, s.allow_url_fetch, image_extensions());
  if (full_path.empty())
    return ImTextureID{};
  // The renderer caches by path; the atlas asks again after a reload.
  auto* gpu = dynamic_cast<deferred_capable_renderer*>(&r);
  if (gpu)
    gpu->release_stale_texture(full_path.string());
  ImTextureID id = r.get_or_load_texture(full_path.string(), s.resource_dir, &s.embedded_crc32s);
  if (id) {
    // Pixel-art atlases ("filter": "nearest") are point-sampled wherever
    // the renderer draws this page (deferred_capable_renderer::set_texture_filter()).
    if (gpu)
      gpu->set_texture_filter(id, atlas.filter());
  }
  atlas.set_cached_page_texture(channel, page_index, id);
  return id;
}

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
    const std::string& atlas_path, const atlas_image_entry& entry, const wish::context& s) {
  resolved_surface_image result;
  result.uv = entry.uv;
  result.albedo = resolve_atlas_page_texture(r, atlas, atlas_path, atlas_channel::Albedo, entry.page, s);
  if (!result.albedo)
    return std::nullopt;
  if (atlas.page_count(atlas_channel::Normal) > 0)
    result.normal = resolve_atlas_page_texture(r, atlas, atlas_path, atlas_channel::Normal, entry.page, s);
  return result;
}

/// @brief Creates (once, via `create_dynamic_texture()`) and updates (every
///        call, via `update_dynamic_texture()`) the GPU texture backing
///        @p object_id's @p channel -- the shared plumbing
///        `resolve_video_image()` uses for each of its up to two channels
///        (albedo always; normal only when @p pixels is non-null, i.e. the
///        track's `"channel_layout"` is `"Grid2x2"_key`).
/// @return A null `ImTextureID` if @p pixels is null (this channel is
///         absent for the current layout) or the handle hasn't resolved to
///         a real `ImTextureID` yet this frame (see `resolve_video_image()`'s
///         "not ready, skip" contract).
ImTextureID resolve_video_channel_texture(deferred_capable_renderer& gpu, video_manager& video_mgr, key_t object_id,
    video_manager::texture_channel channel, const std::uint8_t* pixels, int width, int height) {
  if (!pixels)
    return ImTextureID{};
  void* handle = video_mgr.cached_gpu_texture(object_id, channel);
  if (!handle) {
    handle = gpu.create_dynamic_texture(width, height);
    perf::memory_monitor::instance().label(handle, perf::memory_category::video, "Video frame texture");
    video_mgr.set_cached_gpu_texture(object_id, channel, handle);
  }
  gpu.update_dynamic_texture(handle, pixels);
  return gpu.dynamic_texture_handle(handle);
}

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
    deferred_capable_renderer* gpu, video_manager& video_mgr, key_t object_id) {
  if (!gpu)
    return std::nullopt;
  video_manager::frame_view frame = video_mgr.current_frame(object_id);
  if (!frame.rgba_pixels)
    return std::nullopt;

  resolved_surface_image result;
  result.uv = rect{{0.0f, 0.0f}, {1.0f, 1.0f}};
  result.albedo = resolve_video_channel_texture(*gpu, video_mgr, object_id, video_manager::texture_channel::Albedo,
      frame.rgba_pixels, frame.width, frame.height);
  if (!result.albedo)
    return std::nullopt;
  result.normal = resolve_video_channel_texture(*gpu, video_mgr, object_id, video_manager::texture_channel::Normal,
      frame.normal_pixels, frame.width, frame.height);
  return result;
}

/// @brief Adds one `{emitter, kEmitterCell}` cell per particle emitter of
///        @p lyr to @p cells, so `sort_cells()` places each emitter's
///        particles right after its object's own cells
///        (spec/27_sprite_sorting/DESIGN.md section 6.4).
void add_emitter_cells(layer& lyr, std::vector<mesh_cell_ref>& cells) {
  lyr.for_each_component<particle_emitter_component>(
      "ParticleEmitterComponent"_key,
      [&](object& obj, particle_emitter_component&) { cells.push_back({&obj, kEmitterCell}); });
}

const std::vector<std::string>& font_extensions() {
  static const std::vector<std::string> kExtensions{"ttf", "otf"};
  return kExtensions;
}

/// @brief Adds one `{object, kTextCell}` cell per `TextComponent` of @p lyr
///        whose box intersects @p visible, so its glyphs are drawn at the
///        object's sort position, after its own mesh cells
///        (spec/34_post_processing/DESIGN.md section 3.8).
void add_text_cells(layer& lyr, const view_2d& view, const rect& visible, std::vector<mesh_cell_ref>& cells) {
  lyr.for_each_component<text_component>("TextComponent"_key, [&](object& obj, text_component& text) {
    if (text.text().empty())
      return;
    const rect box = obj.draw_transform().transform_rect(text.local_rect());
    // Text is often not in the culling index: allow for its own height.
    const float height = view.level_height > 0.0f && view.pitch != view_pitch::side ? placed_height(obj) : 0.0f;
    if (view.raised_reach(visible, height, height).intersects(box))
      cells.push_back({&obj, kTextCell});
  });
}

// ── Transform gizmo (iteration 3, spec/09_editor/DESIGN.md) ─────────────────
//
// Handle/ring sizes below are screen-space constants: a gizmo world-space
// offset is always divided by the selected object's layer-view zoom before
// being handed to view_2d::to_screen() (which re-multiplies by it), so the drawn
// gizmo is the same pixel size regardless of camera zoom, matching Unity's
// own gizmos.
constexpr float kGizmoArmLength = 60.0f;
constexpr float kGizmoHandleHitRadius = 10.0f;
constexpr float kGizmoTipSize = 6.0f;
constexpr float kGizmoCenterSize = 6.0f;
constexpr float kGizmoRotateRadius = 46.0f;
constexpr float kGizmoRotateHitBand = 8.0f;
constexpr float kCameraZoomDragSpeed = 0.004f;
constexpr float kMinCameraZoom = 0.05f;
constexpr float kMaxCameraZoom = 20.0f;
constexpr float kMinAbsScale = 0.02f;
constexpr float kPi = 3.14159265358979323846f;

/// @brief Whether the side face from @p a to @p b (view space) shows its
///        front to @p view: its quad runs clockwise on screen. Seen edge on,
///        only perspective gives it a width.
bool face_in_sight(const view_2d& view, vec2 a, vec2 b, float bottom, float top) {
  const view_2d north = view.facing_north();
  auto at = [&](vec2 g, float z) { return north.to_screen_raised(g, {g.x, g.y - z}); };
  const vec2 quad[4] = {at(a, top), at(b, top), at(b, bottom), at(a, bottom)};
  float area = 0.0f;
  for (int i = 0; i < 4; ++i)
    area += quad[i].x * quad[(i + 1) % 4].y - quad[(i + 1) % 4].x * quad[i].y;
  return area > 1e-3f;
}

// Grid overlay + gizmo Ctrl-snap (editor_manager::viewport_debug_view's
// "show_grid" sibling, spec/09_editor/DESIGN.md): one constant shared by both
// render_grid_overlay()'s drawn line spacing and update_gizmo_drag()'s move
// snap increment below, so a moved object visibly lands on a drawn grid
// line rather than the two drifting out of sync. Position is in world
// units; rotation/scale have no "grid" of their own, so Ctrl-snap for those
// two tools instead rounds to a fixed angle/ratio step -- the same
// Unity/Blender convention ("hold Ctrl to snap") applied to the one gizmo
// concept each tool actually has.
constexpr float kGridSize = 50.0f;
/// Smallest on-screen grid cell drawn; smaller cells are decimated by
/// powers of two (`render_grid_overlay()`).
constexpr float kMinGridPixels = 4.0f;
constexpr float kRotationSnapDegrees = 15.0f;
constexpr float kScaleSnapStep = 0.1f;
constexpr ImU32 kGridLineColor = IM_COL32(255, 255, 255, 40);
constexpr ImU32 kWireframeScrimColor = IM_COL32(0, 0, 0, 140);
constexpr ImU32 kWireframeLineColor = IM_COL32(255, 235, 60, 255);
// NavMeshEditorWindow's overlay (render_nav_overlay(),
// spec/17_navigation/DESIGN.md):
// walkable cells tint green, a non-neutral terrain_cost tints amber instead
// (regardless of whether the cost is cheaper or pricier than 1.0 -- this is
// a "cost zone here" indicator, not a cost magnitude readout), static-blocked
// cells tint red, and cells currently blocked by a NavBlockingComponent
// (e.g. a closed door) tint magenta so the two blocking sources read as
// visibly distinct. The test-path polyline uses a bright cyan unlikely to
// be confused with any of the four cell tints.
constexpr ImU32 kNavWalkableColor = IM_COL32(60, 200, 90, 70);
constexpr ImU32 kNavCostColor = IM_COL32(230, 180, 40, 90);
constexpr ImU32 kNavBlockedColor = IM_COL32(220, 60, 60, 90);
constexpr ImU32 kNavDynamicBlockedColor = IM_COL32(210, 60, 220, 110);
constexpr ImU32 kNavPathColor = IM_COL32(40, 220, 255, 255);

constexpr ImU32 kGizmoAxisXColor = IM_COL32(220, 60, 60, 255);
constexpr ImU32 kGizmoAxisYColor = IM_COL32(70, 200, 90, 255);
constexpr ImU32 kGizmoAxisZColor = IM_COL32(70, 130, 250, 255);
constexpr ImU32 kGizmoFreeColor = IM_COL32(235, 215, 70, 255);
constexpr ImU32 kGizmoRotateColor = IM_COL32(90, 170, 240, 255);
constexpr ImU32 kGizmoActiveColor = IM_COL32(255, 255, 255, 255);

ImVec2 to_im(vec2 v) {
  return ImVec2(v.x, v.y);
}

vec2 to_vec(ImVec2 v) {
  return vec2{v.x, v.y};
}

/// @brief @p base with its origin moved to the last ImGui item's top-left:
///        the on-screen view of a Viewport image right after its
///        `ImageWithBg()` composite (overlays, gizmo, picking).
view_2d on_item(view_2d base) {
  base.origin = to_vec(ImGui::GetItemRectMin());
  return base;
}

/// @brief The part of the last item (a Viewport image drawn with @p view) that
///        is inside the window, and the world rectangle it shows.
view_region window_region(const view_2d& view) {
  const ImGuiViewport* main = ImGui::GetMainViewport();
  const ImVec2 item_min = ImGui::GetItemRectMin();
  const ImVec2 item_max = ImGui::GetItemRectMax();
  const ImVec2 lo{std::max(item_min.x, main->Pos.x), std::max(item_min.y, main->Pos.y)};
  const ImVec2 hi{std::min(item_max.x, main->Pos.x + main->Size.x), std::min(item_max.y, main->Pos.y + main->Size.y)};
  const float w = std::max(main->Size.x, 1.0f);
  const float h = std::max(main->Size.y, 1.0f);
  const vec2 a = view.to_world(to_vec(lo));
  const vec2 b = view.to_world(to_vec(hi));
  // A turned view (spec/53_view_directions) swaps the corners around; along
  // the diagonal (spec/61_isometric_view) the other two reach farther.
  vec2 world_lo{std::min(a.x, b.x), std::min(a.y, b.y)};
  vec2 world_hi{std::max(a.x, b.x), std::max(a.y, b.y)};
  if (is_diagonal(view.heading)) {
    for (const vec2 corner : {view.to_world({hi.x, lo.y}), view.to_world({lo.x, hi.y})}) {
      world_lo = {std::min(world_lo.x, corner.x), std::min(world_lo.y, corner.y)};
      world_hi = {std::max(world_hi.x, corner.x), std::max(world_hi.y, corner.y)};
    }
  }
  return view_region{
      {(lo.x - main->Pos.x) / w, (lo.y - main->Pos.y) / h, (hi.x - main->Pos.x) / w, (hi.y - main->Pos.y) / h},
      {world_lo.x, world_lo.y, world_hi.x, world_hi.y}};
}

/// @brief The layer @p obj belongs to, via its `object_parent` back-pointer
///        (set by `layer::link_objects()`), or null if it is unlinked.
layer* owning_layer_of(object& obj) {
  auto ud = std::dynamic_pointer_cast<object_parent>(obj.getUserdata());
  return ud ? ud->owning_layer : nullptr;
}

/// @brief Whether @p obj belongs to a locked layer (`layer::locked()`): the
///        editor neither picks it in the viewport nor shows its gizmo.
bool in_locked_layer(object& obj) {
  layer* lyr = owning_layer_of(obj);
  return lyr && lyr->locked();
}

/// @brief The view @p obj is drawn with: its owning layer's
///        `layer_view()`, or @p base for an unlinked object.
/// @brief @p obj's floor pivot: the object-local offset from its origin to
///        the floor point it stands on (pose `"sort_offset"`, (0, 0) without a
///        pose). The base camera perspective scales it about, the point it is
///        sorted by and the base of its shadows (spec/49 DESIGN 3.9).
vec2 object_floor_offset(object& obj) {
  auto* pose = dynamic_cast<pose_component*>(obj.find_component("PoseComponent"_key));
  return pose ? pose->sort_offset() : vec2{0.0f, 0.0f};
}

/// @brief Whether the ground point @p floor lies in the depth row a side view
///        focuses on (rows @p level_height deep, spec/55_side_view).
bool in_focus_row(const view_2d& view, vec2 floor, float level_height) {
  if (level_height <= 0.0f)
    return true;
  return grid_index(view.turn(floor).y, level_height) == grid_index(view.turn(view.camera).y, level_height);
}

/// @brief @p obj's transform on the vertical plane a side view's shadows are
///        cast in: its floor point at its turned x and at its height. @p lift
///        is its height above the camera, world units.
transform2d shadow_plane_transform(const view_2d& view, object& obj, float lift) {
  transform2d out = obj.draw_transform();
  auto* pose = dynamic_cast<pose_component*>(obj.find_component("PoseComponent"_key));
  const vec2 floor = out.apply(pose ? pose->sort_offset() : vec2{0.0f, 0.0f});
  out.tx += view.turn(floor).x - floor.x;
  out.ty += view.camera.y - lift - floor.y;
  return out;
}

view_2d object_view(const view_2d& base, object& obj) {
  layer* lyr = owning_layer_of(obj);
  view_2d view = lyr ? layer_view(base, *lyr) : base;
  if (view.level_height > 0.0f && (!lyr || !lyr->screen_space()))
    view.lift += placed_height(obj);
  return view;
}

/// @brief @p view (an `object_view()` of @p obj) set to map points of @p obj as
///        it is drawn: as a billboard standing on its floor point when the view
///        tilts or looks from the side and @p obj is upright.
view_2d standing_view(view_2d view, object& obj) {
  if (!view.needs_upright())
    return view;
  const auto* mesh = dynamic_cast<sprite_component*>(obj.find_component("SpriteComponent"_key));
  const auto* text = dynamic_cast<text_component*>(obj.find_component("TextComponent"_key));
  const bool flat = mesh ? mesh->flat_on_ground() : text && text->flat_on_ground();
  if (!flat)
    view.stand = obj.world_transform().apply(object_floor_offset(obj));
  return view;
}

/// World units added around the view when culling a turned view.
constexpr float kTurnedCullMargin = 256.0f;

#ifndef GENIE_PLAYER_ONLY
/// @brief Which drag (a specific gizmo handle, or a camera pan/zoom) is in
///        progress, if any.
enum class gizmo_handle {
  none,
  move_x,
  move_y,
  move_z, ///< Height: the pose's z.
  move_free,
  rotate,
  scale_x,
  scale_y,
  scale_free,
  camera_pan,
  camera_zoom,
  bone_fk,   ///< Rotate the dragged bone's parent so the bone follows.
  bone_ik,   ///< Two-bone IK: rotate the grandparent and the parent.
  bone_move, ///< Move the joint itself.
  rect_edit, ///< Rect tool: a UI element's edge, corner or body.
  light_edit, ///< Light gizmo: a radius, angle, aim or elevation handle.
};

/// @brief One object a gizmo drag transforms, with its pre-drag pose.
struct gizmo_target {
  object_ref ref{};
  /// Parent's world transform, cached at drag start (identity at top level).
  transform2d parent_world{};
  vec2 start_world{};    ///< World position of the object's pivot.
  vec2 start_position{}; ///< Local "position".
  vec2 start_scale{1.0f, 1.0f};
  float start_rotation = 0.0f;
  float start_z = 0.0f; ///< Local height `z`, in world units.
  /// World space: the object's local y lies closer to the world x axis, so a
  /// scale along world x applies to its local y (scale cannot shear).
  bool swap_scale_axes = false;
};

/// @brief Persists a Viewport's in-progress drag across frames.
///
/// `render_viewport()` is a free function, not a `wish::form` instance, so
/// it has no per-Viewport C++ object of its own to hold this in -- it is
/// instead stashed as `userdata` directly on the `Viewport` node (see
/// `gizmo_state_for()`), the same "transient, node-scoped, never a
/// serialized field" convention `object_parent`/`component_owner` already
/// use in `src/scene/`.
class gizmo_drag_state : public bison::userdata {
 public:
  gizmo_handle handle = gizmo_handle::none;
  object_ref target{};
  /// Everything the drag transforms; the first entry is the one snapping is
  /// measured on (the primary object, when it is transformed).
  std::vector<gizmo_target> targets;
  /// Whether rotate/scale also move the objects around `pivot_world`.
  bool orbit = false;
  /// The `gizmo_frame` the drag began in, which the moving object must not
  /// change: its view's stand, its lift above the layer's and its shift.
  std::optional<vec2> frame_stand;
  float frame_lift = 0.0f;
  vec2 frame_shift{};
  /// The joint a bone drag moves (bone tool).
  object_ref bone_child{};
  // Tile tool stroke (spec/30_tilemaps/DESIGN.md section 4.5): the first
  // old id of every cell the stroke changed, committed as one
  // call_method_command(set_tiles) on release.
  bool tile_stroke = false;
  object_ref tile_target{};
  /// First old value of each wall slot of the stroke: (level, face, x, y).
  std::map<std::tuple<int32_t, int32_t, int32_t, int32_t>, int32_t> wall_old;
  std::map<std::pair<int32_t, int32_t>, int32_t> tile_old;
  std::string tile_page; ///< The page `tile_old` belongs to.
  tile_coord tile_last{};
  tile_coord tile_rect_start{};
  view_heading tile_heading = view_heading::north; ///< The side walls are painted from.
  tile_face tile_ramp = tile_face::ramp_north;     ///< The ramp face a stroke paints.
  std::vector<tile_coord> tile_last_stamp;
  std::vector<tile_coord> tile_unresolved;
  // Rect tool drag (spec/44_game_ui/DESIGN.md section 11): the dragged part,
  // the element's rect spec at drag start and its parent's inverse world
  // transform, which turns mouse motion into offset units.
  ui::rect_handle rect_part = ui::rect_handle::none;
  ui::rect_spec rect_start{};
  // Per axis: set when the drag resizes a Content sized axis, to the spec
  // whose offsets are the edges shown at drag start (`Content` ignores the
  // stored ones). Moving such an axis turns it `Fixed`.
  std::array<std::optional<ui::rect_spec>, 2> rect_content_start{};
  transform2d rect_parent_inverse{};
  // Light gizmo drag: the dragged handle, the light's shape and raw field
  // values when it began (the undo state) and its object's rotation.
  light_part light_handle = light_part::none;
  spot_shape spot_start{};
  sun_shape sun_start{};
  float light_start_raw[5]{}; ///< range, inner_range, outer_angle, inner_angle, elevation.
  float light_start_rotation = 0.0f;
  /// World position under the cursor at the moment the drag began.
  vec2 start_mouse_world{};
  /// Where the gizmo was when the drag began (the pivot for move/rotate/
  /// scale).
  vec2 pivot_world{};
  /// World-space direction of the axis being dragged (move_x/scale_x use
  /// the object's world +X; move_y/scale_y use world +Y; unused for the
  /// free/rotate handles).
  vec2 axis_dir_world{1.0f, 0.0f};
  /// World-space angle from the pivot to the mouse at drag start (rotate).
  float start_mouse_angle = 0.0f;
  /// Signed distance from the pivot to the mouse, projected onto
  /// axis_dir_world at drag start -- the ratio basis for scale_x/scale_y.
  float start_axis_dist = 0.0f;
  /// Distance from the pivot to the mouse at drag start -- the ratio basis
  /// for scale_free.
  float start_radial_dist = 0.0f;
};

gizmo_drag_state& gizmo_state_for(const wish::ui_element& node) {
  auto state = std::dynamic_pointer_cast<gizmo_drag_state>(node.getUserdata());
  if (!state) {
    state = std::make_shared<gizmo_drag_state>();
    const_cast<wish::ui_element&>(node).setUserdata(state);
  }
  return *state;
}

/// @brief Whether @p obj is drawn as a billboard, which keeps facing the
///        viewer in every view, rather than lying on the ground.
bool drawn_upright(object& obj) {
  if (const auto* mesh = dynamic_cast<sprite_component*>(obj.find_component("SpriteComponent"_key)))
    return !mesh->flat_on_ground();
  if (const auto* text = dynamic_cast<text_component*>(obj.find_component("TextComponent"_key)))
    return !text->flat_on_ground();
  return obj.find_component("TileSpriteComponent"_key) != nullptr;
}

/// @brief The ground point below @p obj's origin as it is drawn: what an
///        upright object stands on, or a Point light's floor point.
vec2 ground_point_of(object& obj) {
  const transform2d world = obj.world_transform();
  if (drawn_upright(obj))
    return world.apply(object_floor_offset(obj));
  const auto* light = dynamic_cast<light_component*>(obj.find_component("LightComponent"_key));
  if (light && light->light_type() == "Point"_key)
    return light->placement(world).floor;
  return world.apply({0.0f, 0.0f});
}

/// @brief The point of @p view's plane under @p screen: `to_world()`, but on
///        the raised floor of a view with `lift` and no `stand`.
vec2 pointer_on(const view_2d& view, vec2 screen) {
  if (view.stand || view.pitch == view_pitch::side)
    return view.to_world(screen);
  return view.point_on_floor(screen, 0.0f).value_or(view.to_world(screen));
}

/// @brief The view of @p obj's layer, without @p obj's own height.
view_2d object_layer_view(const view_2d& base, object& obj) {
  layer* lyr = owning_layer_of(obj);
  return lyr ? layer_view(base, *lyr) : base;
}

/// @brief The plane a gizmo is drawn and dragged in, in world coordinates
///        about its pivot, which is drawn where its object's origin is.
struct gizmo_frame {
  view_2d view;
  /// Ground plane only: from the pivot to the ground point below it.
  vec2 shift{};

  ImVec2 screen(vec2 world) const { return to_im(view.to_screen(world + shift)); }
  vec2 world(ImVec2 screen) const { return pointer_on(view, to_vec(screen)) - shift; }
};

/// @brief The frame of a gizmo on @p obj with its pivot at @p pivot.
/// @param standing  The billboard plane (+x screen right, -y height) rather
///        than the ground raised to the pivot (world x and y).
gizmo_frame make_gizmo_frame(const view_2d& base, object& obj, vec2 pivot, bool standing) {
  gizmo_frame out{object_view(base, obj)};
  const vec2 origin = obj.world_transform().apply({0.0f, 0.0f});
  const vec2 ground = ground_point_of(obj);
  if (standing) {
    out.view.stand = ground + (pivot - origin);
    return out;
  }
  // A billboard point beside its ground point is beside it on screen.
  out.shift = ground + out.view.unturn_vector({origin.x - ground.x, 0.0f}) - origin;
  out.view.lift += ground.y - origin.y;
  return out;
}

vec2 safe_normalized(vec2 v, vec2 fallback) {
  float len = v.length();
  return len > 1e-6f ? v * (1.0f / len) : fallback;
}

/// @brief Keeps a scale ratio's magnitude away from zero (which would
///        collapse the object to a point and make future drags unable to
///        recover a sensible ratio basis) while preserving its sign (so
///        dragging a scale handle back past the pivot can still flip it
///        negative, matching Unity's own scale-handle behavior).
float clamp_scale(float v) {
  if (std::abs(v) < kMinAbsScale)
    return std::copysign(kMinAbsScale, v == 0.0f ? 1.0f : v);
  return v;
}

bool changed(float a, float b) {
  return std::abs(a - b) > 1e-5f;
}

/// @brief Rounds @p v to the nearest multiple of @p step (`step <= 0` is a
///        no-op, guarding against a degenerate/zero grid size).
float snap_to_step(float v, float step) {
  if (step <= 0.0f)
    return v;
  return std::round(v / step) * step;
}

/// @brief `snap_to_step()` for a scale value, going back through
///        `clamp_scale()` afterward -- rounding a small scale down to
///        exactly `0.0` would collapse the object (see `clamp_scale()`'s own
///        doc comment), so the snap result gets the same zero-avoiding,
///        sign-preserving floor `update_gizmo_drag()`'s un-snapped path
///        already applies.
float snap_scale(float v) {
  return clamp_scale(snap_to_step(v, kScaleSnapStep));
}

// ── Drawing ────────────────────────────────────────────────────────────────

void draw_axis_handle(ImDrawList* dl, ImVec2 pivot, ImVec2 tip, ImU32 axis_color, bool is_scale, bool active) {
  ImU32 col = active ? kGizmoActiveColor : axis_color;
  dl->AddLine(pivot, tip, col, 3.0f);
  if (is_scale)
    dl->AddRectFilled(ImVec2(tip.x - kGizmoTipSize, tip.y - kGizmoTipSize),
        ImVec2(tip.x + kGizmoTipSize, tip.y + kGizmoTipSize), col);
  else
    dl->AddCircleFilled(tip, kGizmoTipSize, col);
}

/// @brief One arm of the move or scale gizmo.
struct gizmo_axis {
  gizmo_handle handle = gizmo_handle::none;
  vec2 dir{1.0f, 0.0f}; ///< World direction (unused by `move_z`).
  ImVec2 tip{};
  ImU32 color = 0;
};

/// @brief The arms of the Move gizmo: x (red) and y (green) along @p axis_x
///        and @p axis_y on the ground, and z (blue) straight up, where the
///        layer has heights. From the side the ground is edge on: only the
///        world axis running across the screen is shown, pointing its way.
std::vector<gizmo_axis> move_axes(const gizmo_frame& ground, const gizmo_frame& standing, vec2 pivot, vec2 axis_x,
    vec2 axis_y) {
  std::vector<gizmo_axis> out;
  const view_2d& view = ground.view;
  const float arm = kGizmoArmLength / view.zoom;
  if (view.pitch == view_pitch::side) {
    for (const gizmo_axis& axis : {gizmo_axis{gizmo_handle::move_x, {1.0f, 0.0f}, {}, kGizmoAxisXColor},
             gizmo_axis{gizmo_handle::move_y, {0.0f, 1.0f}, {}, kGizmoAxisYColor}}) {
      const float across = view.turn_vector(axis.dir).x;
      if (std::abs(across) < 0.5f)
        continue;
      out.push_back(axis);
      out.back().tip = standing.screen(pivot + vec2{across * arm, 0.0f});
    }
  } else {
    out.push_back({gizmo_handle::move_x, axis_x, ground.screen(pivot + axis_x * arm), kGizmoAxisXColor});
    out.push_back({gizmo_handle::move_y, axis_y, ground.screen(pivot + axis_y * arm), kGizmoAxisYColor});
  }
  if (view.level_height <= 0.0f)
    return out;
  gizmo_axis z{gizmo_handle::move_z, {0.0f, 0.0f}, standing.screen(pivot - vec2{0.0f, arm}), kGizmoAxisZColor};
  // A top view can turn a ground axis straight up too: reach past its handle.
  for (const gizmo_axis& other : out)
    if ((to_vec(z.tip) - to_vec(other.tip)).length() < 2.0f * kGizmoHandleHitRadius) {
      z.tip = standing.screen(pivot - vec2{0.0f, arm * 1.5f});
      break;
    }
  out.insert(out.begin(), z); // drawn first: below an arm it overlaps
  return out;
}

void draw_move_or_scale_gizmo(
    ImDrawList* dl, transform_tool tool, ImVec2 pivot, const std::vector<gizmo_axis>& axes, gizmo_handle active) {
  bool is_scale = tool == transform_tool::scale;
  for (const gizmo_axis& axis : axes)
    draw_axis_handle(dl, pivot, axis.tip, axis.color, is_scale, active == axis.handle);

  bool free_active = active == gizmo_handle::move_free || active == gizmo_handle::scale_free;
  ImU32 free_col = free_active ? kGizmoActiveColor : kGizmoFreeColor;
  if (is_scale)
    dl->AddRectFilled(ImVec2(pivot.x - kGizmoCenterSize, pivot.y - kGizmoCenterSize),
        ImVec2(pivot.x + kGizmoCenterSize, pivot.y + kGizmoCenterSize), free_col);
  else
    dl->AddCircleFilled(pivot, kGizmoCenterSize, free_col);
}

/// @brief The rotate ring in @p frame's plane, so it is an ellipse on a
///        foreshortened ground.
std::vector<ImVec2> rotate_ring(const gizmo_frame& frame, vec2 pivot) {
  constexpr int kSegments = 48;
  const float radius = kGizmoRotateRadius / frame.view.zoom;
  std::vector<ImVec2> ring;
  ring.reserve(kSegments);
  for (int i = 0; i < kSegments; ++i) {
    const float a = 2.0f * kPi * static_cast<float>(i) / kSegments;
    ring.push_back(frame.screen(pivot + vec2{std::cos(a), std::sin(a)} * radius));
  }
  return ring;
}

/// @param axis_x  The object's x axis, marked by the spoke.
void draw_rotate_gizmo(ImDrawList* dl, const gizmo_frame& frame, vec2 pivot, vec2 axis_x, bool active) {
  ImU32 col = active ? kGizmoActiveColor : kGizmoRotateColor;
  const std::vector<ImVec2> ring = rotate_ring(frame, pivot);
  dl->AddPolyline(ring.data(), static_cast<int>(ring.size()), col, ImDrawFlags_Closed, 2.5f);
  dl->AddLine(frame.screen(pivot), frame.screen(pivot + axis_x * (kGizmoRotateRadius / frame.view.zoom)), col, 2.0f);
}

// ── Hit-testing / drag lifecycle ─────────────────────────────────────────

/// @brief The selected objects a transform applies to: those with a pose, on
///        an unlocked layer and not inside another one (a child follows its
///        parent). The primary (last selected) object comes first.
std::vector<std::pair<object_ref, object*>> transform_targets(context& gs) {
  std::vector<std::pair<object_ref, object*>> candidates;
  for (const object_ref& ref : gs.editor_manager->selected_objects()) {
    object* obj = resolve_object(gs, ref);
    if (obj && !in_locked_layer(*obj) && dynamic_cast<pose_component*>(obj->find_component("PoseComponent"_key)))
      candidates.emplace_back(ref, obj);
  }
  std::vector<std::pair<object_ref, object*>> out;
  for (const auto& candidate : candidates) {
    bool inside = false;
    for (auto ud = std::dynamic_pointer_cast<object_parent>(candidate.second->getUserdata());
         ud && ud->parent && !inside; ud = std::dynamic_pointer_cast<object_parent>(ud->parent->getUserdata()))
      for (const auto& other : candidates)
        inside = inside || other.second == ud->parent;
    if (!inside)
      out.push_back(candidate);
  }
  std::reverse(out.begin(), out.end()); // selection order: primary is last
  return out;
}

/// @brief Keeps @p frame of @p obj for the drag that begins (`held_frame()`).
void hold_frame(gizmo_drag_state& state, const view_2d& base, object& obj, const gizmo_frame& frame) {
  state.frame_stand = frame.view.stand;
  state.frame_lift = frame.view.lift - object_layer_view(base, obj).lift;
  state.frame_shift = frame.shift;
}

/// @brief The frame the drag on @p obj began in, in the current view.
gizmo_frame held_frame(const gizmo_drag_state& state, const view_2d& base, object& obj) {
  gizmo_frame out{object_layer_view(base, obj), state.frame_shift};
  out.view.lift += state.frame_lift;
  out.view.stand = state.frame_stand;
  return out;
}

/// @brief The gizmo as drawn this frame, for hit-testing.
struct shown_gizmo {
  gizmo_frame plane;    ///< Ground moves, rotation and scale.
  gizmo_frame standing; ///< Height, and every move from the side.
  vec2 pivot{};         ///< World position.
  std::vector<gizmo_axis> axes;
};

/// @brief Hit-tests @p tool's gizmo @p shown against @p mouse, and -- if a
///        handle was hit -- fills in @p state to begin dragging it.
void try_begin_gizmo_drag(gizmo_drag_state& state, transform_tool tool,
    const std::vector<std::pair<object_ref, object*>>& targets, bool orbit, const view_2d& base,
    const shown_gizmo& shown, ImVec2 mouse, bool world_axes) {
  auto dist = [](ImVec2 a, ImVec2 b) {
    float dx = a.x - b.x, dy = a.y - b.y;
    return std::sqrt(dx * dx + dy * dy);
  };

  const vec2 pivot_world = shown.pivot;
  gizmo_handle picked = gizmo_handle::none;
  vec2 picked_axis{1.0f, 0.0f};
  if (tool == transform_tool::rotate) {
    const std::vector<ImVec2> ring = rotate_ring(shown.plane, pivot_world);
    for (size_t i = 0; i < ring.size(); ++i) {
      const vec2 a = to_vec(ring[i]), ab = to_vec(ring[(i + 1) % ring.size()]) - a, ap = to_vec(mouse) - a;
      const float t = std::clamp(ap.dot(ab) / std::max(ab.dot(ab), 1e-3f), 0.0f, 1.0f);
      if ((ap - ab * t).length() <= kGizmoRotateHitBand)
        picked = gizmo_handle::rotate;
    }
  } else if (dist(mouse, shown.plane.screen(pivot_world)) <= kGizmoHandleHitRadius) {
    picked = tool == transform_tool::scale ? gizmo_handle::scale_free : gizmo_handle::move_free;
  } else {
    float nearest = kGizmoHandleHitRadius;
    for (const gizmo_axis& axis : shown.axes)
      if (const float d = dist(mouse, axis.tip); d <= nearest) {
        nearest = d;
        picked = axis.handle;
        picked_axis = axis.dir;
      }
  }
  if (picked == gizmo_handle::none)
    return;

  state.targets.clear();
  for (const auto& [ref, obj] : targets) {
    auto* pose = dynamic_cast<pose_component*>(obj->find_component("PoseComponent"_key));
    if (!pose)
      continue;
    gizmo_target t;
    t.ref = ref;
    if (auto parent_ud = std::dynamic_pointer_cast<object_parent>(obj->getUserdata()); parent_ud && parent_ud->parent)
      t.parent_world = parent_ud->parent->world_transform();
    t.start_world = obj->world_transform().apply({0.0f, 0.0f});
    t.start_position = static_cast<vec2>(vec2_field_view((*pose)["position"_key]));
    t.start_rotation = pose->get_as<float>("rotation"_key, 0.0f);
    t.start_scale = static_cast<vec2>(vec2_field_view((*pose)["scale"_key]));
    t.start_z = pose->z();
    if (world_axes) {
      const vec2 own_x = obj->world_transform().apply_vector({1.0f, 0.0f});
      t.swap_scale_axes = std::abs(own_x.x) < std::abs(own_x.y);
    }
    state.targets.push_back(t);
  }
  if (state.targets.empty())
    return;

  const gizmo_frame& frame = picked == gizmo_handle::move_z ? shown.standing : shown.plane;
  vec2 mouse_world = frame.world(mouse);
  vec2 d = mouse_world - pivot_world;

  state.handle = picked;
  state.target = state.targets.front().ref;
  hold_frame(state, base, *targets.front().second, frame);
  state.orbit = orbit;
  state.pivot_world = pivot_world;
  state.axis_dir_world = picked_axis;
  state.start_mouse_world = mouse_world;
  state.start_mouse_angle = std::atan2(d.y, d.x);
  state.start_axis_dist = d.dot(picked_axis);
  state.start_radial_dist = d.length();
}

// ── Bone tool (spec/37_animation_system section 8) ──────────────────────

constexpr float kBoneJointRadius = 7.0f;
constexpr float kBoneHitBand = 6.0f;

pose_component* pose_of_object(object* obj) {
  return obj ? dynamic_cast<pose_component*>(obj->find_component("PoseComponent"_key)) : nullptr;
}

object* parent_of(object& obj) {
  auto ud = std::dynamic_pointer_cast<object_parent>(obj.getUserdata());
  return ud ? ud->parent : nullptr;
}

/// @brief One joint of the shown skeleton; its bone runs from its parent.
struct bone_joint {
  object* obj = nullptr;
  ImVec2 screen{};
  std::optional<ImVec2> parent_screen; ///< Unset for the root joint.
};

/// @brief The skeleton of the primary selection: the subtree of its nearest
///        ancestor with an AnimationComponent, else of its top-level object.
std::vector<bone_joint> collect_bones(context& gs, const object_ref& selection, const view_2d& base) {
  std::vector<bone_joint> out;
  object* selected = resolve_object(gs, selection);
  if (!selected)
    return out;
  object* root = selected;
  while (!root->find_component("AnimationComponent"_key) && parent_of(*root))
    root = parent_of(*root);

  std::function<void(object&, std::optional<ImVec2>)> walk = [&](object& obj, std::optional<ImVec2> from) {
    std::optional<ImVec2> here;
    if (pose_of_object(&obj)) {
      const view_2d view = standing_view(object_view(base, obj), obj);
      here = to_im(view.to_screen(obj.world_transform().apply({0.0f, 0.0f})));
      out.push_back({&obj, *here, from});
    }
    if (auto* children = obj.findField<dynamic_ptr>("children"_key); children && *children)
      (*children)->forEachChild<object>([&](key_t, object& child) { walk(child, here); });
  };
  walk(*root, std::nullopt);
  return out;
}

void draw_bones(ImDrawList* dl, const std::vector<bone_joint>& bones, const object* selected) {
  for (const bone_joint& joint : bones) {
    const ImU32 color = joint.obj == selected ? IM_COL32(255, 200, 60, 255) : IM_COL32(220, 220, 220, 200);
    if (joint.parent_screen) {
      // A tapered bone, wide at the parent.
      const ImVec2 from = *joint.parent_screen;
      const ImVec2 d{joint.screen.x - from.x, joint.screen.y - from.y};
      const float length = std::max(std::sqrt(d.x * d.x + d.y * d.y), 1.0f);
      const ImVec2 n{-d.y / length * 5.0f, d.x / length * 5.0f};
      dl->AddTriangle({from.x + n.x, from.y + n.y}, {from.x - n.x, from.y - n.y}, joint.screen, color, 1.5f);
    }
    dl->AddCircle(joint.screen, kBoneJointRadius * 0.7f, color, 0, 2.0f);
  }
}

/// @brief The joint hit at @p mouse: a joint circle first, else a bone.
const bone_joint* hit_bone(const std::vector<bone_joint>& bones, ImVec2 mouse) {
  const vec2 p = to_vec(mouse);
  for (const bone_joint& joint : bones)
    if ((p - to_vec(joint.screen)).length() <= kBoneJointRadius)
      return &joint;
  for (const bone_joint& joint : bones) {
    if (!joint.parent_screen)
      continue;
    const vec2 a = to_vec(*joint.parent_screen);
    const vec2 ab = to_vec(joint.screen) - a;
    const float t = std::clamp((p - a).dot(ab) / std::max(ab.dot(ab), 1e-3f), 0.0f, 1.0f);
    if ((p - (a + ab * t)).length() <= kBoneHitBand)
      return &joint;
  }
  return nullptr;
}

/// @brief Start dragging @p joint: Alt (or the root joint) moves it, Shift
///        solves two bones, a plain drag rotates its parent, whose art
///        spans the bone; everything below follows rigidly.
void begin_bone_drag(gizmo_drag_state& state, context& gs, key_t scene_name, const bone_joint& joint,
    const view_2d& base) {
  object& child = *joint.obj;
  const bool root_joint = !joint.parent_screen.has_value();
  object* parent = root_joint ? nullptr : parent_of(child);
  object* grandparent = parent ? parent_of(*parent) : nullptr;

  gizmo_handle handle = gizmo_handle::bone_fk;
  if (root_joint && base.pitch == view_pitch::side)
    handle = gizmo_handle::move_free; // across the screen and in height
  else if (root_joint || ImGui::GetIO().KeyAlt)
    handle = gizmo_handle::bone_move;
  else if (ImGui::GetIO().KeyShift && pose_of_object(grandparent))
    handle = gizmo_handle::bone_ik;

  std::vector<object*> moved;
  if (handle == gizmo_handle::bone_move || handle == gizmo_handle::move_free)
    moved = {&child};
  else if (handle == gizmo_handle::bone_fk)
    moved = {parent};
  else
    moved = {grandparent, parent};

  state.targets.clear();
  for (object* obj : moved) {
    pose_component* pose = pose_of_object(obj);
    if (!pose || in_locked_layer(*obj))
      return;
    gizmo_target t;
    t.ref = object_ref{scene_name, obj->id()};
    if (object* above = parent_of(*obj))
      t.parent_world = above->world_transform();
    t.start_world = obj->world_transform().apply({0.0f, 0.0f});
    t.start_position = static_cast<vec2>(vec2_field_view((*pose)["position"_key]));
    t.start_rotation = pose->get_as<float>("rotation"_key, 0.0f);
    t.start_scale = static_cast<vec2>(vec2_field_view((*pose)["scale"_key]));
    t.start_z = pose->z();
    state.targets.push_back(t);
  }
  state.handle = handle;
  state.target = state.targets.front().ref;
  state.bone_child = object_ref{scene_name, child.id()};
  // The plane the joint is drawn in (`collect_bones()`).
  gizmo_frame frame{standing_view(object_view(base, child), child)};
  if (handle == gizmo_handle::move_free && !frame.view.stand)
    frame.view.stand = child.world_transform().apply({0.0f, 0.0f});
  hold_frame(state, base, child, frame);
  state.start_mouse_world = frame.world(ImGui::GetMousePos());
}

void update_bone_drag(gizmo_drag_state& state, context& gs, vec2 mouse_world, bool snap) {
  object* child = resolve_object(gs, state.bone_child);
  pose_component* child_pose = pose_of_object(child);
  object* first = resolve_object(gs, state.targets.front().ref);
  pose_component* first_pose = pose_of_object(first);
  if (!child_pose || !first_pose) {
    state.handle = gizmo_handle::none;
    return;
  }
  const gizmo_target& t = state.targets.front();
  const float step = kRotationSnapDegrees * (kPi / 180.0f);
  auto turned = [&](std::optional<float> angle, float fallback) {
    const float value = angle.value_or(fallback);
    return snap ? snap_to_step(value, step) : value;
  };
  auto position_of = [](pose_component& pose) {
    return static_cast<vec2>(vec2_field_view(pose["position"_key]));
  };

  if (state.handle == gizmo_handle::bone_move) {
    vec2 world = t.start_world + (mouse_world - state.start_mouse_world);
    if (snap)
      world = {snap_to_step(world.x, kGridSize), snap_to_step(world.y, kGridSize)};
    const vec2 local = t.parent_world.inverse().apply(world);
    first_pose->set_position(local.x, local.y);
    return;
  }

  const vec2 target = t.parent_world.inverse().apply(mouse_world);
  if (state.handle == gizmo_handle::bone_fk) {
    const float current = first_pose->get_as<float>("rotation"_key, 0.0f);
    first_pose->set_rotation(turned(
        bone_aim(t.start_position, t.start_scale, position_of(*child_pose), target, current), current));
    return;
  }

  // IK: t is the grandparent, the second target the parent.
  const gizmo_target& mid = state.targets[1];
  pose_component* mid_pose = pose_of_object(resolve_object(gs, mid.ref));
  if (!mid_pose)
    return;
  const vec2 tip_local = position_of(*child_pose);
  const transform2d upper = transform2d::from_trs(t.start_position, t.start_rotation, t.start_scale);
  const transform2d lower =
      transform2d::compose(upper, transform2d::from_trs(mid.start_position, mid.start_rotation, mid.start_scale));
  const auto joint = ik_joint(t.start_position, upper.apply(mid.start_position), lower.apply(tip_local), target);
  if (!joint)
    return;
  const float upper_angle = turned(
      bone_aim(t.start_position, t.start_scale, mid.start_position, *joint, t.start_rotation), t.start_rotation);
  first_pose->set_rotation(upper_angle);
  const transform2d aimed = transform2d::from_trs(t.start_position, upper_angle, t.start_scale);
  mid_pose->set_rotation(turned(bone_aim(mid.start_position, mid.start_scale, tip_local,
                                    aimed.inverse().apply(target), mid.start_rotation),
      mid.start_rotation));
}

/// @brief Applies one frame of an in-progress gizmo drag's live visual
///        feedback: calls the owning `pose_component`'s dedicated setters
///        directly (not `set_field_command`) so the owning `layer`'s
///        quad-tree stays correctly dirty-tracked on every frame of the drag
///        -- see `pose_component.hpp`'s doc comment on why a raw field write
///        wouldn't. This intentionally bypasses `editor_manager` for each
///        individual frame (an undo entry per dragged frame would be
///        useless noise); `commit_gizmo_drag()` records exactly one
///        undo/redo step for the whole drag when the mouse is released.
///
/// Holding Ctrl while dragging snaps the live result to a grid/step
/// (`kGridSize`/`kRotationSnapDegrees`/`kScaleSnapStep` above) -- read
/// directly off `ImGui::GetIO().KeyCtrl` each frame (no new event payload
/// field needed; unlike the Hierarchy window's Table row clicks, this drag
/// already polls raw ImGui mouse state every frame, so a modifier key reads
/// exactly the same way). Move snaps `new_world_pos` (world space, matching
/// `render_grid_overlay()`'s world-space grid lines) *before* converting to
/// the object's local position, so a snapped child of a rotated/scaled
/// parent still visibly lands on a drawn grid line -- snapping the already-
/// converted local position instead would only line up for a top-level
/// (unparented) object.
void update_gizmo_drag(gizmo_drag_state& state, context& gs, const view_2d& base) {
  object* obj = resolve_object(gs, state.target);
  if (!obj || !dynamic_cast<pose_component*>(obj->find_component("PoseComponent"_key))) {
    // The dragged object vanished mid-drag (e.g. removed via the Hierarchy
    // window in the same session) -- abort cleanly rather than dereference
    // a dangling target.
    state.handle = gizmo_handle::none;
    return;
  }

  // The primary object's own layer view: mouse motion converts into that
  // layer's units, so snapping to kGridSize lands on the active layer's grid
  // (spec/25_camera_parallax/DESIGN.md section 5).
  const gizmo_frame frame = held_frame(state, base, *obj);
  const view_2d& view = frame.view;
  vec2 mouse_world = frame.world(ImGui::GetMousePos());
  const bool snap = ImGui::GetIO().KeyCtrl;
  const gizmo_target& primary = state.targets.front();
  const bool single = state.targets.size() == 1;
  auto pose_of = [&](const gizmo_target& t) {
    object* o = resolve_object(gs, t.ref);
    return o ? dynamic_cast<pose_component*>(o->find_component("PoseComponent"_key)) : nullptr;
  };
  auto move_to = [](pose_component& pose, const gizmo_target& t, vec2 world) {
    vec2 local = t.parent_world.inverse().apply(world);
    pose.set_position(local.x, local.y);
  };

  switch (state.handle) {
    case gizmo_handle::bone_fk:
    case gizmo_handle::bone_ik:
    case gizmo_handle::bone_move:
      update_bone_drag(state, gs, mouse_world, snap);
      break;
    case gizmo_handle::move_x:
    case gizmo_handle::move_y:
    case gizmo_handle::move_z:
    case gizmo_handle::move_free: {
      vec2 total = mouse_world - state.start_mouse_world;
      if (state.handle == gizmo_handle::move_z || view.pitch == view_pitch::side) {
        // Screen up is height, screen x a floor direction; depth stays.
        const bool rises = state.handle == gizmo_handle::move_z || state.handle == gizmo_handle::move_free;
        float rise = rises ? -total.y : 0.0f;
        vec2 across =
            state.handle == gizmo_handle::move_z ? vec2{0.0f, 0.0f} : view.unturn_vector({total.x, 0.0f});
        if (snap) {
          if (rises)
            rise = snap_to_step(primary.start_z + rise, view.level_height) - primary.start_z;
          const vec2 to = primary.start_world + across;
          if (across.x != 0.0f)
            across.x = snap_to_step(to.x, kGridSize) - primary.start_world.x;
          if (across.y != 0.0f)
            across.y = snap_to_step(to.y, kGridSize) - primary.start_world.y;
        }
        for (const gizmo_target& t : state.targets)
          if (pose_component* pose = pose_of(t)) {
            move_to(*pose, t, t.start_world + across);
            pose->set_z(t.start_z + rise);
          }
        break;
      }
      vec2 delta =
          state.handle == gizmo_handle::move_free ? total : state.axis_dir_world * total.dot(state.axis_dir_world);
      if (snap) {
        // The primary object lands on the grid; the others keep their offsets.
        vec2 snapped = primary.start_world + delta;
        snapped.x = snap_to_step(snapped.x, kGridSize);
        snapped.y = snap_to_step(snapped.y, kGridSize);
        delta = snapped - primary.start_world;
      }
      for (const gizmo_target& t : state.targets)
        if (pose_component* pose = pose_of(t))
          move_to(*pose, t, t.start_world + delta);
      break;
    }
    case gizmo_handle::rotate: {
      vec2 d = mouse_world - state.pivot_world;
      float turn = std::atan2(d.y, d.x) - state.start_mouse_angle;
      if (snap) {
        // One object snaps its resulting angle, a group the angle turned by.
        const float step = kRotationSnapDegrees * (kPi / 180.0f);
        turn = single ? snap_to_step(primary.start_rotation + turn, step) - primary.start_rotation
                      : snap_to_step(turn, step);
      }
      const float c = std::cos(turn), sn = std::sin(turn);
      for (const gizmo_target& t : state.targets) {
        pose_component* pose = pose_of(t);
        if (!pose)
          continue;
        pose->set_rotation(t.start_rotation + turn);
        if (state.orbit) {
          vec2 off = t.start_world - state.pivot_world;
          move_to(*pose, t, state.pivot_world + vec2{off.x * c - off.y * sn, off.x * sn + off.y * c});
        }
      }
      break;
    }
    case gizmo_handle::scale_x:
    case gizmo_handle::scale_y:
    case gizmo_handle::scale_free: {
      vec2 d = mouse_world - state.pivot_world;
      vec2 ratio{1.0f, 1.0f};
      if (state.handle == gizmo_handle::scale_free) {
        const float r = d.length() / std::max(state.start_radial_dist, 1e-3f);
        ratio = {r, r};
      } else {
        float basis = std::abs(state.start_axis_dist) < 1e-3f ? 1e-3f : state.start_axis_dist;
        const float r = d.dot(state.axis_dir_world) / basis;
        (state.handle == gizmo_handle::scale_x ? ratio.x : ratio.y) = r;
      }
      const bool scales_x = state.handle != gizmo_handle::scale_y;
      const bool scales_y = state.handle != gizmo_handle::scale_x;
      if (snap && !single)
        ratio = {scales_x ? snap_scale(ratio.x) : 1.0f, scales_y ? snap_scale(ratio.y) : 1.0f};
      // The gizmo's axes, for moving objects away from / toward the pivot.
      vec2 ax{1.0f, 0.0f}, ay{0.0f, 1.0f};
      if (state.handle == gizmo_handle::scale_x) {
        ax = state.axis_dir_world;
        ay = {-ax.y, ax.x};
      } else if (state.handle == gizmo_handle::scale_y) {
        ay = state.axis_dir_world;
        ax = {ay.y, -ay.x};
      }
      for (const gizmo_target& t : state.targets) {
        pose_component* pose = pose_of(t);
        if (!pose)
          continue;
        const bool sx = t.swap_scale_axes ? scales_y : scales_x;
        const bool sy = t.swap_scale_axes ? scales_x : scales_y;
        const vec2 own = t.swap_scale_axes ? vec2{ratio.y, ratio.x} : ratio;
        float nsx = sx ? clamp_scale(t.start_scale.x * own.x) : t.start_scale.x;
        float nsy = sy ? clamp_scale(t.start_scale.y * own.y) : t.start_scale.y;
        if (snap && single) {
          nsx = sx ? snap_scale(nsx) : nsx;
          nsy = sy ? snap_scale(nsy) : nsy;
        }
        pose->set_scale(nsx, nsy);
        if (state.orbit) {
          vec2 off = t.start_world - state.pivot_world;
          move_to(*pose, t, state.pivot_world + ax * (off.dot(ax) * ratio.x) + ay * (off.dot(ay) * ratio.y));
        }
      }
      break;
    }
    default:
      break;
  }
}

/// @brief Records one undo/redo step for the drag that just ended, via
///        `call_method_command` targeting `PoseComponent`'s own setters
///        (not `set_field_command` -- see `update_gizmo_drag()`'s doc
///        comment on why). A no-op if the live value never actually moved
///        from its pre-drag value (e.g. a click-release with no drag in
///        between), so a stray click doesn't add a useless undo entry.
void commit_gizmo_drag(gizmo_drag_state& state, context& gs) {
  const gizmo_handle handle = state.handle;
  state.handle = gizmo_handle::none; // reset first: an early return below must not wedge the drag open.
  if (!gs.editor_manager)
    return;

  std::vector<std::unique_ptr<editor_command>> commands;
  for (const gizmo_target& t : state.targets) {
    object* obj = resolve_object(gs, t.ref);
    auto* pose = obj ? dynamic_cast<pose_component*>(obj->find_component("PoseComponent"_key)) : nullptr;
    if (!pose)
      continue;
    auto add = [&](key_t method, dynamic new_params, dynamic old_params) {
      commands.push_back(std::make_unique<call_method_command>(
          t.ref, method, std::move(new_params), method, std::move(old_params), "PoseComponent"_key));
    };
    auto add_pair = [&](key_t method, vec2 now, vec2 before) {
      if (!changed(now.x, before.x) && !changed(now.y, before.y))
        return;
      dynamic new_p, old_p;
      new_p["x"_key] = now.x;
      new_p["y"_key] = now.y;
      old_p["x"_key] = before.x;
      old_p["y"_key] = before.y;
      add(method, std::move(new_p), std::move(old_p));
    };

    if (handle == gizmo_handle::rotate || handle == gizmo_handle::bone_fk || handle == gizmo_handle::bone_ik) {
      const float now = pose->get_as<float>("rotation"_key, 0.0f);
      if (changed(now, t.start_rotation)) {
        dynamic new_p, old_p;
        new_p["radians"_key] = now;
        old_p["radians"_key] = t.start_rotation;
        add("set_rotation"_key, std::move(new_p), std::move(old_p));
      }
    } else if (handle == gizmo_handle::scale_x || handle == gizmo_handle::scale_y ||
        handle == gizmo_handle::scale_free) {
      add_pair("set_scale"_key, static_cast<vec2>(vec2_field_view((*pose)["scale"_key])), t.start_scale);
    }
    if (const vec3 now = pose->position(); changed(now.z, t.start_z)) {
      dynamic new_p, old_p;
      new_p["x"_key] = now.x;
      new_p["y"_key] = now.y;
      new_p["z"_key] = now.z;
      old_p["x"_key] = t.start_position.x;
      old_p["y"_key] = t.start_position.y;
      old_p["z"_key] = t.start_z;
      add("set_position"_key, std::move(new_p), std::move(old_p));
    }
    // Moves, and the orbit of a group rotate/scale.
    add_pair("set_position"_key, static_cast<vec2>(vec2_field_view((*pose)["position"_key])), t.start_position);
  }
  if (commands.empty())
    return;

  // Several changes are one undo step.
  const char* verb = handle == gizmo_handle::rotate ? "Rotate "
      : handle == gizmo_handle::scale_x || handle == gizmo_handle::scale_y || handle == gizmo_handle::scale_free
      ? "Scale "
      : "Move ";
  const bool grouped = commands.size() > 1 &&
      gs.editor_manager->begin_group(verb + std::to_string(state.targets.size()) + " objects");
  for (auto& command : commands)
    gs.editor_manager->execute(gs, std::move(command));
  if (grouped)
    gs.editor_manager->end_group();
}

// ── Rect tool (spec/44_game_ui/DESIGN.md section 11) ────────────────────────

/// @brief Screen distance, in pixels, within which a Rect tool handle is hit.
constexpr float kRectHandleHitRadius = 6.0f;
/// @brief Half the size, in pixels, of a drawn Rect tool handle square.
constexpr float kRectHandleHalf = 3.5f;

/// @brief The selected object the Rect tool edits: the primary selection,
///        when it has a `UiRectComponent`.
object* rect_tool_target(context& gs, ui_rect_component** rc_out = nullptr) {
  auto selection = gs.editor_manager ? gs.editor_manager->current_selection() : std::nullopt;
  object* obj = selection ? resolve_object(gs, *selection) : nullptr;
  auto* rc = obj ? dynamic_cast<ui_rect_component*>(obj->find_component("UiRectComponent"_key)) : nullptr;
  if (rc_out)
    *rc_out = rc;
  return rc ? obj : nullptr;
}

/// @brief The parent @p obj's offsets are measured in (null at top level).
object* rect_parent_of(object& obj) {
  auto ud = std::dynamic_pointer_cast<object_parent>(obj.getUserdata());
  return ud ? ud->parent : nullptr;
}

/// @brief Screen corners (top-left, top-right, bottom-right, bottom-left) of
///        @p rc's last laid-out rect.
std::array<vec2, 4> rect_tool_corners(const view_2d& view, object& obj, const ui_rect_component& rc) {
  const rect r = rc.laid_out_rect();
  const transform2d world = obj.world_transform();
  return {view.to_screen(world.apply({r.min.x, r.min.y})), view.to_screen(world.apply({r.max.x, r.min.y})),
      view.to_screen(world.apply({r.max.x, r.max.y})), view.to_screen(world.apply({r.min.x, r.max.y}))};
}

/// @brief Draws the Rect tool frame: the element's rect with corner and edge
///        handles (the dragged one filled), and its anchors as small diamonds
///        on the parent rect.
void draw_rect_tool(ImDrawList* dl, const view_2d& view, object& obj, const ui_rect_component& rc,
                    ui::rect_handle active) {
  const auto c = rect_tool_corners(view, obj, rc);
  const ImU32 frame = IM_COL32(80, 170, 255, 255);
  ImVec2 pts[4] = {to_im(c[0]), to_im(c[1]), to_im(c[2]), to_im(c[3])};
  dl->AddPolyline(pts, 4, frame, ImDrawFlags_Closed, active == ui::rect_handle::body ? 2.5f : 1.5f);
  auto square = [&](vec2 p, bool hot) {
    const ImVec2 lo{p.x - kRectHandleHalf, p.y - kRectHandleHalf}, hi{p.x + kRectHandleHalf, p.y + kRectHandleHalf};
    dl->AddRectFilled(lo, hi, hot ? frame : IM_COL32(255, 255, 255, 255));
    dl->AddRect(lo, hi, frame);
  };
  static constexpr ui::rect_handle kCorners[4] = {ui::rect_handle::top_left, ui::rect_handle::top_right,
      ui::rect_handle::bottom_right, ui::rect_handle::bottom_left};
  static constexpr ui::rect_handle kEdges[4] = {
      ui::rect_handle::top, ui::rect_handle::right, ui::rect_handle::bottom, ui::rect_handle::left};
  for (int i = 0; i < 4; ++i) {
    square(c[i], active == kCorners[i]);
    square((c[i] + c[(i + 1) % 4]) * 0.5f, active == kEdges[i]);
  }
  object* parent = rect_parent_of(obj);
  const auto parent_rect = ui_parent_rect(obj);
  if (!parent || !parent_rect)
    return;
  const ui::rect_spec spec = rc.spec();
  const transform2d pw = parent->world_transform();
  const vec2 size = parent_rect->max - parent_rect->min;
  for (vec2 a : {spec.anchor_min, vec2{spec.anchor_max.x, spec.anchor_min.y}, spec.anchor_max,
           vec2{spec.anchor_min.x, spec.anchor_max.y}}) {
    const vec2 p = view.to_screen(pw.apply({parent_rect->min.x + size.x * a.x, parent_rect->min.y + size.y * a.y}));
    const float k = 4.0f;
    dl->AddQuadFilled(ImVec2(p.x, p.y - k), ImVec2(p.x + k, p.y), ImVec2(p.x, p.y + k), ImVec2(p.x - k, p.y),
        IM_COL32(255, 255, 255, 200));
  }
}

/// @brief Starts a Rect tool drag when @p mouse is on a handle of the
///        selected UI element. Returns whether it did.
bool try_begin_rect_drag(gizmo_drag_state& state, context& gs, const view_2d& base, ImVec2 mouse) {
  ui_rect_component* rc = nullptr;
  object* obj = rect_tool_target(gs, &rc);
  if (!obj)
    return false;
  const view_2d view = object_view(base, *obj);
  const ui::rect_handle part = ui::hit_rect_handle(rect_tool_corners(view, *obj, *rc), to_vec(mouse), kRectHandleHitRadius);
  if (part == ui::rect_handle::none)
    return false;
  state.handle = gizmo_handle::rect_edit;
  state.target = *gs.editor_manager->current_selection();
  state.rect_part = part;
  state.rect_start = rc->spec();
  object* parent = rect_parent_of(*obj);
  const auto parent_rect = ui_parent_rect(*obj);
  // A parent layout places its children itself, whatever their offsets.
  const bool driven = parent && !rc->ignore_layout() && parent->find_component("UiLayoutComponent"_key);
  const vec2 shown = rc->laid_out_rect().max - rc->laid_out_rect().min;
  for (int axis = 0; axis < 2; ++axis) {
    state.rect_content_start[axis].reset();
    if (parent_rect && !driven && ui::handle_resizes(part, axis) && rc->size_mode(axis) == ui_size_mode::content)
      state.rect_content_start[axis] =
          ui::with_fixed_size(*parent_rect, state.rect_start, axis, axis == 0 ? shown.x : shown.y);
  }
  state.rect_parent_inverse = parent ? parent->world_transform().inverse() : transform2d{};
  state.start_mouse_world = pointer_on(view, to_vec(mouse));
  return true;
}

/// @brief Applies the Rect tool drag to the element live (no undo yet).
void update_rect_drag(gizmo_drag_state& state, context& gs, const view_2d& base) {
  object* obj = resolve_object(gs, state.target);
  auto* rc = obj ? dynamic_cast<ui_rect_component*>(obj->find_component("UiRectComponent"_key)) : nullptr;
  if (!rc) {
    state.handle = gizmo_handle::none;
    return;
  }
  const vec2 now = pointer_on(object_view(base, *obj), to_vec(ImGui::GetMousePos()));
  const vec2 delta = state.rect_parent_inverse.apply_vector(now - state.start_mouse_world);
  ui::rect_spec start = state.rect_start;
  for (int axis = 0; axis < 2; ++axis) {
    const auto& content = state.rect_content_start[axis];
    if (!content)
      continue;
    // Until the mouse moves along it, the axis keeps following its content.
    const bool resized = changed(axis == 0 ? delta.x : delta.y, 0.0f);
    rc->set_size_mode(axis, resized ? ui_size_mode::fixed : ui_size_mode::content);
    if (!resized)
      continue;
    if (axis == 0) {
      start.offset_min.x = content->offset_min.x;
      start.offset_max.x = content->offset_max.x;
    } else {
      start.offset_min.y = content->offset_min.y;
      start.offset_max.y = content->offset_max.y;
    }
  }
  const ui::rect_spec spec = ui::drag_rect_handle(start, state.rect_part, delta, ImGui::GetIO().KeyCtrl);
  rc->set_offsets(spec.offset_min, spec.offset_max);
}

/// @brief Ends the Rect tool drag: the element's offsets, and the size mode
///        of a resized Content axis, become one undo step ("Resize UI
///        rect"/"Move UI rect").
void commit_rect_drag(gizmo_drag_state& state, context& gs) {
  state.handle = gizmo_handle::none;
  object* obj = resolve_object(gs, state.target);
  auto* rc = obj ? dynamic_cast<ui_rect_component*>(obj->find_component("UiRectComponent"_key)) : nullptr;
  if (!rc || !gs.editor_manager)
    return;
  const ui::rect_spec now = rc->spec();
  const ui::rect_spec& start = state.rect_start;
  std::array<bool, 2> now_fixed{};
  for (int axis = 0; axis < 2; ++axis)
    now_fixed[axis] = state.rect_content_start[axis] && rc->size_mode(axis) == ui_size_mode::fixed;
  if (!now_fixed[0] && !now_fixed[1] && !changed(now.offset_min.x, start.offset_min.x) &&
      !changed(now.offset_min.y, start.offset_min.y) &&
      !changed(now.offset_max.x, start.offset_max.x) && !changed(now.offset_max.y, start.offset_max.y))
    return;
  // The commands record the pre-drag values as their undo state.
  rc->set_offsets(start.offset_min, start.offset_max);
  for (int axis = 0; axis < 2; ++axis)
    if (now_fixed[axis])
      rc->set_size_mode(axis, ui_size_mode::content);
  editor_manager& em = *gs.editor_manager;
  const bool grouped = em.begin_group(state.rect_part == ui::rect_handle::body ? "Move UI rect" : "Resize UI rect");
  auto set = [&](key_t name, auto v) {
    dynamic value;
    value[name] = std::move(v);
    em.execute(gs, std::make_unique<set_field_command>(state.target, name, std::move(value), "UiRectComponent"_key));
  };
  set("offset_min"_key, std::vector<float>{now.offset_min.x, now.offset_min.y});
  set("offset_max"_key, std::vector<float>{now.offset_max.x, now.offset_max.y});
  if (now_fixed[0])
    set("size_mode_x"_key, "Fixed"_key);
  if (now_fixed[1])
    set("size_mode_y"_key, "Fixed"_key);
  if (grouped)
    em.end_group();
}

// ── Light gizmo ─────────────────────────────────────────────────────────────
//
// The selected light's own handles, drawn whatever the transform tool is:
// a Point light shows its outer/inner radius and outer/inner angle (the
// Unity 2D point light model), a Directional light its aim and elevation.
// Geometry and drag math are in light_gizmo.hpp; a drag edits the fields
// live and records one undo step on release.

constexpr float kLightHandleHitRadius = 9.0f;
constexpr float kLightHandleSize = 5.5f;
constexpr float kLightMinHandleOffset = 16.0f; ///< Screen px: keeps an inner radius of 0 grabbable.
constexpr float kSunAimLength = 110.0f;        ///< Screen px.
constexpr float kSunElevationRadius = 72.0f;   ///< Screen px.
constexpr float kLightAimSnapDegrees = 15.0f;
constexpr ImU32 kLightOuterColor = IM_COL32(255, 220, 90, 255);
constexpr ImU32 kLightInnerColor = IM_COL32(255, 220, 90, 120);

/// @brief The raw (unclamped) `LightComponent` fields a gizmo drag edits, in
///        the order of `gizmo_drag_state::light_start_raw`.
constexpr const char* kLightRawFields[5] = {"range", "inner_range", "outer_angle", "inner_angle", "elevation"};
constexpr float kLightRawDefaults[5] = {200.0f, 0.0f, 360.0f, 360.0f, 0.0f};

/// @brief The selected object's light the gizmo edits: the primary selection,
///        when it has a Point or Directional `LightComponent` on an unlocked
///        layer, the "Lights" gizmos are shown and the editor is not playing.
object* light_gizmo_target(context& gs, light_component** light_out = nullptr) {
  if (light_out)
    *light_out = nullptr;
  if (!gs.editor_manager || !gs.editor_manager->gizmo_category_visible("Lights") ||
      gs.editor_manager->current_play_state(gs) == editor_manager::play_state::playing)
    return nullptr;
  auto selection = gs.editor_manager->current_selection();
  object* obj = selection ? resolve_object(gs, *selection) : nullptr;
  if (!obj || in_locked_layer(*obj))
    return nullptr;
  auto* light = dynamic_cast<light_component*>(obj->find_component("LightComponent"_key));
  if (!light || (light->light_type().id != "Point"_key.id && light->light_type().id != "Directional"_key.id))
    return nullptr;
  if (light_out)
    *light_out = light;
  return obj;
}

/// @brief The view the light gizmo of @p obj is drawn and dragged in: the
///        floor, or from the side the view plane. There a Point light's stands
///        where it is lit from, at its height above its floor point
///        (spec/55_side_view), a Directional one's at its object.
view_2d light_gizmo_view(const view_2d& base, object& obj, const light_component& light) {
  view_2d view = object_view(base, obj);
  if (view.pitch == view_pitch::side) {
    if (light.light_type() == "Point"_key) {
      const light_placement place = light.placement(obj.world_transform());
      view.lift += place.height;
      view.stand = place.floor;
    } else {
      view.stand = obj.world_transform().apply({0.0f, 0.0f});
    }
  }
  return view;
}

/// @brief The direction the light gizmo of @p obj points in @p view (its
///        `light_gizmo_view()`): from the side, the turned direction the
///        lighting pass uses in the view plane.
vec2 light_forward(const view_2d& view, object& obj) {
  const vec2 forward = safe_normalized(obj.world_transform().apply_vector({0.0f, -1.0f}), {0.0f, -1.0f});
  return view.pitch == view_pitch::side ? view.turn_vector(forward) : forward;
}

spot_shape spot_shape_of(const view_2d& view, object& obj, const light_component& light) {
  const transform2d world = obj.world_transform();
  spot_shape shape;
  shape.center = light.placement(world).floor;
  shape.forward = light_forward(view, obj);
  shape.outer_radius = light.range();
  shape.inner_radius = light.inner_range();
  shape.outer_angle = light.outer_angle();
  shape.inner_angle = light.inner_angle();
  return shape;
}

sun_shape sun_shape_of(const view_2d& view, object& obj, const light_component& light) {
  const transform2d world = obj.world_transform();
  sun_shape shape;
  shape.origin = world.apply({0.0f, 0.0f});
  shape.forward = light_forward(view, obj);
  shape.elevation = std::clamp(light.elevation_radians() * (180.0f / kPi), 0.0f, 90.0f);
  return shape;
}

/// @brief The part of the circle arc around @p center (world units) from
///        @p from_deg to @p to_deg off @p forward, as screen points.
void arc_points(std::vector<ImVec2>& out, const view_2d& view, vec2 center, vec2 forward, float radius, float from_deg,
    float to_deg) {
  const int segments = std::max(8, static_cast<int>(std::abs(to_deg - from_deg) / 6.0f));
  for (int i = 0; i <= segments; ++i) {
    const float a = (from_deg + (to_deg - from_deg) * float(i) / float(segments)) * (kPi / 180.0f);
    const float c = std::cos(a), sn = std::sin(a);
    const vec2 dir{forward.x * c - forward.y * sn, forward.x * sn + forward.y * c};
    out.push_back(to_im(view.to_screen(center + dir * radius)));
  }
}

void draw_light_handle(ImDrawList* dl, ImVec2 at, ImU32 color, bool active) {
  dl->AddCircleFilled(at, kLightHandleSize, active ? kGizmoActiveColor : IM_COL32(255, 255, 255, 255));
  dl->AddCircle(at, kLightHandleSize, color, 0, 2.0f);
}

/// @brief Draws a Point light's cone/circles and handles. A full-circle light
///        (angle 360) shows both radii as circles.
void draw_spot_gizmo(ImDrawList* dl, const view_2d& view, const spot_shape& s, light_part active) {
  const float min_offset = kLightMinHandleOffset / view.zoom;
  std::vector<ImVec2> pts;
  auto polyline = [&](ImU32 color, float thickness) {
    dl->AddPolyline(pts.data(), static_cast<int>(pts.size()), color, ImDrawFlags_None, thickness);
    pts.clear();
  };
  auto line = [&](vec2 from, vec2 to, ImU32 color) {
    dl->AddLine(to_im(view.to_screen(from)), to_im(view.to_screen(to)), color, 1.5f);
  };
  const bool spot = s.outer_angle < 359.99f;
  const float half_outer = s.outer_angle * 0.5f;
  const float half_inner = s.inner_angle * 0.5f;
  const float inner_radius = std::min(s.inner_radius, s.outer_radius);
  if (!spot) {
    arc_points(pts, view, s.center, s.forward, s.outer_radius, 0.0f, 360.0f);
    polyline(kLightOuterColor, 2.0f);
    if (inner_radius > 0.0f) {
      arc_points(pts, view, s.center, s.forward, inner_radius, 0.0f, 360.0f);
      polyline(kLightInnerColor, 1.5f);
    }
  } else {
    arc_points(pts, view, s.center, s.forward, s.outer_radius, -half_outer, half_outer);
    polyline(kLightOuterColor, 2.0f);
    if (inner_radius > 0.0f) {
      arc_points(pts, view, s.center, s.forward, inner_radius, -half_outer, half_outer);
      polyline(kLightInnerColor, 1.5f);
    }
    for (float side : {-1.0f, 1.0f}) {
      const float radians = side * half_outer * (kPi / 180.0f);
      const vec2 edge{s.forward.x * std::cos(radians) - s.forward.y * std::sin(radians),
          s.forward.x * std::sin(radians) + s.forward.y * std::cos(radians)};
      line(s.center, s.center + edge * s.outer_radius, kLightOuterColor);
      const float inner_radians = side * half_inner * (kPi / 180.0f);
      const vec2 inner_edge{s.forward.x * std::cos(inner_radians) - s.forward.y * std::sin(inner_radians),
          s.forward.x * std::sin(inner_radians) + s.forward.y * std::cos(inner_radians)};
      line(s.center, s.center + inner_edge * s.outer_radius, kLightInnerColor);
    }
  }
  for (light_part part : {light_part::outer_radius, light_part::inner_radius, light_part::outer_angle, light_part::inner_angle})
    draw_light_handle(dl, to_im(view.to_screen(spot_handle_world(s, part, min_offset))),
        part == light_part::outer_radius || part == light_part::outer_angle ? kLightOuterColor : kLightInnerColor,
        active == part);
}

/// @brief Draws a Directional light's aim arrow and elevation arc.
void draw_sun_gizmo(ImDrawList* dl, const view_2d& view, const sun_shape& s, light_part active) {
  const ImVec2 origin = to_im(view.to_screen(s.origin));
  const ImVec2 tip = to_im(view.to_screen(sun_aim_world(s, kSunAimLength / view.zoom)));
  dl->AddLine(origin, tip, kLightOuterColor, 2.5f);
  std::vector<ImVec2> pts;
  arc_points(pts, view, s.origin, s.forward, kSunElevationRadius / view.zoom, 0.0f, 90.0f);
  dl->AddPolyline(pts.data(), static_cast<int>(pts.size()), kLightInnerColor, ImDrawFlags_None, 1.5f);
  const ImVec2 elevation = to_im(view.to_screen(sun_elevation_world(s, kSunElevationRadius / view.zoom)));
  dl->AddLine(origin, elevation, kLightInnerColor, 1.5f);
  draw_light_handle(dl, tip, kLightOuterColor, active == light_part::aim);
  draw_light_handle(dl, elevation, kLightInnerColor, active == light_part::elevation);
  char label[32];
  std::snprintf(label, sizeof(label), "%.0f deg", s.elevation);
  dl->AddText(ImVec2(elevation.x + 9.0f, elevation.y - 7.0f), kLightOuterColor, label);
}

/// @brief The selected viewer's gizmo (spec/52_visibility 5.4): its range and
///        field of view, the near radius, and what it sees past the
///        occluders of its layer.
void draw_viewer_gizmo(ImDrawList* dl, const view_2d& view, layer& lyr, object& obj, const vision_component& viewer) {
  constexpr ImU32 kRangeColor = IM_COL32(120, 200, 255, 255);
  constexpr ImU32 kSeenColor = IM_COL32(120, 200, 255, 50);
  constexpr int kSegments = 96;
  vec2 offset{0.0f, 0.0f};
  if (const auto* pose = dynamic_cast<const pose_component*>(obj.find_component("PoseComponent"_key)))
    offset = pose->sort_offset();
  const transform2d world = obj.world_transform();
  const vec2 at = world.apply(offset);
  const vec2 forward = safe_normalized(world.apply_vector({0.0f, -1.0f}), {0.0f, -1.0f});
  const float range = std::max(viewer.range(), 1.0f);
  const float fov = viewer.fov() * 0.017453292519943295f;
  const float heading = std::atan2(forward.y, forward.x);

  std::vector<occlusion::edge> edges;
  gather_occluder_edges(lyr, rect{{at.x - range, at.y - range}, {at.x + range, at.y + range}}, edges);
  std::vector<occlusion::texel> row;
  if (!edges.empty())
    row = occlusion::build_point_row(edges, at, viewer.occlusion_mask(), 1.0f, 1024);

  std::vector<ImVec2> outline;
  outline.reserve(kSegments + 1);
  const ImVec2 centre = to_im(view.to_screen(at));
  ImVec2 previous{};
  for (int i = 0; i <= kSegments; ++i) {
    const float a = heading - fov * 0.5f + fov * static_cast<float>(i) / kSegments;
    const vec2 dir{std::cos(a), std::sin(a)};
    outline.push_back(to_im(view.to_screen(at + dir * range)));
    // How far the ray gets: the farthest point still in sight.
    float low = 0.0f, high = range;
    if (!row.empty()) {
      for (int step = 0; step < 10; ++step) {
        const float mid = (low + high) * 0.5f;
        (occlusion::point_visibility(row, at, at + dir * mid, 1.0f) >= 0.5f ? low : high) = mid;
      }
    } else {
      low = range;
    }
    const ImVec2 seen = to_im(view.to_screen(at + dir * low));
    if (i > 0)
      dl->AddTriangleFilled(centre, previous, seen, kSeenColor);
    previous = seen;
  }
  dl->AddPolyline(outline.data(), static_cast<int>(outline.size()), kRangeColor, ImDrawFlags_None, 1.5f);
  if (viewer.fov() < 360.0f) {
    dl->AddLine(centre, outline.front(), kRangeColor, 1.5f);
    dl->AddLine(centre, outline.back(), kRangeColor, 1.5f);
  }
  if (viewer.near_radius() > 0.0f) {
    outline.clear();
    arc_points(outline, view, at, forward, viewer.near_radius(), 0.0f, 360.0f);
    dl->AddPolyline(outline.data(), static_cast<int>(outline.size()), kRangeColor, ImDrawFlags_None, 1.0f);
  }
}

/// @brief Starts a light gizmo drag when @p mouse is on a handle of the
///        selected light. Returns whether it did.
bool try_begin_light_drag(gizmo_drag_state& state, context& gs, const view_2d& base, ImVec2 mouse) {
  light_component* light = nullptr;
  object* obj = light_gizmo_target(gs, &light);
  if (!obj)
    return false;
  const view_2d view = light_gizmo_view(base, *obj, *light);
  const bool directional = light->light_type() == "Directional"_key;
  const spot_shape spot = directional ? spot_shape{} : spot_shape_of(view, *obj, *light);
  const sun_shape sun = directional ? sun_shape_of(view, *obj, *light) : sun_shape{};
  auto near_handle = [&](vec2 world) {
    const vec2 screen = view.to_screen(world);
    return std::hypot(screen.x - mouse.x, screen.y - mouse.y) <= kLightHandleHitRadius;
  };
  light_part picked = light_part::none;
  if (directional) {
    if (near_handle(sun_aim_world(sun, kSunAimLength / view.zoom)))
      picked = light_part::aim;
    else if (near_handle(sun_elevation_world(sun, kSunElevationRadius / view.zoom)))
      picked = light_part::elevation;
  } else {
    for (light_part part : {light_part::outer_radius, light_part::inner_radius, light_part::outer_angle, light_part::inner_angle})
      if (picked == light_part::none && near_handle(spot_handle_world(spot, part, kLightMinHandleOffset / view.zoom)))
        picked = part;
  }
  if (picked == light_part::none)
    return false;
  state.handle = gizmo_handle::light_edit;
  state.target = *gs.editor_manager->current_selection();
  state.light_handle = picked;
  state.spot_start = spot;
  state.sun_start = sun;
  for (int i = 0; i < 5; ++i)
    state.light_start_raw[i] = light->get_as<float>(key_t{kLightRawFields[i]}, kLightRawDefaults[i]);
  auto* pose = dynamic_cast<pose_component*>(obj->find_component("PoseComponent"_key));
  state.light_start_rotation = pose ? pose->get_as<float>("rotation"_key, 0.0f) : 0.0f;
  state.start_mouse_world = pointer_on(view, to_vec(mouse));
  return true;
}

/// @brief Applies the light gizmo drag to the light live (no undo yet).
void update_light_drag(gizmo_drag_state& state, context& gs, const view_2d& base) {
  object* obj = resolve_object(gs, state.target);
  auto* light = obj ? dynamic_cast<light_component*>(obj->find_component("LightComponent"_key)) : nullptr;
  if (!light) {
    state.handle = gizmo_handle::none;
    return;
  }
  const vec2 mouse = pointer_on(light_gizmo_view(base, *obj, *light), to_vec(ImGui::GetMousePos()));
  const bool snap = ImGui::GetIO().KeyCtrl;
  auto set = [&](const char* name, float value) { (*light)[key_t{name}] = value; };
  switch (state.light_handle) {
    case light_part::outer_radius:
    case light_part::inner_radius:
    case light_part::outer_angle:
    case light_part::inner_angle: {
      const spot_shape now = drag_spot_part(state.spot_start, state.light_handle, state.start_mouse_world, mouse, snap);
      set("range", now.outer_radius);
      set("inner_range", now.inner_radius);
      set("outer_angle", now.outer_angle);
      set("inner_angle", now.inner_angle);
      break;
    }
    case light_part::elevation:
      set("elevation", drag_sun_elevation(state.sun_start, mouse, snap));
      break;
    case light_part::aim: {
      float turn = sun_aim_turn(state.sun_start.origin, state.start_mouse_world, mouse);
      if (snap) {
        const float step = kLightAimSnapDegrees * (kPi / 180.0f);
        turn = snap_to_step(state.light_start_rotation + turn, step) - state.light_start_rotation;
      }
      if (auto* pose = dynamic_cast<pose_component*>(obj->find_component("PoseComponent"_key)))
        pose->set_rotation(state.light_start_rotation + turn);
      break;
    }
    case light_part::none:
      break;
  }
}

/// @brief Ends the light gizmo drag: the edited fields (or the rotation of an
///        aimed Directional light) become one undo step.
void commit_light_drag(gizmo_drag_state& state, context& gs) {
  state.handle = gizmo_handle::none;
  object* obj = resolve_object(gs, state.target);
  auto* light = obj ? dynamic_cast<light_component*>(obj->find_component("LightComponent"_key)) : nullptr;
  if (!light || !gs.editor_manager)
    return;
  editor_manager& em = *gs.editor_manager;

  if (state.light_handle == light_part::aim) {
    auto* pose = dynamic_cast<pose_component*>(obj->find_component("PoseComponent"_key));
    if (!pose)
      return;
    const float now = pose->get_as<float>("rotation"_key, 0.0f);
    if (!changed(now, state.light_start_rotation))
      return;
    dynamic new_p, old_p;
    new_p["radians"_key] = now;
    old_p["radians"_key] = state.light_start_rotation;
    em.execute(gs,
        std::make_unique<call_method_command>(state.target, "set_rotation"_key, std::move(new_p), "set_rotation"_key,
            std::move(old_p), "PoseComponent"_key));
    return;
  }

  float now[5];
  for (int i = 0; i < 5; ++i)
    now[i] = light->get_as<float>(key_t{kLightRawFields[i]}, kLightRawDefaults[i]);
  bool any = false;
  for (int i = 0; i < 5; ++i)
    any = any || changed(now[i], state.light_start_raw[i]);
  if (!any)
    return;
  // The commands record the pre-drag values as their undo state.
  for (int i = 0; i < 5; ++i)
    (*light)[key_t{kLightRawFields[i]}] = state.light_start_raw[i];
  const bool grouped = em.begin_group("Edit light");
  for (int i = 0; i < 5; ++i) {
    if (!changed(now[i], state.light_start_raw[i]))
      continue;
    dynamic value;
    value[key_t{kLightRawFields[i]}] = now[i];
    em.execute(gs,
        std::make_unique<set_field_command>(state.target, key_t{kLightRawFields[i]}, std::move(value), "LightComponent"_key));
  }
  if (grouped)
    em.end_group();
}

// ── Click-to-select ──────────────────────────────────────────────────────

/// @brief A click on the object @p ref: Ctrl or Shift adds it to / removes it
///        from the selection; a plain click selects just it, unless it is
///        already part of the selection (which is then kept).
void click_select(context& gs, const object_ref& ref) {
  const ImGuiIO& io = ImGui::GetIO();
  if (io.KeyCtrl || io.KeyShift)
    gs.editor_manager->toggle_selection(ref);
  else if (!gs.editor_manager->is_selected(ref))
    gs.editor_manager->select(ref);
}
#endif // GENIE_PLAYER_ONLY

/// @brief Alpha below this (in [0,1], after multiplying by the mesh's
///        tint alpha) counts as "transparent" for click-to-select purposes
///        -- matching values are treated as fully see-through rather than
///        requiring exact zero, so near-transparent antialiased edge texels
///        don't register as a hit.
constexpr float kAlphaPickThreshold = 0.01f;

/// @brief CPU-side decode of one image, kept only for `sample_texture_alpha()`.
///        Deliberately separate from the GPU texture cache
///        (`texture_asset`/`imgui_renderer::get_or_load_texture()`): every
///        existing decode path (`texture_asset::load_contents()`,
///        `sdl3_gpu_renderer.cpp`, wish's `web_renderer.cpp`) decodes via
///        stb_image and immediately frees the pixels once uploaded to the
///        GPU, so no raw pixel data is reachable from any of those for an
///        already-loaded texture -- picking needs its own decode.
struct decoded_image {
  int width = 0;
  int height = 0;
  std::vector<unsigned char> pixels; // RGBA8, row-major, top-left origin.
};

/// @brief Decodes (and caches, keyed by resolved path) the image at @p path
///        and samples its alpha channel at normalized UV (@p u, @p v) --
///        (0,0) is the top-left texel, the same convention the scene draw
///        loop's `AddImageQuad()` UVs already use, so no Y-flip is needed.
///        The whole lookup-or-decode-then-sample sequence runs under one
///        `wlock()` so concurrent callers can't race on inserting the same
///        path twice; nothing that outlives the lock (pointer/reference) is
///        returned.
/// @return The sampled alpha in [0,1], or `std::nullopt` if @p path doesn't
///         resolve to a decodable image. A failed decode is cached as a
///         zero-size `decoded_image` so a bad path isn't re-decoded on every
///         click.
std::optional<float> sample_texture_alpha(const std::string& path, const wish::context& s, float u, float v) {
  static bison::synchronized<std::unordered_map<std::string, decoded_image>> cache;
  auto lock = cache.wlock();
  auto it = lock->find(path);
  if (it == lock->end()) {
    decoded_image img;
    auto full_path =
        wish::file_service::resolve_or_fetch(path, s.resource_dir, s.allow_absolute_paths, s.allow_url_fetch,
            image_extensions());
    if (!full_path.empty()) {
      auto data = vfs::read_all(full_path);
      if (data && !data->empty()) {
        int w = 0, h = 0, channels = 0;
        unsigned char* pixels = stbi_load_from_memory(reinterpret_cast<const unsigned char*>(data->data()),
            static_cast<int>(data->size()), &w, &h, &channels, 4);
        if (pixels) {
          img.width = w;
          img.height = h;
          img.pixels.assign(pixels, pixels + (static_cast<size_t>(w) * static_cast<size_t>(h) * 4));
          stbi_image_free(pixels);
        }
      }
    }
    it = lock->emplace(path, std::move(img)).first;
  }
  const decoded_image& img = it->second;
  if (img.width <= 0 || img.height <= 0)
    return std::nullopt;
  int px = std::clamp(static_cast<int>(u * static_cast<float>(img.width)), 0, img.width - 1);
  int py = std::clamp(static_cast<int>(v * static_cast<float>(img.height)), 0, img.height - 1);
  size_t idx = (static_cast<size_t>(py) * static_cast<size_t>(img.width) + static_cast<size_t>(px)) * 4;
  return static_cast<float>(img.pixels[idx + 3]) / 255.0f;
}

/// @brief Whether @p obj's mesh cell counts as a "hit" at @p local_point for
///        click-to-select purposes, factoring in the rendered pixel's
///        transparency (spec/09_editor/DESIGN.md's "Click-to-select and
///        alpha-aware picking" section). If @p obj's mesh shows no image
///        (its own or an animation frame, spec/42_sprite_surface), there's
///        nothing to sample -- picking falls back to mesh-footprint-only behavior (`true`,
///        i.e. solid) rather than rejecting the object, since requiring a
///        texture would silently make every untextured object unselectable.
///        Otherwise computes the same UV the draw loop would render at this
///        cell/point, samples the decoded texture's alpha there, multiplies by
///        the tint alpha (mirrors the draw loop's alpha blend: `final_alpha =
///        texture_alpha * tint_alpha`), and compares against
///        `kAlphaPickThreshold`. @p view is the layer's.
bool object_passes_alpha_test(
    context& gs, object& obj, sprite_component& mesh, const view_2d& view, int cell_index, vec2 local_point) {
  if (!gs.asset_manager)
    return true;

  // The mesh's current image (an animation frame or its own "image"),
  // like the draw loop (resolve_surface() in render_viewport_deferred()) --
  // picking samples whatever is actually on screen this frame.
  const shown_sprite_image shown = shown_image(obj, mesh, gs.asset_manager.get(), &view);
  if (!shown)
    return true;
  const atlas_image_entry* entry = shown.entry;
  const float tint_a = mesh.color().a;
  std::string path = atlas_page_relative_path(*shown.atlas_path, atlas_channel::Albedo, entry->page);
  if (path.empty())
    return true;
  if (mesh.uses_pieces())
    return true; // sliced/tiled/filled: picked by the piece's box

  int32_t cols = mesh.grid_cols();
  int32_t rows = mesh.grid_rows();
  cols = cols > 0 ? cols : 1;
  rows = rows > 0 ? rows : 1;
  int col = cell_index % cols;
  int row = cell_index / cols;

  rect local = shown.place(mesh.local_cell_rect(cell_index));
  float cell_w = local.max.x - local.min.x;
  float cell_h = local.max.y - local.min.y;
  float t_x = cell_w != 0.0f ? std::clamp((local_point.x - local.min.x) / cell_w, 0.0f, 1.0f) : 0.0f;
  float t_y = cell_h != 0.0f ? std::clamp((local_point.y - local.min.y) / cell_h, 0.0f, 1.0f) : 0.0f;
  if (shown.mirrored)
    t_x = 1.0f - t_x;
  float cell_u = (static_cast<float>(col) + t_x) / static_cast<float>(cols);
  float cell_v = (static_cast<float>(row) + t_y) / static_cast<float>(rows);
  // Grid cells subdivide *within* the atlas image's own UV sub-rect, not
  // the full [0,1] page range -- same lerp the draw loops use.
  float u = entry->uv.min.x + cell_u * (entry->uv.max.x - entry->uv.min.x);
  float v = entry->uv.min.y + cell_v * (entry->uv.max.y - entry->uv.min.y);

  auto texel_alpha = sample_texture_alpha(path, gs, u, v);
  if (!texel_alpha)
    return true; // Unresolvable/undecodable texture -- fall back to mesh-only picking.
  return (*texel_alpha) * tint_a > kAlphaPickThreshold;
}

/// @brief Whether tile image @p image (local rect @p local_rect) of
///        @p map is solid at @p local_point: samples the decoded atlas page
///        alpha times the map tint's alpha, like `object_passes_alpha_test()`
///        (spec/30_tilemaps/DESIGN.md section 4.4). Undecodable pages count
///        as solid.
bool tile_passes_alpha_test(
    context& gs, tilemap_component& map, int32_t image, const rect& local_rect, vec2 local_point) {
  atlas_asset* atlas = map.cached_atlas();
  tileset_asset* ts = map.cached_tileset();
  if (!atlas || !ts)
    return true;
  if (image < 0 || image >= atlas->image_count())
    return true;
  const atlas_image_entry* entry = &atlas->image(image);
  std::string path = atlas_page_relative_path(ts->definition().atlas, atlas_channel::Albedo, entry->page);
  float w = local_rect.max.x - local_rect.min.x;
  float h = local_rect.max.y - local_rect.min.y;
  float tx = w != 0.0f ? std::clamp((local_point.x - local_rect.min.x) / w, 0.0f, 1.0f) : 0.0f;
  float ty = h != 0.0f ? std::clamp((local_point.y - local_rect.min.y) / h, 0.0f, 1.0f) : 0.0f;
  float u = entry->uv.min.x + tx * (entry->uv.max.x - entry->uv.min.x);
  float v = entry->uv.min.y + ty * (entry->uv.max.y - entry->uv.min.y);
  auto alpha = sample_texture_alpha(path, gs, u, v);
  if (!alpha)
    return true;
  return (*alpha) * map.color().a > kAlphaPickThreshold;
}

/// @brief Finds the object drawn at screen point @p screen_point,
///        the same "which object is under the cursor" query a real editor's
///        viewport click needs. Walks every visible layer's mesh cells the
///        quad-tree returns for a zero-size (point) query rect -- the point
///        converted into each layer's own coordinates with that layer's
///        `layer_view()` of @p base (spec/25_camera_parallax/DESIGN.md
///        section 5), so a parallax layer is hit where it is drawn -- the
///        established "a point is a zero-size rect" convention
///        (`src/math/rect.hpp`'s `contains_batch()` doc comment) -- then,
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
/// @return The winning object, or `nullptr` if nothing solid is under the
///         point.
object* find_object_at_point(context& gs, scene& sc, const view_2d& base, vec2 screen_point,
                             const std::function<bool(object&)>& accept = {},
                             vec2* hit_layer_point = nullptr) {
  struct candidate {
    object* obj;
    sprite_component* mesh;
    int cell_index;
    vec2 local_point;
    bool is_text = false; ///< Text boxes are solid: no alpha test.
    vec2 layer_point{};   ///< The point in the candidate's layer coordinates.
    int layer_rank = 0;   ///< Layer draw position: larger is in front.
    int sort_pos = 0;     ///< Draw position inside its layer.
    int sub_pos = 0;      ///< Order among one entry's walls; 0 for the rest.
    bool is_wall = false; ///< A wall face: its drawn quad is solid.
    tilemap_component* map = nullptr; ///< A tile hit (spec/30_tilemaps).
    int32_t tile_image = -1;          ///< The tile's atlas image.
    rect tile_rect{};                 ///< The tile's local image rect.
    layer* lyr = nullptr;             ///< A sprite's layer.
  };
  std::vector<candidate> candidates;
  std::unordered_map<const layer*, int> layer_ranks;

  // Objects are raised by their height (spec/55_side_view).
  const float level_height = sc.cell_size();
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    if (!lyr.visible())
      return;
    const int layer_rank = static_cast<int>(layer_ranks.size());
    layer_ranks.emplace(&lyr, layer_rank);
    view_2d lview = layer_view(base, lyr);
    const float layer_lift = lview.lift;
    const vec2 world_point = lview.to_world(screen_point);
    // Local points are found through the objects' view-space transforms
    // (spec/53_view_directions 3.1), as they are drawn.
    view_2d north = lview.facing_north();
    const vec2 view_point = north.to_world(screen_point);
    // Under perspective or in a turned view an upright object is drawn away
    // from its ground point, so every object that could cover the point is a
    // candidate (spec/49 3.7).
    const bool tilted = !lview.is_identity() || level_height > 0.0f;
    int walls_found = 0;
    // A wall is hit where its quad is drawn (spec/53_view_directions 3.7).
    auto add_wall_candidate = [&](object& owner, tilemap_component& map, const wall_draw& w, int pos) {
      const vec2 a = lview.turn(w.left), b = lview.turn(w.right);
      if (!w.flat() && !face_in_sight(lview, a, b, w.bottom, w.top))
        return;
      auto at = [&](vec2 g, float z) { return north.to_screen_raised(g, {g.x, g.y - z}); };
      vec2 quad[4] = {at(a, w.top), at(b, w.top), at(b, w.bottom), at(a, w.bottom)};
      if (w.flat())
        for (int i = 0; i < 4; ++i)
          quad[i] = at(lview.turn(w.ground[i]), w.heights[i]);
      int left = 0, right = 0;
      for (int i = 0; i < 4; ++i) {
        const vec2 edge = quad[(i + 1) % 4] - quad[i], to = screen_point - quad[i];
        const float cross = edge.x * to.y - edge.y * to.x;
        left += cross < 0.0f;
        right += cross > 0.0f;
      }
      if (left && right)
        return;
      candidate c{&owner, nullptr, 0, world_point, false, world_point, layer_rank, pos};
      c.map = &map;
      c.is_wall = true;
      c.sub_pos = ++walls_found;
      candidates.push_back(std::move(c));
    };
    rect point_rect = tilted ? lview.visible_rect() : rect{world_point, world_point};
    if (is_diagonal(lview.heading)) {
      // Cards standing below the screen reach up into it, as when drawing.
      const float margin = kTurnedCullMargin / lview.ground_squash();
      point_rect = {point_rect.min - vec2{margin, margin}, point_rect.max + vec2{margin, margin}};
    }
    if (gs.asset_manager)
      sync_tilemap_geometry(lyr, *gs.asset_manager);
    point_rect = lyr.cull_rect(lview, point_rect);
    std::vector<mesh_cell_ref> cells = lyr.query(point_rect);
    tilemap_visibility tile_vis;
    expand_tilemap_cells(lyr, cells, point_rect, tile_vis, face_view_of(lview));
    // sort_cells() is a total order, so sorting only the hit cells gives
    // their relative draw order.
    std::optional<float> side_eye;
    if (lview.pitch == view_pitch::side && level_height > 0.0f)
      side_eye = (lview.horizon - lview.lift) / level_height;
    sort_cells(lyr, cells, lview.heading, lview.camera, side_eye);
    for (size_t pos = 0; pos < cells.size(); ++pos) {
      const mesh_cell_ref& cell = cells[pos];
      object* obj = cell.obj;
      if (lview.near_row && !obj->find_component("TilemapComponent"_key) &&
          lview.in_front(obj->world_transform().apply(object_floor_offset(*obj))))
        continue;
      if (lview.level_height > 0.0f) {
        lview.lift = layer_lift + placed_height(*obj);
        north = lview.facing_north();
      }
      if (cell.cell_index == kTilemapWallCell) {
        if (auto* map = dynamic_cast<tilemap_component*>(obj->find_component("TilemapComponent"_key)))
          for (const wall_draw& w : wall_at(*map, {cell.tile_x, cell.tile_y},
                   {static_cast<tile_face>(cell.face), cell.level}, 0.0))
            add_wall_candidate(*obj, *map, w, static_cast<int>(pos));
        continue;
      }
      if (cell.cell_index == kTilemapCell || cell.cell_index == kTilemapTileCell) {
        auto* map = dynamic_cast<tilemap_component*>(obj->find_component("TilemapComponent"_key));
        if (!map)
          continue;
        const transform2d world = map->world_transform();
        float det = world.m00 * world.m11 - world.m01 * world.m10;
        if (std::abs(det) < 1e-8f)
          continue;
        const vec2 local_point = lview.view_transform(world, false).inverse().apply(view_point);
        // A flat map is ground: its tiles are found at the ground point.
        const rect tile_rect_query = tilted && map->flat_on_ground() ? rect{world_point, world_point} : point_rect;
        auto tiles = cell.cell_index == kTilemapCell
            ? visible_tiles(*map, tile_vis[obj], tile_rect_query, 0.0, face_view_of(lview))
            : tile_at(*map, {cell.tile_x, cell.tile_y}, 0.0, lview.heading);
        // Tiles later in draw order are in front: each is a candidate at
        // its own position, the frontmost tried first below.
        for (size_t t = 0; t < tiles.size(); ++t) {
          // An upright map's tile is a billboard standing on its cell's
          // bottom edge: invert it about its own feet (spec/49 3.4).
          vec2 tile_point = local_point;
          if (tilted && !map->flat_on_ground()) {
            const vec2 pivot = object_floor_offset(*obj); // shared floor of a stack
            const vec2 floor = tile_floor_point(*map, tiles[t].cell, lview.heading) + pivot;
            const transform2d turned = lview.view_transform(world, true, floor);
            tile_point = turned.inverse().apply(north.to_world_upright(turned.apply(floor), screen_point));
          }
          if (!tiles[t].local.contains(tile_point))
            continue;
          candidate c{obj, nullptr, 0, tile_point, false, world_point, layer_rank, static_cast<int>(pos)};
          c.map = map;
          c.tile_image = tiles[t].image;
          c.tile_rect = tiles[t].local;
          // Keep the in-map order below the next sort entry.
          c.sort_pos = static_cast<int>(pos);
          candidates.push_back(std::move(c));
        }
        // A map with one sort entry draws its walls over its floor.
        if (cell.cell_index == kTilemapCell && map->has_structure()) {
          std::vector<wall_draw> walls = visible_walls(*map, tile_vis[obj], 0.0, face_view_of(lview));
          order_walls(*map, walls, lview.heading, lview.camera);
          for (const wall_draw& w : walls)
            add_wall_candidate(*obj, *map, w, static_cast<int>(pos));
        }
        continue;
      }
      auto* mesh = dynamic_cast<sprite_component*>(obj->find_component("SpriteComponent"_key));
      if (!mesh)
        continue;

      transform2d world = obj->world_transform();
      float det = world.m00 * world.m11 - world.m01 * world.m10;
      if (std::abs(det) < 1e-8f)
        continue; // Degenerate (zero-scale) transform -- nothing to hit-test against.
      const vec2 floor = object_floor_offset(*obj);
      const transform2d turned = lview.view_transform(world, !mesh->flat_on_ground(), floor);
      const transform2d inv_turned = turned.inverse();
      vec2 local_point = inv_turned.apply(view_point);
      if (lview.needs_upright() && !mesh->flat_on_ground())
        local_point = inv_turned.apply(north.to_world_upright(turned.apply(floor), screen_point));
      const shown_sprite_image shown = shown_image(*obj, *mesh, gs.asset_manager.get(), &lview);
      if (!shown.place(mesh->local_cell_rect(cell.cell_index)).contains(local_point))
        continue;

      candidate c{obj, mesh, cell.cell_index, local_point, false, world_point, layer_rank, static_cast<int>(pos)};
      c.lyr = &lyr;
      candidates.push_back(std::move(c));
    }
  });

  // Text components have no mesh cells (so no quad-tree entries): test every
  // text box directly against the point.
  sc.for_each_component<text_component>("TextComponent"_key, [&](layer& lyr, object& obj, text_component& text) {
    if (!lyr.visible() || text.text().empty() || !visible_in_tree(obj))
      return;
    transform2d world = obj.world_transform();
    float det = world.m00 * world.m11 - world.m01 * world.m10;
    if (std::abs(det) < 1e-8f)
      return;
    view_2d lview = layer_view(base, lyr);
    if (lview.level_height > 0.0f)
      lview.lift += height_of(obj);
    const vec2 world_point = lview.to_world(screen_point);
    const transform2d turned = lview.view_transform(world, !text.flat_on_ground(), object_floor_offset(obj));
    vec2 local_point = turned.inverse().apply(lview.facing_north().to_world(screen_point));
    if (!text.local_rect().contains(local_point))
      return;
    auto rank = layer_ranks.find(&lyr);
    candidates.push_back({&obj, nullptr, 0, local_point, true, world_point,
        rank == layer_ranks.end() ? 0 : rank->second, std::numeric_limits<int>::max()});
  });

  // Equal positions (tiles of one tilemap entry) keep their reverse
  // insertion order, so a later-drawn tile is tried first.
  std::reverse(candidates.begin(), candidates.end());
  std::stable_sort(candidates.begin(), candidates.end(), [](const candidate& a, const candidate& b) {
    if (a.layer_rank != b.layer_rank)
      return a.layer_rank > b.layer_rank;
    if (a.sort_pos != b.sort_pos)
      return a.sort_pos > b.sort_pos;
    return a.sub_pos > b.sub_pos;
  });

  for (candidate& c : candidates) {
    if (accept && !accept(*c.obj))
      continue;
    const bool solid = c.is_text || c.is_wall ||
        (c.map ? tile_passes_alpha_test(gs, *c.map, c.tile_image, c.tile_rect, c.local_point)
               : object_passes_alpha_test(
                     gs, *c.obj, *c.mesh, layer_view(base, *c.lyr), c.cell_index, c.local_point));
    if (solid) {
      if (hit_layer_point)
        *hit_layer_point = c.layer_point;
      return c.obj;
    }
  }
  return nullptr;
}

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
void publish_pointer_events(const wish::ui_element& node, const wish::context& s, const view_2d& base, scene& sc,
                            bool ui_consumed = false) {
  const auto& gs = static_cast<const context&>(s);
  static std::unordered_map<const wish::ui_element*, std::uint32_t> hovered_by_view;
  // The player's overlay (F12) owns the pointer: scripts see none of it.
  const bool input_captured = gs.input_manager && gs.input_manager->captured();
  if (!gs.script_manager || !gs.event_manager || gs.simulation_now() != context::simulation_state::running ||
      input_captured) {
    hovered_by_view.erase(&node);
    return;
  }
  script_runtime* rt = gs.script_manager->runtime();
  if (rt == nullptr || !rt->any_pointer_listeners())
    return;
  auto& mut_gs = const_cast<context&>(gs);
  vec2 world{};
  std::uint32_t hovered = 0;
  if (ImGui::IsItemHovered() && !ui_consumed) {
    const vec2 mouse = to_vec(ImGui::GetMousePos());
    world = base.to_world(mouse);
    if (object* obj = find_object_at_point(mut_gs, sc, base, mouse,
                                           [rt](object& o) { return rt->wants_pointer_events(o.id().id) && sight_alpha(o) > 0.0f; }, &world))
      hovered = obj->id().id;
  }
  auto params = [&](int32_t button) {
    auto p = std::make_shared<dynamic>();
    // _rkey: scripts receive these as dict keys by name.
    (*p)["button"_rkey] = button;
    (*p)["x"_rkey] = world.x;
    (*p)["y"_rkey] = world.y;
    return dynamic_ptr{p};
  };
  std::uint32_t& last = hovered_by_view[&node];
  if (hovered != last) {
    if (last != 0)
      gs.event_manager->send("pointer_exit"_key, key_t{last}, params(-1));
    if (hovered != 0)
      gs.event_manager->send("pointer_enter"_key, key_t{hovered}, params(-1));
    last = hovered;
  }
  if (hovered != 0) {
    for (int32_t button = 0; button < 3; ++button) {
      if (ImGui::IsMouseClicked(button))
        gs.event_manager->send("pointer_click"_key, key_t{hovered}, params(button));
    }
  }
}

namespace {

/// Appends code point @p c to @p out as UTF-8.
void append_utf8(std::string& out, unsigned int c) {
  if (c < 0x80) {
    out += static_cast<char>(c);
  } else if (c < 0x800) {
    out += static_cast<char>(0xC0 | (c >> 6));
    out += static_cast<char>(0x80 | (c & 0x3F));
  } else if (c < 0x10000) {
    out += static_cast<char>(0xE0 | (c >> 12));
    out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (c & 0x3F));
  } else {
    out += static_cast<char>(0xF0 | (c >> 18));
    out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
    out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (c & 0x3F));
  }
}

/// This frame's typed text and editing keys (spec/44_game_ui section 6.10).
/// IME composition text is not exposed by the ImGui SDL3 backend, so
/// `composition` stays empty; committed IME text arrives as typed text.
ui_text_entry read_text_entry() {
  ImGuiIO& io = ImGui::GetIO();
  ui_text_entry entry;
  for (int i = 0; i < io.InputQueueCharacters.Size; ++i) {
    unsigned int c = io.InputQueueCharacters[i];
    if (c >= 0xD800 && c <= 0xDBFF && i + 1 < io.InputQueueCharacters.Size) { // UTF-16 surrogate pair
      const unsigned int low = io.InputQueueCharacters[i + 1];
      if (low >= 0xDC00 && low <= 0xDFFF) {
        c = 0x10000 + ((c - 0xD800) << 10) + (low - 0xDC00);
        ++i;
      }
    }
    if (c >= 0x20 && c != 0x7F)
      append_utf8(entry.typed, c);
  }
  entry.shift = io.KeyShift;
  entry.ctrl = io.KeyCtrl;
  const std::pair<ImGuiKey, ui_edit_key> keys[] = {{ImGuiKey_LeftArrow, ui_edit_key::left},
      {ImGuiKey_RightArrow, ui_edit_key::right}, {ImGuiKey_UpArrow, ui_edit_key::up},
      {ImGuiKey_DownArrow, ui_edit_key::down}, {ImGuiKey_Home, ui_edit_key::home}, {ImGuiKey_End, ui_edit_key::end},
      {ImGuiKey_Backspace, ui_edit_key::backspace}, {ImGuiKey_Delete, ui_edit_key::del},
      {ImGuiKey_Enter, ui_edit_key::enter}, {ImGuiKey_KeypadEnter, ui_edit_key::enter}};
  for (const auto& [key, edit] : keys)
    if (ImGui::IsKeyPressed(key, true))
      entry.keys.push_back(edit);
  if (io.KeyCtrl) {
    const std::pair<ImGuiKey, ui_edit_key> shortcuts[] = {{ImGuiKey_A, ui_edit_key::select_all},
        {ImGuiKey_C, ui_edit_key::copy}, {ImGuiKey_X, ui_edit_key::cut}, {ImGuiKey_V, ui_edit_key::paste}};
    for (const auto& [key, edit] : shortcuts)
      if (ImGui::IsKeyPressed(key, false))
        entry.keys.push_back(edit);
    entry.typed.clear(); // Ctrl+letter is a shortcut, not text
  }
  return entry;
}

/// Starts or stops SDL text input (IME, on-screen keyboards) as the game
/// UI starts or stops editing a text field, and places the IME window.
void update_sdl_text_input(bool active, const std::optional<rect>& area) {
  static SDL_Window* started = nullptr;
  SDL_Window* window = SDL_GetKeyboardFocus();
  if (started && (!active || started != window)) {
    SDL_StopTextInput(started);
    started = nullptr;
  }
  if (!active || !window)
    return;
  if (!started) {
    SDL_StartTextInput(window);
    started = window;
  }
  if (area) {
    // The game view's screen units are ImGui coordinates; SDL wants them
    // relative to the window.
    const ImVec2 origin = ImGui::GetMainViewport()->Pos;
    SDL_Rect r{static_cast<int>(area->min.x - origin.x), static_cast<int>(area->min.y - origin.y),
        std::max(1, static_cast<int>(area->max.x - area->min.x)),
        std::max(1, static_cast<int>(area->max.y - area->min.y))};
    SDL_SetTextInputArea(window, &r, 0);
  }
}

} // namespace

/// @brief Routes the Game view's pointer to the game UI (spec/44_game_ui
///        section 6.1) while the simulation runs.
/// @return True when the UI consumed the pointer this frame, so world
///         pointer events must not fire.
bool route_ui_input(const wish::context& s, const view_2d& base, scene& sc) {
  const auto& gs = static_cast<const context&>(s);
  if (!gs.ui_manager || gs.simulation_now() != context::simulation_state::running ||
      (gs.input_manager && gs.input_manager->captured())) {
    if (gs.input_manager && gs.input_manager->text_input_active()) {
      gs.input_manager->set_text_input_active(false);
      update_sdl_text_input(false, std::nullopt);
    }
    return false;
  }
  ui_pointer pointer;
  pointer.inside = ImGui::IsItemHovered();
  pointer.screen = to_vec(ImGui::GetMousePos());
  pointer.down = ImGui::IsMouseDown(ImGuiMouseButton_Left);
  if (pointer.inside)
    pointer.wheel = {ImGui::GetIO().MouseWheelH, ImGui::GetIO().MouseWheel};
  // Gamepad/keyboard navigation from the "UI" action map (DESIGN 5.6).
  const ui_nav_input nav = gs.input_manager ? read_ui_nav_input(*gs.input_manager) : ui_nav_input{};
  const bool editing = gs.ui_manager->wants_text_input();
  if (editing)
    gs.ui_manager->set_clipboard(
        [] {
          const char* text = ImGui::GetClipboardText();
          return std::string{text ? text : ""};
        },
        [](const std::string& text) { ImGui::SetClipboardText(text.c_str()); });
  const ui_text_entry text = editing ? read_text_entry() : ui_text_entry{};
  const bool consumed = gs.ui_manager->process_input(sc, base, pointer, ImGui::GetIO().DeltaTime, nav, text);
  // Typing in a field must not drive gameplay actions (DESIGN 6.10).
  const bool now_editing = gs.ui_manager->wants_text_input();
  if (gs.input_manager)
    gs.input_manager->set_text_input_active(now_editing);
  update_sdl_text_input(now_editing, gs.ui_manager->text_input_area());
  return consumed;
}

#ifndef GENIE_PLAYER_ONLY
// ── Component icons (lights, audio sources, triggers...) ─────────────────────
//
// Components with no mesh of their own declare a `ViewportIcon`
// (src/editor/editor_icons.hpp); in edit mode the Viewport draws that class's
// `EditorIcon` at the owning object's position, tinted by the component's
// color field when it names one, so the object can be found and clicked. The
// Scene bar's "Icons" menu filters them by category
// (`editor_manager::gizmo_category_visible()`). Shared by both render modes
// and by click-to-select, so what is drawn is exactly what can be picked.

constexpr float kViewportIconSize = 28.0f;

/// One drawable/pickable component icon.
struct viewport_icon_item {
  object* obj = nullptr;
  ImVec2 center{};
  std::string icon;
  ImU32 tint = IM_COL32_WHITE;
  /// Point lights: where their floor point is on screen.
  std::optional<ImVec2> floor;
};

/// A registered component class that has a `ViewportIcon`.
struct viewport_icon_class {
  key_t klass;
  std::string category;
  std::string icon;
  std::string tint_field;
};

const std::vector<viewport_icon_class>& viewport_icon_classes() {
  static const std::vector<viewport_icon_class> classes = [] {
    std::vector<viewport_icon_class> out;
    for (auto& [category, list] : classes_by_category("genie"_key, "Component"_key, false))
      for (auto& choice : list)
        if (auto proto = find_class_prototype("genie"_key, choice.klass))
          if (const auto* vi = (*proto)[dynamic::CLASS].findAttribute<ViewportIcon>())
            out.push_back({choice.klass, vi->category(), choice.icon, vi->tint_field()});
    return out;
  }();
  return classes;
}

/// @brief Every visible component icon of @p sc, in draw order (later = on
///        top). Empty while playing or when no editor is attached.
std::vector<viewport_icon_item> collect_viewport_icons(context& gs, scene& sc, const view_2d& base) {
  std::vector<viewport_icon_item> items;
  if (!gs.editor_manager || gs.editor_manager->current_play_state(gs) == editor_manager::play_state::playing)
    return items;
  for (const auto& cls : viewport_icon_classes()) {
    if (!gs.editor_manager->gizmo_category_visible(cls.category))
      continue;
    sc.for_each_component<component>(cls.klass, [&](layer& lyr, object& obj, component& comp) {
      if (!lyr.visible()) // a hidden layer hides its icons too
        return;
      viewport_icon_item item;
      item.obj = &obj;
      const view_2d view = object_view(base, obj);
      const vec2 origin = obj.world_transform().apply({0.0f, 0.0f});
      item.center = make_gizmo_frame(base, obj, origin, true).screen(origin);
      item.icon = cls.icon;
      if (auto* light = dynamic_cast<light_component*>(&comp)) {
        if (light->light_type() == "Point"_key) {
          // The light hangs straight above its floor point in every view.
          view_2d stem = view;
          stem.stand = light->placement(obj.world_transform()).floor;
          item.center = to_im(stem.to_screen(origin));
          item.floor = to_im(stem.to_screen(*stem.stand));
        }
      }
      if (!cls.tint_field.empty()) {
        const auto* rgb = comp.findField<std::vector<float>>(key_t{cls.tint_field});
        if (rgb && rgb->size() >= 3)
          item.tint = ImGui::ColorConvertFloat4ToU32(ImVec4((*rgb)[0], (*rgb)[1], (*rgb)[2], 1.0f));
      }
      items.push_back(std::move(item));
    });
  }
  return items;
}

/// @brief Draws the component icons over the Viewport image (the selected
///        object's icons get a ring).
void render_viewport_icons(wish::imgui_renderer& r, const wish::context& s, const view_2d& view, scene& sc) {
  auto& gs = const_cast<context&>(static_cast<const context&>(s));
  if (!gs.asset_manager || !gs.editor_manager)
    return;
  auto items = collect_viewport_icons(gs, sc, view);
  if (items.empty())
    return;
  const auto selected = gs.editor_manager->selected_objects();

  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(to_im(view.origin), to_im(view.origin + view.size), true);
  const float half = kViewportIconSize * 0.5f;
  for (const auto& item : items) {
    // A light's height: a stem from the icon down to a marker on its floor.
    if (item.floor) {
      const ImVec2 f = *item.floor;
      const ImU32 outline = IM_COL32(20, 22, 28, 200);
      dl->AddLine(item.center, f, outline, 3.0f);
      dl->AddLine(item.center, f, item.tint, 1.0f);
      dl->AddEllipseFilled(f, ImVec2(8.0f, 4.0f), outline);
      dl->AddEllipse(f, ImVec2(8.0f, 4.0f), item.tint, 0.0f, 0, 1.5f);
    }
    ImTextureID tex_id{};
    try {
      auto asset = gs.asset_manager->load(item.icon, "TextureAsset"_key);
      if (auto* tex = dynamic_cast<texture_asset*>(asset.get()))
        tex_id = resolve_texture(r, *tex, s);
    } catch (const std::runtime_error&) {
    }
    dl->AddCircleFilled(item.center, half + 3.0f, IM_COL32(20, 22, 28, 150));
    if (tex_id)
      dl->AddImage(tex_id, ImVec2(item.center.x - half, item.center.y - half),
          ImVec2(item.center.x + half, item.center.y + half), ImVec2(0, 0), ImVec2(1, 1), item.tint);
    if (std::any_of(selected.begin(), selected.end(),
            [&](const object_ref& ref) { return ref.object_id == item.obj->id(); }))
      dl->AddCircle(item.center, half + 3.0f, IM_COL32(255, 200, 60, 255), 0, 2.0f);
  }
  dl->PopClipRect();
}

/// @brief Selects the object whose component icon is under @p mouse (the
///        topmost one); @return `true` if an icon was hit.
bool try_select_viewport_icon_at(context& gs, scene& sc, key_t scene_name, const view_2d& view, ImVec2 mouse) {
  if (!gs.editor_manager)
    return false;
  const float radius = kViewportIconSize * 0.5f + 3.0f;
  auto items = collect_viewport_icons(gs, sc, view);
  for (auto it = items.rbegin(); it != items.rend(); ++it) {
    const float dx = mouse.x - it->center.x;
    const float dy = mouse.y - it->center.y;
    if (dx * dx + dy * dy > radius * radius || in_locked_layer(*it->obj))
      continue;
    click_select(gs, object_ref{scene_name, it->obj->id()});
    return true;
  }
  return false;
}

/// @brief Selects the object at @p screen_point (see `find_object_at_point()`)
///        through the same `editor_manager::select()` path the Hierarchy
///        window's own row click uses -- so `hierarchy_window`'s existing
///        `"on_editor_select_object"_key` subscription
///        (spec/09_editor/DESIGN.md's "Hierarchy window" section) picks up a
///        Viewport click exactly like it does a Hierarchy row click, with no
///        new subscription needed anywhere (see spec/09_editor/DESIGN.md's
///        "Event delivery is enqueue-only" section for the
///        enqueue-only-dispatch-elsewhere caveat this still inherits). A miss
///        (nothing under the cursor) is a no-op -- it does not clear the
///        current selection, since a plain click is also how the "Pan" tool
///        starts a drag (`draw_and_handle_gizmo()`) and an accidental deselect
///        mid-pan-attempt would be surprising.
void try_select_object_at(context& gs, scene& sc, key_t scene_name, const view_2d& base, vec2 screen_point) {
  if (!gs.editor_manager)
    return;
  // A locked layer's objects are not pickable: the click falls through to
  // whatever unlocked object is behind them.
  object* obj = find_object_at_point(gs, sc, base, screen_point, [](object& o) { return !in_locked_layer(o); });
  if (!obj)
    return;
  click_select(gs, object_ref{scene_name, obj->id()});
}

/// @brief The editor's active layer of scene @p scene_name
///        (`editor_manager::active_layer()`, spec/25_camera_parallax/DESIGN.md
///        section 3.3), or null without an editor or a layer.
layer* active_layer_of(context& gs, key_t scene_name) {
  if (!gs.editor_manager)
    return nullptr;
  auto key = gs.editor_manager->active_layer(gs, scene_name);
  return key ? resolve_layer(gs, scene_name, *key) : nullptr;
}

/// @brief The view the editor grid is drawn with: the active layer's
///        `layer_view()` of @p base, or @p base without one.
view_2d grid_view(context& gs, key_t scene_name, const view_2d& base) {
  layer* active = active_layer_of(gs, scene_name);
  return active ? layer_view(base, *active) : base;
}

// ── Tile tool (spec/30_tilemaps/DESIGN.md sections 4.5, 6.1) ────────────────

/// @brief The selected tilemap the tile tool paints on: a selected object
///        with a `TilemapComponent` on an unlocked layer whose tileset (and
///        atlas) is loaded.
struct tile_target {
  object* obj = nullptr;
  tilemap_component* map = nullptr;
  tileset_asset* ts = nullptr;
  atlas_asset* atlas = nullptr;
  object_ref ref{};
};

std::optional<tile_target> selected_tilemap(context& gs) {
  if (!gs.editor_manager || !gs.asset_manager)
    return std::nullopt;
  auto selection = gs.editor_manager->current_selection();
  if (!selection)
    return std::nullopt;
  object* obj = resolve_object(gs, *selection);
  if (!obj || in_locked_layer(*obj))
    return std::nullopt;
  auto* map = dynamic_cast<tilemap_component*>(obj->find_component("TilemapComponent"_key));
  if (!map)
    return std::nullopt;
  tileset_asset* ts = map->resolved_tileset(*gs.asset_manager);
  if (!ts || ts->state() != "loaded"_key)
    return std::nullopt;
  return tile_target{obj, map, ts, map->resolved_atlas(*gs.asset_manager), *selection};
}

/// @brief Whether the tile tool owns left clicks this frame (a tile tool is
///        selected and a paintable tilemap is the selection).
bool tile_tool_owns_clicks(context& gs) {
  return gs.editor_manager && gs.editor_manager->current_tile_tool() != tile_tool::none && selected_tilemap(gs);
}

/// @brief Cells of the grid-space rectangle spanned by @p a and @p b.
std::vector<tile_coord> rect_cells(tile_coord a, tile_coord b) {
  std::vector<tile_coord> out;
  for (int32_t y = std::min(a.y, b.y); y <= std::max(a.y, b.y); ++y)
    for (int32_t x = std::min(a.x, b.x); x <= std::max(a.x, b.x); ++x)
      out.push_back({x, y});
  return out;
}

/// @brief What the current brush would write over @p cells (not applied).
///        Terrain paints with transitions (or, with @p exact, weighted
///        full tiles without transitions); a tile brush writes its tile;
///        a stamp brush places one stamp at each of @p cells (callers pass
///        anchor cells); erase clears (@p exact: single stamp pieces).
paint_result tile_brush_result(const tile_target& t, tile_tool tool, const tile_brush& brush,
    const std::vector<tile_coord>& cells, bool exact) {
  paint_result r;
  if (tool == tile_tool::erase)
    return erase_cells(*t.map, *t.ts, cells, /*whole_stamps=*/!exact);
  const int32_t seed = t.map->seed();
  auto write_each = [&](const std::function<int32_t(tile_coord)>& id_at) {
    for (tile_coord c : cells) {
      int32_t id = id_at(c);
      if (id && t.map->get_tile(c) != id) {
        r.cells.push_back(c);
        r.ids.push_back(id);
      }
    }
  };
  switch (brush.kind) {
  case tile_brush::kind_t::terrain:
    if (!exact)
      return paint_terrain(*t.map, *t.ts, cells, brush.id, seed);
    {
      std::vector<int32_t> full(kTileVertices, brush.id);
      const auto& cands = t.ts->candidates(full);
      write_each([&](tile_coord c) { return pick_weighted(cands, c, seed); });
    }
    break;
  case tile_brush::kind_t::tile:
    write_each([&](tile_coord) { return brush.id; });
    break;
  case tile_brush::kind_t::stamp:
    for (tile_coord c : cells) {
      paint_result one = place_stamp(*t.map, *t.ts, c, brush.id, brush.variant, seed, brush.region);
      r.cells.insert(r.cells.end(), one.cells.begin(), one.cells.end());
      r.ids.insert(r.ids.end(), one.ids.begin(), one.ids.end());
    }
    break;
  }
  return r;
}

/// @brief Anchor cells that tile @p area with stamps of @p brush's group
///        (one per stamp size step from the area's top-left).
std::vector<tile_coord> stamp_anchors(const tile_target& t, const tile_brush& brush, tile_coord a, tile_coord b) {
  const tile_group* whole = t.ts->group(brush.id);
  if (!whole)
    return {};
  const tile_group part = crop_stamp(*whole, brush.region);
  const tile_group* g = &part;
  std::vector<tile_coord> out;
  for (int32_t y = std::min(a.y, b.y); y + g->size[1] - 1 <= std::max(a.y, b.y); y += g->size[1])
    for (int32_t x = std::min(a.x, b.x); x + g->size[0] - 1 <= std::max(a.x, b.x); x += g->size[0])
      out.push_back({x + g->anchor[0], y + g->anchor[1]});
  return out;
}

void commit_tile_stroke(gizmo_drag_state& state, context& gs);

/// @brief Writes wall slots live, remembering each one's first old value.
void apply_wall_stroke(gizmo_drag_state& state, const tile_target& t, const std::vector<wall_write>& writes) {
  state.tile_page = t.map->active_page();
  for (const wall_write& w : writes) {
    state.wall_old.try_emplace({w.at.level, static_cast<int32_t>(w.at.face), w.cell.x, w.cell.y},
        t.map->get_tile(w.cell, std::nullopt, w.at));
    // A floor or ramp clears the cell's others on its level: keep them for undo.
    if (w.value && is_floor_like(w.at.face))
      for (tile_face other : {tile_face::floor, tile_face::ramp_south, tile_face::ramp_west, tile_face::ramp_north,
               tile_face::ramp_east})
        state.wall_old.try_emplace({w.at.level, static_cast<int32_t>(other), w.cell.x, w.cell.y},
            t.map->get_tile(w.cell, std::nullopt, {other, w.at.level}));
    t.map->set_tiles({w.cell}, {w.value}, std::nullopt, w.at);
  }
}

/// @brief Ends a wall stroke: one undo step, a `set_tiles` call per surface.
void commit_wall_stroke(gizmo_drag_state& state, context& gs) {
  if (state.wall_old.empty())
    return;
  object* obj = resolve_object(gs, state.tile_target);
  auto* map = obj ? dynamic_cast<tilemap_component*>(obj->find_component("TilemapComponent"_key)) : nullptr;
  struct change {
    std::vector<int32_t> cells, old_ids, new_ids;
  };
  std::map<std::pair<int32_t, int32_t>, change> surfaces; // (level, face)
  for (const auto& [key, old_id] : state.wall_old) {
    const auto [level, face, x, y] = key;
    if (!map)
      break;
    const int32_t now = map->get_tile({x, y}, state.tile_page, {static_cast<tile_face>(face), level});
    if (now == old_id)
      continue;
    change& c = surfaces[{level, face}];
    c.cells.push_back(x);
    c.cells.push_back(y);
    c.old_ids.push_back(old_id);
    c.new_ids.push_back(now);
  }
  state.wall_old.clear();
  if (surfaces.empty())
    return;
  const bool grouped = gs.editor_manager->begin_group("Paint walls");
  for (const auto& [surface, c] : surfaces) {
    auto params = [&, &where = surface, &chg = c](const std::vector<int32_t>& ids) {
      dynamic p;
      p["cells"_key] = chg.cells;
      p["ids"_key] = ids;
      p["page"_key] = state.tile_page;
      p["face"_key] = std::string{tile_face_name(static_cast<tile_face>(where.second))};
      p["level"_key] = where.first;
      return p;
    };
    gs.editor_manager->execute(gs, std::make_unique<call_method_command>(state.tile_target, "set_tiles"_key,
                                       params(c.new_ids), "set_tiles"_key, params(c.old_ids), "TilemapComponent"_key));
  }
  if (grouped)
    gs.editor_manager->end_group();
}

/// @brief Writes @p r live, remembering each cell's first old id. A page
///        switch mid-stroke ends the stroke on the old page first.
void apply_tile_stroke(gizmo_drag_state& state, context& gs, const tile_target& t, const paint_result& r) {
  if (!state.tile_old.empty() && state.tile_page != t.map->active_page()) {
    const bool painting = state.tile_stroke;
    commit_tile_stroke(state, gs);
    state.tile_stroke = painting;
  }
  state.tile_page = t.map->active_page();
  for (tile_coord c : r.cells)
    state.tile_old.try_emplace({c.x, c.y}, t.map->get_tile(c));
  apply_paint(*t.map, r);
  state.tile_unresolved = r.unresolved;
}

/// @brief Ends a stroke: one undoable `set_tiles` call for its net diff.
void commit_tile_stroke(gizmo_drag_state& state, context& gs) {
  state.tile_stroke = false;
  commit_wall_stroke(state, gs);
  if (state.tile_old.empty())
    return;
  object* obj = resolve_object(gs, state.tile_target);
  auto* map = obj ? dynamic_cast<tilemap_component*>(obj->find_component("TilemapComponent"_key)) : nullptr;
  if (!map) {
    state.tile_old.clear();
    return;
  }
  std::vector<int32_t> cells, old_ids, new_ids;
  for (const auto& [key, old_id] : state.tile_old) {
    int32_t now = map->get_tile({key.first, key.second}, state.tile_page);
    if (now == old_id)
      continue;
    cells.push_back(key.first);
    cells.push_back(key.second);
    old_ids.push_back(old_id);
    new_ids.push_back(now);
  }
  state.tile_old.clear();
  if (old_ids.empty())
    return;
  dynamic redo;
  redo["cells"_key] = cells;
  redo["ids"_key] = new_ids;
  redo["page"_key] = state.tile_page;
  dynamic undo;
  undo["cells"_key] = cells;
  undo["ids"_key] = old_ids;
  undo["page"_key] = state.tile_page;
  gs.editor_manager->execute(gs, std::make_unique<call_method_command>(state.tile_target, "set_tiles"_key,
                                     std::move(redo), "set_tiles"_key, std::move(undo), "TilemapComponent"_key));
}

/// @brief Draws @p poly (local tilemap space) as a closed outline.
void draw_tile_outline(ImDrawList* dl, const view_2d& view, const transform2d& world, const tile_polygon& poly,
    ImU32 color, float thickness) {
  ImVec2 pts[kTileVertices];
  for (size_t i = 0; i < poly.size(); ++i)
    pts[i] = to_im(view.to_screen(world.apply(poly[i])));
  dl->AddPolyline(pts, kTileVertices, color, ImDrawFlags_Closed, thickness);
}

/// @brief Draws translucent images of the tiles @p r would write.
void draw_tile_ghosts(wish::imgui_renderer& r, const wish::context& s, ImDrawList* dl, const view_2d& view,
    const tile_target& t, const paint_result& result) {
  const transform2d world = t.map->world_transform();
  const tile_grid grid = t.map->grid(t.ts);
  for (size_t i = 0; i < result.cells.size(); ++i) {
    if (!result.ids[i]) {
      draw_tile_outline(dl, view, world, grid.cell_polygon(result.cells[i]), IM_COL32(255, 80, 80, 220), 2.0f);
      continue;
    }
    const tile_def* def = t.ts->tile(result.ids[i]);
    if (!def || !t.atlas)
      continue;
    const int32_t image = t.ts->image_at(*def, *t.atlas, 0.0);
    if (image < 0)
      continue;
    const atlas_image_entry* entry = &t.atlas->image(image);
    ImTextureID tex =
        resolve_atlas_page_texture(r, *t.atlas, t.ts->definition().atlas, atlas_channel::Albedo, entry->page, s);
    if (!tex)
      continue;
    const vec2 page = t.atlas->page_size();
    rect local = tile_image_rect(grid, t.ts->definition().grid.tile_size, result.cells[i],
        {(entry->uv.max.x - entry->uv.min.x) * page.x, (entry->uv.max.y - entry->uv.min.y) * page.y});
    // Upright tiles stay standing in a turned view (spec/53_view_directions).
    const bool stands = view.heading != view_heading::north && !t.map->flat_on_ground();
    const view_2d shown = stands ? view.facing_north() : view;
    const transform2d placed = stands
        ? view.view_transform(world, true, tile_floor_point(*t.map, result.cells[i], view.heading))
        : world;
    auto at = [&](float x, float y) { return to_im(shown.to_screen(placed.apply({x, y}))); };
    dl->AddImageQuad(tex, at(local.min.x, local.min.y), at(local.max.x, local.min.y), at(local.max.x, local.max.y),
        at(local.min.x, local.max.y), ImVec2(entry->uv.min.x, entry->uv.min.y), ImVec2(entry->uv.max.x, entry->uv.min.y),
        ImVec2(entry->uv.max.x, entry->uv.max.y), ImVec2(entry->uv.min.x, entry->uv.max.y), IM_COL32(255, 255, 255, 160));
  }
}

/// @brief Draws the tile grid over the visible part of @p t's map.
void draw_tile_grid(ImDrawList* dl, const view_2d& view, const tile_target& t) {
  const transform2d world = t.map->world_transform();
  const transform2d inv = inverse_transform(world);
  const tile_grid grid = t.map->grid(t.ts);
  // A raised grid shows ground that far down the screen.
  rect vis = view.visible_rect();
  const vec2 rise = view.ground_vector({0.0f, view.lift});
  vis = {{vis.min.x + std::min(rise.x, 0.0f), vis.min.y + std::min(rise.y, 0.0f)},
      {vis.max.x + std::max(rise.x, 0.0f), vis.max.y + std::max(rise.y, 0.0f)}};
  int32_t x0 = INT32_MAX, y0 = INT32_MAX, x1 = INT32_MIN, y1 = INT32_MIN;
  for (vec2 corner : {vis.min, vec2{vis.max.x, vis.min.y}, vis.max, vec2{vis.min.x, vis.max.y}}) {
    tile_coord c = grid.local_to_cell(inv.apply(corner));
    x0 = std::min(x0, c.x);
    y0 = std::min(y0, c.y);
    x1 = std::max(x1, c.x);
    y1 = std::max(y1, c.y);
  }
  // Too many cells on screen (zoomed far out): skip the grid.
  if (static_cast<int64_t>(x1 - x0 + 3) * static_cast<int64_t>(y1 - y0 + 3) > 6000)
    return;
  for (int32_t y = y0 - 1; y <= y1 + 1; ++y)
    for (int32_t x = x0 - 1; x <= x1 + 1; ++x)
      draw_tile_outline(dl, view, world, grid.cell_polygon({x, y}), IM_COL32(255, 255, 255, 40), 1.0f);
}

/// @brief Sets the brush from what is at @p cell (the picker): the intact
///        stamp there, else the cell's terrain group (exact: its tile).
void pick_tile_brush(context& gs, const tile_target& t, tile_coord cell, bool exact) {
  const int32_t id = t.map->get_tile(cell);
  const tile_def* def = t.ts->tile(id);
  if (!def)
    return;
  tile_brush brush;
  if (exact) {
    brush = {tile_brush::kind_t::tile, id, -1};
  } else if (auto stamp = find_intact_stamp(*t.map, *t.ts, cell)) {
    brush = {tile_brush::kind_t::stamp, stamp->group, stamp->variant};
  } else if (const tile_group* g = t.ts->group(def->group); g && g->kind == tile_group_kind::Terrain) {
    brush = {tile_brush::kind_t::terrain, g->id, -1};
  } else {
    brush = {tile_brush::kind_t::tile, id, -1};
  }
  gs.editor_manager->set_tile_brush(brush);
}

/// @brief Keyboard shortcuts while a tilemap is selected and the viewport
///        hovered: B/R/G/E/I pick a tile tool, `[`/`]` cycle a stamp's
///        variant.
void handle_tile_tool_keys(context& gs, const tile_target& t) {
  auto& em = *gs.editor_manager;
  const std::pair<ImGuiKey, tile_tool> keys[] = {{ImGuiKey_B, tile_tool::brush}, {ImGuiKey_R, tile_tool::rect},
      {ImGuiKey_G, tile_tool::fill}, {ImGuiKey_E, tile_tool::erase}, {ImGuiKey_I, tile_tool::pick}};
  for (const auto& [key, tool] : keys)
    if (ImGui::IsKeyPressed(key, false))
      em.set_tile_tool(tool);
  tile_brush brush = em.current_tile_brush();
  if (brush.kind != tile_brush::kind_t::stamp)
    return;
  const tile_group* g = t.ts->group(brush.id);
  const int32_t n = g ? static_cast<int32_t>(g->variants.size()) : 0;
  if (n == 0)
    return;
  if (ImGui::IsKeyPressed(ImGuiKey_RightBracket, false))
    brush.variant = brush.variant + 1 >= n ? -1 : brush.variant + 1;
  else if (ImGui::IsKeyPressed(ImGuiKey_LeftBracket, false))
    brush.variant = brush.variant < 0 ? n - 1 : brush.variant - 1;
  else
    return;
  em.set_tile_brush(brush);
}

/// @brief Draws translucent images of the wall faces @p writes would draw,
///        and marks their slots on the ground (only that without @p images).
/// @param outlines  Also outline the faces, those to erase included: in a view
///                  they are not painted from they may be edge on.
void draw_wall_ghosts(wish::imgui_renderer& r, const wish::context& s, ImDrawList* dl, const view_2d& view,
    const tile_target& t, const std::vector<wall_write>& writes, bool images = true, bool outlines = false) {
  const view_2d north = view.facing_north();
  for (const wall_write& write : writes) {
    const rect cell = t.map->grid(t.ts).cell_bounds(write.cell);
    const transform2d world = t.map->world_transform();
    const ImU32 color = write.value ? IM_COL32(255, 220, 60, 220) : IM_COL32(255, 80, 80, 230);
    // Mark the slot on the plane of its level.
    const float z = static_cast<float>(write.at.level) * (cell.max.y - cell.min.y) * world.m11;
    auto slot = [&](vec2 local) {
      const vec2 g = view.turn(world.apply(local));
      return to_im(north.to_screen_raised(g, {g.x, g.y - z}));
    };
    if (is_floor_like(write.at.face)) {
      const ImVec2 outline[4] = {slot(cell.min), slot({cell.max.x, cell.min.y}), slot(cell.max),
          slot({cell.min.x, cell.max.y})};
      dl->AddPolyline(outline, 4, color, ImDrawFlags_Closed, 2.0f);
    } else {
      const auto [from, to] = tile_face_segment(cell, write.at.face);
      dl->AddLine(slot(from), slot(to), color, 3.0f);
    }
    const bool image = images && write.value && t.atlas;
    if (!image && (!outlines || write.value))
      continue;
    const int32_t shape = write.value ? write.value : t.map->get_tile(write.cell, std::nullopt, write.at);
    for (const wall_draw& w : wall_preview(*t.map, write.cell, write.at, shape)) {
      const vec2 a = view.turn(w.left), b = view.turn(w.right);
      auto at = [&](vec2 g, float z) { return to_im(north.to_screen_raised(g, {g.x, g.y - z})); };
      ImVec2 quad[4] = {at(a, w.top), at(b, w.top), at(b, w.bottom), at(a, w.bottom)};
      if (w.flat())
        for (int i = 0; i < 4; ++i)
          quad[i] = at(view.turn(w.ground[i]), w.heights[i]);
      if (outlines)
        dl->AddPolyline(quad, 4, color, ImDrawFlags_Closed, 1.5f);
      if (!image)
        continue;
      const atlas_image_entry* entry = &t.atlas->image(w.image);
      ImTextureID tex = resolve_atlas_page_texture(
          r, *t.atlas, t.ts->definition().atlas, atlas_channel::Albedo, entry->page, s);
      if (!tex)
        continue;
      const float u0 = entry->uv.min.x, u1 = entry->uv.max.x;
      dl->AddImageQuad(tex, quad[0], quad[1], quad[2], quad[3], ImVec2(u0, entry->uv.min.y),
          ImVec2(u1, entry->uv.min.y), ImVec2(u1, entry->uv.max.y), ImVec2(u0, entry->uv.max.y),
          IM_COL32(255, 255, 255, 160));
    }
  }
}

/// @brief Tells the other Scene views what @p view, the one under the pointer,
///        previews this frame (spec/21_editor_ux/DESIGN.md section 4.1).
void share_tile_preview(context& gs, const tile_target& t, int32_t view, tile_preview preview) {
  preview.frame = ImGui::GetFrameCount();
  preview.view = view;
  preview.map = t.ref;
  gs.editor_manager->set_tile_preview(std::move(preview));
}

/// @brief Draws in Scene view @p scene_view the ghost another one shares.
void draw_shared_ghosts(wish::imgui_renderer& r, const wish::context& s, ImDrawList* dl, const context& gs,
    const view_2d& view, const tile_target& t, int32_t scene_view) {
  const tile_preview shared = gs.editor_manager->current_tile_preview();
  // A view drawn later in the frame than this one shared it in the previous.
  if (shared.view == scene_view || ImGui::GetFrameCount() - shared.frame > 1 ||
      shared.map.object_id != t.ref.object_id || shared.map.scene_name != t.ref.scene_name)
    return;
  const transform2d world = t.map->world_transform();
  const tile_grid grid = t.map->grid(t.ts);
  for (tile_coord c : shared.cells)
    draw_tile_outline(dl, view, world, grid.cell_polygon(c), IM_COL32(255, 220, 60, 200), 1.5f);
  draw_tile_ghosts(r, s, dl, view, t, shared.tiles);
  draw_wall_ghosts(r, s, dl, view, t, shared.walls, shared.wall_images, /*outlines=*/true);
}

/// @brief Whether tile @p id is one @p brush paints.
bool brush_paints(const tile_target& t, const tile_brush& brush, int32_t id) {
  const tile_def* def = t.ts->tile(id & kTileIdMask);
  return def && (brush.kind == tile_brush::kind_t::tile ? def->id == (brush.id & kTileIdMask) : def->group == brush.id);
}

/// @brief The ramp face the tile tool paints at @p cell (spec/54_tilemap_levels):
///        the quarter turn clockwise of a ramp of the brush's own tiles that is
///        there already, else one rising toward the editor's chosen side or,
///        without one, the way @p view looks.
/// @param turns  Set to whether it turns a ramp.
tile_face painted_ramp(const editor_manager& em, const tile_target& t, const view_2d& view, tile_coord cell,
    int32_t level, bool& turns) {
  constexpr tile_face kSide[] = {tile_face::north, tile_face::east, tile_face::south, tile_face::west};
  const tile_face there = t.map->ramp_at(cell, level);
  turns = is_ramp(there) &&
      brush_paints(t, em.current_tile_brush(), t.map->get_tile(cell, std::nullopt, {there, level}));
  if (turns)
    for (size_t i = 0; i < 4; ++i)
      if (ramp_toward(kSide[i]) == there)
        return ramp_toward(kSide[(i + 1) % 4]);
  const view_heading rise = em.tile_ramp_rise().value_or(quarter_heading(view.heading));
  return ramp_toward(kSide[static_cast<size_t>(rise) % 4]);
}

/// @brief The level the tile tool writes on a map: the active one, or
///        for block tops the floor above it.
int32_t painted_level(const editor_manager& em) {
  return em.tile_level() + (em.current_tile_surface() == tile_surface::top ? 1 : 0);
}

/// @brief World height of @p level of the map @p t: levels are scene
///        cells (spec/56_scene_grid/DESIGN.md 3.4).
float level_height(const tile_target& t, int32_t level) {
  return static_cast<float>(level) * t.map->level_unit();
}

/// @brief The cell under @p screen on the plane of @p level.
tile_coord level_cell(const tile_target& t, const view_2d& view, vec2 screen, int32_t level) {
  const auto point = view.point_on_floor(screen, level_height(t, level));
  return t.map->world_to_cell(t.ts, point ? *point : view.to_world(screen));
}

/// @brief The view a wall under the pointer is painted from: the view's own
///        direction, or in an isometric view, which shows two sides of every
///        block, the one of the near side on the hovered half of @p cell.
view_heading wall_heading(const tile_target& t, const view_2d& view, vec2 screen, int32_t level, tile_coord cell) {
  const view_heading quarter = quarter_heading(view.heading);
  if (!is_diagonal(view.heading))
    return quarter;
  const auto point = view.point_on_floor(screen, level_height(t, level));
  const transform2d world = t.map->world_transform();
  const vec2 centre = world.apply(t.map->grid(t.ts).cell_centre(cell));
  const vec2 off = view.turn_vector((point ? *point : view.to_world(screen)) - centre);
  return off.x > 0.0f ? turned_heading(quarter, -1) : quarter;
}

/// @brief The view row of the plane a side view paints on: the face of depth
///        row @p slice (cells of size @p cell from @p origin) turned to the
///        viewer.
float facing_row(const view_2d& view, vec2 origin, vec2 cell, int32_t slice) {
  const bool sideways = view.heading == view_heading::east || view.heading == view_heading::west;
  const vec2 lo = origin +
      (sideways ? vec2{static_cast<float>(slice) * cell.x, 0.0f} : vec2{0.0f, static_cast<float>(slice) * cell.y});
  return std::max(view.turn(lo).y, view.turn(lo + cell).y);
}

/// @brief The stamp of @p brush if it is a block, which covers three sides of
///        a box of cells (spec/62_glb_import/DESIGN.md section 5).
const tile_group* block_brush(const tile_target& t, const tile_brush& brush) {
  const tile_group* g = brush.kind == tile_brush::kind_t::stamp ? t.ts->group(brush.id) : nullptr;
  return g && g->block_depth ? g : nullptr;
}

/// @brief What the eraser clears with a block brush: the whole block of the
///        brush over @p cell on @p level (nothing with @p exact, which erases
///        single faces), as writes of 0.
std::vector<wall_write> erased_block(
    const tile_target& t, const tile_brush& brush, tile_coord cell, int32_t level, bool exact) {
  if (exact || !block_brush(t, brush))
    return {};
  std::vector<wall_write> out = find_block_over(*t.map, *t.ts, cell, brush.id, level);
  for (wall_write& w : out)
    w.value = 0;
  return out;
}

/// @brief The tile tool on a map's faces (spec/53_view_directions
///        DESIGN section 4). Walls: the slot at the bottom of the hovered cell,
///        runs along the screen's horizontal axis, stamps rising level by
///        level. Floors above level 0 and block tops (4.1): the hovered cell
///        on that floor's plane, stamps laid flat. Sides: all four faces of
///        each block of a square brush or rectangle; a stamp gives each face
///        the column that falls on it along that face's run. A block stamp
///        stands on the hovered cell whatever the surface.
void handle_wall_tool(wish::imgui_renderer& r, const wish::context& s, gizmo_drag_state& state, context& gs,
    const tile_target& t, const view_2d& view, tile_tool tool, int32_t scene_view) {
  ImGuiIO& io = ImGui::GetIO();
  const bool exact = io.KeyShift;
  const tile_brush brush = gs.editor_manager->current_tile_brush();
  const int32_t size = gs.editor_manager->tile_brush_size();
  const tile_surface surface = gs.editor_manager->current_tile_surface();
  const bool floors =
      surface == tile_surface::floor || surface == tile_surface::top || surface == tile_surface::ramp;
  const bool sides = surface == tile_surface::sides;
  const tile_group* block = block_brush(t, brush);
  // Walls paint runs; floors and blocks paint areas.
  const bool area = floors || sides || block;
  const int32_t level = painted_level(*gs.editor_manager);
  const tile_coord cell = level_cell(t, view, to_vec(io.MousePos), level);
  // A stroke keeps to the side of the blocks and the ramp it began on.
  bool turns = false;
  if (!state.tile_stroke) {
    state.tile_heading = area ? quarter_heading(view.heading) : wall_heading(t, view, to_vec(io.MousePos), level, cell);
    state.tile_ramp = painted_ramp(*gs.editor_manager, t, view, cell, level, turns);
  }
  const view_heading heading = state.tile_heading;
  const tile_coord step = wall_run_step(heading);
  const tile_coord down = wall_run_step(turned_heading(heading, 1));
  ImDrawList* dl = ImGui::GetWindowDrawList();
  auto ghost = [&](std::vector<wall_write> writes, bool images) {
    draw_wall_ghosts(r, s, dl, view, t, writes, images);
    tile_preview preview;
    preview.walls = std::move(writes);
    preview.wall_images = images;
    share_tile_preview(gs, t, scene_view, std::move(preview));
  };
  auto along = [&](tile_coord from, int32_t n) { return tile_coord{from.x + n * step.x, from.y + n * step.y}; };
  auto below = [&](tile_coord from, int32_t n) { return tile_coord{from.x + n * down.x, from.y + n * down.y}; };
  // Ramps are floors that rise toward one side (spec/54).
  const face_ref floor_at{surface == tile_surface::ramp ? state.tile_ramp : tile_face::floor, level};
  // A stamp placed whole; on block sides it is split into columns instead.
  const bool stamped = brush.kind == tile_brush::kind_t::stamp && tool != tile_tool::erase && (!sides || block);

  auto id_at = [&](tile_coord c) {
    if (brush.kind == tile_brush::kind_t::terrain) {
      // Transitions are for floors: a terrain paints its full tiles.
      const std::vector<int32_t> full(kTileVertices, brush.id);
      return pick_weighted(t.ts->candidates(full), c, t.map->seed());
    }
    return brush.id;
  };
  // The stamp's layout laid on the floor, columns to the screen's right.
  auto floor_stamp = [&](tile_coord c) {
    std::vector<wall_write> out;
    const tile_group* whole = t.ts->group(brush.id);
    if (!whole || whole->kind != tile_group_kind::Stamp || whole->variants.empty())
      return out;
    const tile_group g = crop_stamp(*whole, brush.region);
    const size_t variant = brush.variant >= 0 && brush.variant < static_cast<int32_t>(g.variants.size())
        ? static_cast<size_t>(brush.variant)
        : 0;
    const auto& layout = g.variants[variant];
    for (size_t i = 0; i < layout.size(); ++i) {
      const int32_t col = static_cast<int32_t>(i) % g.size[0] - g.anchor[0];
      const int32_t row = static_cast<int32_t>(i) / g.size[0] - g.anchor[1];
      if (layout[i])
        out.push_back({below(along(c, col), row), floor_at, layout[i]});
    }
    return out;
  };
  // The faces of the block at @p c painted from the view @p h.
  auto face_writes = [&](tile_coord c, view_heading h, tile_tool how) {
    if (how == tile_tool::erase)
      return erase_wall(*t.map, c, h, exact, level);
    const tile_edge slot = wall_slot(c, h);
    if (brush.kind == tile_brush::kind_t::stamp) {
      const tile_group* g = t.ts->group(brush.id);
      if (!g)
        return std::vector<wall_write>{};
      stamp_region column = brush.region;
      if (column[2] <= 0 || column[3] <= 0)
        column = {0, 0, g->size[0], g->size[1]};
      const tile_coord run = wall_run_step(h);
      const int32_t width = std::max(column[2], 1);
      column[0] += ((c.x * run.x + c.y * run.y) % width + width) % width;
      column[2] = 1;
      return place_wall_stamp(*t.ts, c, h, brush.id, brush.variant, t.map->seed(), column, level);
    }
    const int32_t id = id_at(slot.cell);
    return id ? std::vector<wall_write>{{slot.cell, {slot.face, level}, id}} : std::vector<wall_write>{};
  };
  auto surface_writes = [&](tile_coord c, tile_tool how) {
    if (block && how != tile_tool::erase)
      return place_wall_stamp(*t.ts, c, heading, brush.id, brush.variant, t.map->seed(), brush.region, level);
    if (floors) {
      if (how == tile_tool::erase) {
        // The ramp tool erases a ramp of any direction.
        const face_ref gone{surface == tile_surface::ramp ? t.map->ramp_at(c, level) : tile_face::floor, level};
        if (gone.is_default()) { // the ground, reached with a block brush
          const paint_result r = erase_cells(*t.map, *t.ts, {c}, !exact);
          std::vector<wall_write> out;
          for (tile_coord e : r.cells)
            out.push_back({e, gone, 0});
          return out;
        }
        return is_floor_like(gone.face) && t.map->get_tile(c, std::nullopt, gone)
            ? std::vector<wall_write>{{c, gone, 0}}
            : std::vector<wall_write>{};
      }
      if (brush.kind == tile_brush::kind_t::stamp)
        return floor_stamp(c);
      const int32_t id = id_at(c);
      return id ? std::vector<wall_write>{{c, floor_at, id}} : std::vector<wall_write>{};
    }
    if (sides) {
      std::vector<wall_write> out;
      for (const view_heading h :
          {view_heading::north, view_heading::east, view_heading::south, view_heading::west}) {
        const auto one = face_writes(c, h, how);
        out.insert(out.end(), one.begin(), one.end());
      }
      return out;
    }
    if (how != tile_tool::erase && brush.kind == tile_brush::kind_t::stamp)
      return place_wall_stamp(*t.ts, c, heading, brush.id, brush.variant, t.map->seed(), brush.region, level);
    return face_writes(c, heading, how);
  };
  auto writes_at = [&](tile_coord c, tile_tool how) {
    if (how != tile_tool::erase)
      return surface_writes(c, how);
    if (auto whole = erased_block(t, brush, c, level, exact); !whole.empty())
      return whole;
    auto out = surface_writes(c, how);
    return exact ? out : with_whole_blocks(*t.map, *t.ts, std::move(out));
  };
  auto brush_writes = [&](tile_coord c) {
    std::vector<wall_write> out;
    const int32_t n = stamped ? 1 : size;
    // A wall brush is a run; a floor or block brush a square.
    for (int32_t j = 0; j < (area ? n : 1); ++j)
      for (int32_t i = 0; i < n; ++i) {
        const auto one = writes_at(below(along(c, i - n / 2), area ? j - n / 2 : 0), tool);
        out.insert(out.end(), one.begin(), one.end());
      }
    return out;
  };
  // The run from the stroke's start to the hovered column.
  auto rect_writes = [&] {
    const tile_coord start = state.tile_rect_start;
    if (block) {
      // As many whole blocks as fit, along the map's own axes.
      std::vector<wall_write> out;
      const int32_t width = block->size[0] - block->block_depth, depth = block->block_depth;
      for (int32_t y = std::min(start.y, cell.y); y + depth - 1 <= std::max(start.y, cell.y); y += depth)
        for (int32_t x = std::min(start.x, cell.x); x + width - 1 <= std::max(start.x, cell.x); x += width) {
          const auto one = writes_at({x + block->anchor[0], y + block->anchor[1]}, tile_tool::brush);
          out.insert(out.end(), one.begin(), one.end());
        }
      return out;
    }
    const int32_t end = (cell.x - start.x) * step.x + (cell.y - start.y) * step.y;
    // Floors and blocks fill the rectangle; walls only its run.
    const int32_t depth = area ? (cell.x - start.x) * down.x + (cell.y - start.y) * down.y : 0;
    int32_t width = 1, height = 1;
    if (stamped)
      if (const tile_group* g = t.ts->group(brush.id)) {
        width = std::max(crop_stamp(*g, brush.region).size[0], 1);
        height = std::max(crop_stamp(*g, brush.region).size[1], 1);
      }
    std::vector<wall_write> out;
    for (int32_t j = std::min(0, depth); j <= std::max(0, depth); j += height)
      for (int32_t i = std::min(0, end); i <= std::max(0, end); i += width) {
        const auto one = writes_at(below(along(start, i), j), tile_tool::brush);
        out.insert(out.end(), one.begin(), one.end());
      }
    return out;
  };
  auto overlaps_last = [&](const std::vector<wall_write>& writes) {
    for (const wall_write& w : writes)
      if (std::find(state.tile_last_stamp.begin(), state.tile_last_stamp.end(), w.cell) !=
          state.tile_last_stamp.end())
        return true;
    return false;
  };
  auto remember = [&](const std::vector<wall_write>& writes) {
    state.tile_last_stamp.clear();
    for (const wall_write& w : writes)
      state.tile_last_stamp.push_back(w.cell);
  };

  if (state.tile_stroke) {
    if (tool == tile_tool::rect) {
      const std::vector<wall_write> preview = rect_writes();
      ghost(preview, true);
      if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        apply_wall_stroke(state, t, preview);
        commit_tile_stroke(state, gs);
      }
      return;
    }
    if (!(cell == state.tile_last)) {
      const auto path = t.map->grid(t.ts).line(state.tile_last, cell);
      for (size_t i = 1; i < path.size(); ++i) {
        const std::vector<wall_write> next = brush_writes(path[i]);
        if (stamped && tool == tile_tool::brush) {
          if (overlaps_last(next))
            continue;
          remember(next);
        }
        apply_wall_stroke(state, t, next);
      }
      state.tile_last = cell;
    }
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left) || !ImGui::IsMouseDown(ImGuiMouseButton_Left))
      commit_tile_stroke(state, gs);
    return;
  }
  if (!ImGui::IsItemHovered())
    return;

  // The ghost of the next turn would hide the ramp a click just painted.
  if (tool != tile_tool::pick)
    ghost(brush_writes(cell), !(turns && surface == tile_surface::ramp));
  if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    return;
  state.tile_target = t.ref;
  state.wall_old.clear();
  state.tile_last_stamp.clear();
  // The picker and fill read a ramp of any direction under the pointer.
  const tile_face hovered_ramp = surface == tile_surface::ramp ? t.map->ramp_at(cell, level) : tile_face::floor;
  const tile_edge slot = floors ? tile_edge{cell, is_ramp(hovered_ramp) ? hovered_ramp : floor_at.face}
                                : wall_slot(cell, heading);
  switch (tool) {
  case tile_tool::pick: {
    const tile_def* def = t.ts->tile(t.map->get_tile(slot.cell, std::nullopt, {slot.face, level}) & kTileIdMask);
    if (!def)
      break;
    const tile_group* g = t.ts->group(def->group);
    tile_brush picked{tile_brush::kind_t::tile, def->id, -1};
    if (!exact && g)
      picked = {g->kind == tile_group_kind::Stamp ? tile_brush::kind_t::stamp : tile_brush::kind_t::terrain, g->id, -1};
    gs.editor_manager->set_tile_brush(picked);
    break;
  }
  case tile_tool::fill: {
    // The unbroken run of one value along the wall line, or the connected
    // area of one value on a raised floor.
    const face_ref at{slot.face, level};
    const int32_t value = t.map->get_tile(slot.cell, std::nullopt, at);
    if (!value || brush.kind == tile_brush::kind_t::stamp)
      break;
    std::vector<wall_write> writes;
    if (area) {
      std::set<std::pair<int32_t, int32_t>> seen{{slot.cell.x, slot.cell.y}};
      std::vector<tile_coord> open{slot.cell};
      while (!open.empty() && seen.size() < 4096) {
        const tile_coord c = open.back();
        open.pop_back();
        const auto one = writes_at(c, tile_tool::brush);
        writes.insert(writes.end(), one.begin(), one.end());
        for (const tile_coord next : {tile_coord{c.x + 1, c.y}, tile_coord{c.x - 1, c.y}, tile_coord{c.x, c.y + 1},
                 tile_coord{c.x, c.y - 1}})
          if (t.map->get_tile(next, std::nullopt, at) == value && seen.insert({next.x, next.y}).second)
            open.push_back(next);
      }
      apply_wall_stroke(state, t, writes);
      commit_tile_stroke(state, gs);
      break;
    }
    for (const int sign : {1, -1})
      for (int32_t i = sign == 1 ? 0 : 1; i < 4096; ++i) {
        const tile_coord c = along(slot.cell, sign * i);
        if (t.map->get_tile(c, std::nullopt, at) != value)
          break;
        writes.push_back({c, at, id_at(c)});
      }
    apply_wall_stroke(state, t, writes);
    commit_tile_stroke(state, gs);
    break;
  }
  case tile_tool::rect:
    state.tile_stroke = true;
    state.tile_rect_start = cell;
    break;
  case tile_tool::brush:
  case tile_tool::erase: {
    state.tile_stroke = true;
    state.tile_last = cell;
    const std::vector<wall_write> first = brush_writes(cell);
    if (stamped && tool == tile_tool::brush)
      remember(first);
    apply_wall_stroke(state, t, first);
    break;
  }
  case tile_tool::none:
    break;
  }
}

/**
 * @brief The Scene view's tile tool (spec/30_tilemaps/DESIGN.md section
 *        6.1): grid overlay, brush preview, and brush/rectangle/fill/
 *        erase/picker input on the selected tilemap, each stroke committed
 *        as one undoable `set_tiles` call. Alt held picks; Shift paints
 *        exact (no transitions) or erases single stamp pieces.
 */
/// @brief The tile tool in a side view (spec/55_side_view/DESIGN.md section
///        4): the painted plane is columns along the screen and levels up it,
///        on the depth row or column its slice control names. Brush and rectangle cover
///        areas of that plane; stamps rise level by level.
void handle_side_tool(wish::imgui_renderer& r, const wish::context& s, gizmo_drag_state& state, context& gs,
    const tile_target& t, const view_2d& view, tile_tool tool, int32_t scene_view) {
  ImGuiIO& io = ImGui::GetIO();
  const view_heading heading = view.heading;
  const tile_coord step = wall_run_step(heading);
  const tile_coord down = wall_run_step(turned_heading(heading, 1));
  const tile_brush brush = gs.editor_manager->current_tile_brush();
  const tile_surface surface = gs.editor_manager->current_tile_surface();
  const int32_t slice = gs.editor_manager->tile_slice(slice_axis(view.pitch, heading));
  const int32_t size = gs.editor_manager->tile_brush_size();
  const float cell_height = level_height(t, 1);
  if (cell_height <= 0.0f)
    return;
  const tile_group* block = block_brush(t, brush);

  // The paint plane: x is a cell's place along the screen, y its level.
  const transform2d map_world = t.map->world_transform();
  const vec2 cell_size{t.map->grid(t.ts).cell_size().x * std::abs(map_world.m00),
      t.map->grid(t.ts).cell_size().y * std::abs(map_world.m11)};
  const float row = facing_row(view, {map_world.tx, map_world.ty}, cell_size, slice);
  const vec2 on_plane = view.point_on_row(to_vec(io.MousePos), row);
  const tile_coord under = t.map->world_to_cell(t.ts, view.unturn({on_plane.x, row}));
  const tile_coord hovered{
      under.x * step.x + under.y * step.y, static_cast<int32_t>(std::floor(on_plane.y / cell_height))};
  auto ground_cell = [&](int32_t column) {
    tile_coord c{column * step.x, column * step.y};
    if (down.x != 0)
      c.x = slice;
    else
      c.y = slice;
    return c;
  };

  bool turns = false;
  if (!state.tile_stroke)
    state.tile_ramp = painted_ramp(*gs.editor_manager, t, view, ground_cell(hovered.x), hovered.y, turns);

  std::vector<view_heading> sides{heading};
  if (surface == tile_surface::sides)
    sides = {view_heading::north, view_heading::east, view_heading::south, view_heading::west};
  // The faces painted at @p at; those @p there already include a ramp of any
  // direction.
  auto face_refs = [&](tile_coord at, bool there = false) {
    std::vector<std::pair<tile_coord, face_ref>> out;
    const tile_coord c = ground_cell(at.x);
    if (surface == tile_surface::ramp) {
      const tile_face ramp = there ? t.map->ramp_at(c, at.y) : state.tile_ramp;
      out.push_back({c, {is_ramp(ramp) ? ramp : state.tile_ramp, at.y}});
    } else if (surface == tile_surface::floor || surface == tile_surface::top) {
      out.push_back({c, {tile_face::floor, at.y + (surface == tile_surface::top ? 1 : 0)}});
    } else {
      for (const view_heading h : sides) {
        const tile_edge edge = wall_slot(c, h);
        out.push_back({edge.cell, {edge.face, at.y}});
      }
    }
    return out;
  };
  auto writes_at = [&](tile_coord at, tile_tool how) {
    std::vector<wall_write> out;
    if (how != tile_tool::erase && block)
      return place_wall_stamp(
          *t.ts, ground_cell(at.x), heading, brush.id, brush.variant, t.map->seed(), brush.region, at.y);
    if (how != tile_tool::erase && brush.kind == tile_brush::kind_t::stamp) {
      if (surface != tile_surface::floor && surface != tile_surface::top && surface != tile_surface::ramp)
        for (const view_heading h : sides) {
          const auto one = place_wall_stamp(
              *t.ts, ground_cell(at.x), h, brush.id, brush.variant, t.map->seed(), brush.region, at.y);
          out.insert(out.end(), one.begin(), one.end());
        }
      return out;
    }
    if (how == tile_tool::erase)
      if (auto whole = erased_block(t, brush, ground_cell(at.x), at.y, io.KeyShift); !whole.empty())
        return whole;
    for (const auto& [c, ref] : face_refs(at, how == tile_tool::erase)) {
      int32_t value = 0;
      if (how != tile_tool::erase) {
        value = brush.id;
        if (brush.kind == tile_brush::kind_t::terrain) {
          const std::vector<int32_t> full(kTileVertices, brush.id);
          value = pick_weighted(t.ts->candidates(full), {at.x, at.y}, t.map->seed());
        }
        if (!value)
          continue;
      } else if (!t.map->get_tile(c, std::nullopt, ref)) {
        continue;
      }
      out.push_back({c, ref, value});
    }
    if (how == tile_tool::erase && !io.KeyShift)
      return with_whole_blocks(*t.map, *t.ts, std::move(out));
    return out;
  };
  const bool stamped = brush.kind == tile_brush::kind_t::stamp && tool != tile_tool::erase;
  auto append = [](std::vector<wall_write>& out, const std::vector<wall_write>& more) {
    out.insert(out.end(), more.begin(), more.end());
  };
  // Facing faces take terrain with its transitions (Shift: full tiles only).
  auto autotiles = [&](tile_tool how) {
    return how != tile_tool::erase && brush.kind == tile_brush::kind_t::terrain && !io.KeyShift &&
        surface != tile_surface::floor && surface != tile_surface::top && surface != tile_surface::ramp;
  };
  auto terrain_writes = [&](const std::vector<tile_coord>& cells) {
    const paint_result painted = paint_plane_terrain(*t.map, *t.ts, cells, brush.id, t.map->seed(), [&](tile_coord p) {
      const tile_edge edge = wall_slot(ground_cell(p.x), heading);
      return std::pair<tile_coord, face_ref>{edge.cell, {edge.face, p.y}};
    });
    std::vector<wall_write> out;
    for (size_t i = 0; i < painted.cells.size(); ++i)
      for (const auto& [c, ref] : face_refs(painted.cells[i]))
        out.push_back({c, ref, painted.ids[i]});
    return out;
  };
  auto paint_cells = [&](const std::vector<tile_coord>& cells, tile_tool how) {
    if (autotiles(how))
      return terrain_writes(cells);
    std::vector<wall_write> out;
    for (tile_coord p : cells)
      append(out, writes_at(p, how));
    return out;
  };
  auto brush_writes = [&](tile_coord at) {
    std::vector<tile_coord> cells;
    const int32_t n = stamped ? 1 : size;
    for (int32_t j = 0; j < n; ++j)
      for (int32_t i = 0; i < n; ++i)
        cells.push_back({at.x + i - n / 2, at.y - (j - n / 2)});
    return paint_cells(cells, tool);
  };
  auto rect_writes = [&] {
    const tile_coord a = state.tile_rect_start;
    int32_t width = 1, rows = 1;
    if (stamped)
      if (const tile_group* g = t.ts->group(brush.id)) {
        width = std::max(crop_stamp(*g, brush.region).size[0], 1);
        rows = std::max(crop_stamp(*g, brush.region).size[1], 1);
      }
    if (block) {
      width = down.x != 0 ? block->block_depth : block->size[0] - block->block_depth;
      rows = block->size[1] - block->block_depth;
    }
    std::vector<tile_coord> cells;
    for (int32_t y = std::min(a.y, hovered.y); y <= std::max(a.y, hovered.y); y += rows)
      for (int32_t x = std::min(a.x, hovered.x); x <= std::max(a.x, hovered.x); x += width)
        cells.push_back({x, y});
    return paint_cells(cells, tile_tool::brush);
  };

  ImDrawList* dl = ImGui::GetWindowDrawList();
  auto ghost = [&](std::vector<wall_write> writes, bool images) {
    draw_wall_ghosts(r, s, dl, view, t, writes, images);
    tile_preview preview;
    preview.walls = std::move(writes);
    preview.wall_images = images;
    share_tile_preview(gs, t, scene_view, std::move(preview));
  };
  if (state.tile_stroke) {
    if (tool == tile_tool::rect) {
      const std::vector<wall_write> preview = rect_writes();
      ghost(preview, true);
      if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        apply_wall_stroke(state, t, preview);
        commit_tile_stroke(state, gs);
      }
      return;
    }
    if (!(hovered == state.tile_last)) {
      // Every plane cell between the last and this one.
      const tile_coord from = state.tile_last;
      const int32_t n = std::max(std::abs(hovered.x - from.x), std::abs(hovered.y - from.y));
      for (int32_t i = 1; i <= n; ++i)
        if (!stamped)
          apply_wall_stroke(state, t,
              brush_writes({from.x + (hovered.x - from.x) * i / n, from.y + (hovered.y - from.y) * i / n}));
      state.tile_last = hovered;
    }
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left) || !ImGui::IsMouseDown(ImGuiMouseButton_Left))
      commit_tile_stroke(state, gs);
    return;
  }
  if (!ImGui::IsItemHovered())
    return;
  if (tool != tile_tool::pick)
    ghost(brush_writes(hovered), !(turns && surface == tile_surface::ramp));
  if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    return;
  state.tile_target = t.ref;
  state.wall_old.clear();
  state.tile_last_stamp.clear();
  const auto [cell, at] = face_refs(hovered, true).front();
  switch (tool) {
  case tile_tool::pick: {
    const tile_def* def = t.ts->tile(t.map->get_tile(cell, std::nullopt, at) & kTileIdMask);
    if (!def)
      break;
    const tile_group* g = t.ts->group(def->group);
    tile_brush picked{tile_brush::kind_t::tile, def->id, -1};
    if (!io.KeyShift && g)
      picked = {g->kind == tile_group_kind::Stamp ? tile_brush::kind_t::stamp : tile_brush::kind_t::terrain, g->id, -1};
    gs.editor_manager->set_tile_brush(picked);
    break;
  }
  case tile_tool::fill: {
    const int32_t value = t.map->get_tile(cell, std::nullopt, at);
    if (!value || brush.kind == tile_brush::kind_t::stamp)
      break;
    auto value_at = [&](tile_coord p) {
      const auto [c, ref] = face_refs(p, true).front();
      return t.map->get_tile(c, std::nullopt, ref);
    };
    std::set<std::pair<int32_t, int32_t>> seen{{hovered.x, hovered.y}};
    std::vector<tile_coord> open{hovered};
    std::vector<tile_coord> region;
    while (!open.empty() && seen.size() < 4096) {
      const tile_coord p = open.back();
      open.pop_back();
      region.push_back(p);
      for (const tile_coord next : {tile_coord{p.x + 1, p.y}, tile_coord{p.x - 1, p.y}, tile_coord{p.x, p.y + 1},
               tile_coord{p.x, p.y - 1}})
        if (value_at(next) == value && seen.insert({next.x, next.y}).second)
          open.push_back(next);
    }
    apply_wall_stroke(state, t, paint_cells(region, tile_tool::brush));
    commit_tile_stroke(state, gs);
    break;
  }
  case tile_tool::rect:
    state.tile_stroke = true;
    state.tile_rect_start = hovered;
    break;
  case tile_tool::brush:
  case tile_tool::erase:
    state.tile_stroke = true;
    state.tile_last = hovered;
    apply_wall_stroke(state, t, brush_writes(hovered));
    break;
  case tile_tool::none:
    break;
  }
}

void draw_and_handle_tile_tool(wish::imgui_renderer& r, const wish::ui_element& node, const wish::context& s,
    const view_2d& base, int32_t scene_view) {
  auto& gs = const_cast<context&>(static_cast<const context&>(s));
  if (!gs.editor_manager)
    return;
  gizmo_drag_state& state = gizmo_state_for(node);
  auto target = selected_tilemap(gs);
  if (!target) {
    if (state.tile_stroke)
      commit_tile_stroke(state, gs);
    return;
  }
  if (ImGui::IsItemHovered()) {
    handle_tile_tool_keys(gs, *target);
    if (target->map->takes_structure(target->ts) && !state.tile_stroke) {
      auto& em = *gs.editor_manager;
      const bool next_surface = ImGui::IsKeyPressed(ImGuiKey_T, false);
      if (next_surface) // Floor, Wall, Sides, Top, Ramp
        em.set_tile_surface(static_cast<tile_surface>((static_cast<int>(em.current_tile_surface()) + 1) % 5));
      const bool highlight = ImGui::IsKeyPressed(ImGuiKey_H, false) && !ImGui::GetIO().KeyCtrl;
      if (highlight)
        em.set_highlight_tile_slice(!em.highlight_tile_slice());
      const int rise = (ImGui::IsKeyPressed(ImGuiKey_PageUp, false) ? 1 : 0) -
          (ImGui::IsKeyPressed(ImGuiKey_PageDown, false) ? 1 : 0);
      // The slice this view paints on.
      const tile_axis axis = slice_axis(base.pitch, base.heading);
      if (rise)
        em.set_tile_slice(axis, em.tile_slice(axis) + rise);
      if (next_surface || highlight || rise)
        em.notify_view_changed();
    }
  }
  tile_tool tool = gs.editor_manager->current_tile_tool();
  if (tool == tile_tool::none) {
    if (state.tile_stroke)
      commit_tile_stroke(state, gs);
    return;
  }
  ImGuiIO& io = ImGui::GetIO();
  if (io.KeyAlt && !state.tile_stroke)
    tool = tile_tool::pick;
  const bool exact = io.KeyShift;
  const tile_brush brush = gs.editor_manager->current_tile_brush();
  const int32_t size = gs.editor_manager->tile_brush_size();
  const view_2d view = object_view(base, *target->obj);
  const tile_grid grid = target->map->grid(target->ts);
  const transform2d world = target->map->world_transform();
  const tile_coord cell = level_cell(*target, view, to_vec(io.MousePos), 0);
  ImDrawList* dl = ImGui::GetWindowDrawList();
  if (!state.tile_stroke && !ImGui::IsItemHovered())
    draw_shared_ghosts(r, s, dl, gs, view, *target, scene_view);

  if (view.pitch == view_pitch::side) {
    // Only a map that takes walls has faces a side view can show.
    if (target->map->takes_structure(target->ts))
      handle_side_tool(r, s, state, gs, *target, view, tool, scene_view);
    return;
  }
  const int32_t level = target->map->takes_structure(target->ts) ? painted_level(*gs.editor_manager) : 0;
  // Under perspective the active plane's grid is already drawn.
  if (gs.editor_manager->show_tile_grid() && view.perspective == 0.0f) {
    // The grid of the active level lies that many cells up the screen.
    view_2d raised = view;
    raised.lift += level_height(*target, level);
    draw_tile_grid(dl, raised, *target);
  }
  // A block brush places and erases faces on every surface; the picker and
  // fill read the surface chosen.
  const bool block = block_brush(*target, brush) && tool != tile_tool::pick && tool != tile_tool::fill;
  if (target->map->takes_structure(target->ts) &&
      (gs.editor_manager->current_tile_surface() != tile_surface::floor || level != 0 || block)) {
    handle_wall_tool(r, s, state, gs, *target, view, tool, scene_view);
    return;
  }
  for (tile_coord c : state.tile_unresolved)
    draw_tile_outline(dl, view, world, grid.cell_polygon(c), IM_COL32(255, 40, 40, 255), 2.0f);

  auto brush_cells = [&](tile_coord c) {
    return brush.kind == tile_brush::kind_t::stamp && tool != tile_tool::erase ? std::vector<tile_coord>{c}
                                                                               : grid.brush(c, size);
  };
  auto stamp_overlaps_last = [&](const paint_result& p) {
    for (tile_coord c : p.cells)
      if (std::find(state.tile_last_stamp.begin(), state.tile_last_stamp.end(), c) != state.tile_last_stamp.end())
        return true;
    return false;
  };

  // Continue or finish a stroke.
  if (state.tile_stroke) {
    if (tool == tile_tool::rect) {
      std::vector<tile_coord> area = brush.kind == tile_brush::kind_t::stamp
          ? stamp_anchors(*target, brush, state.tile_rect_start, cell)
          : rect_cells(state.tile_rect_start, cell);
      paint_result preview = tile_brush_result(*target, tool, brush, area, exact);
      draw_tile_ghosts(r, s, dl, view, *target, preview);
      share_tile_preview(gs, *target, scene_view, {.cells = preview.cells, .tiles = preview});
      if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        apply_tile_stroke(state, gs, *target, preview);
        commit_tile_stroke(state, gs);
      }
      return;
    }
    if (!(cell == state.tile_last)) {
      auto path = grid.line(state.tile_last, cell);
      for (size_t i = 1; i < path.size(); ++i) {
        paint_result step = tile_brush_result(*target, tool, brush, brush_cells(path[i]), exact);
        if (brush.kind == tile_brush::kind_t::stamp && tool == tile_tool::brush) {
          if (stamp_overlaps_last(step))
            continue;
          state.tile_last_stamp = step.cells;
        }
        apply_tile_stroke(state, gs, *target, step);
      }
      state.tile_last = cell;
    }
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left) || !ImGui::IsMouseDown(ImGuiMouseButton_Left))
      commit_tile_stroke(state, gs);
    return;
  }

  if (!ImGui::IsItemHovered())
    return;

  // Hover: brush outline and a ghost of what a click would paint.
  tile_preview preview;
  preview.cells = brush_cells(cell);
  for (tile_coord c : preview.cells)
    draw_tile_outline(dl, view, world, grid.cell_polygon(c), IM_COL32(255, 220, 60, 200), 1.5f);
  if (tool == tile_tool::brush || tool == tile_tool::erase) {
    preview.tiles = tile_brush_result(*target, tool, brush, preview.cells, exact);
    draw_tile_ghosts(r, s, dl, view, *target, preview.tiles);
  }
  share_tile_preview(gs, *target, scene_view, std::move(preview));

  if (!ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    return;
  state.tile_target = target->ref;
  state.tile_old.clear();
  state.tile_last_stamp.clear();
  switch (tool) {
  case tile_tool::pick:
    pick_tile_brush(gs, *target, cell, exact);
    break;
  case tile_tool::fill: {
    std::vector<tile_coord> region = fill_region(*target->map, *target->ts, cell, brush.kind == tile_brush::kind_t::tile);
    if (brush.kind != tile_brush::kind_t::stamp) {
      apply_tile_stroke(state, gs, *target, tile_brush_result(*target, tile_tool::brush, brush, region, exact));
      commit_tile_stroke(state, gs);
    }
    break;
  }
  case tile_tool::rect:
    state.tile_stroke = true;
    state.tile_rect_start = cell;
    break;
  case tile_tool::brush:
  case tile_tool::erase: {
    state.tile_stroke = true;
    state.tile_last = cell;
    paint_result first = tile_brush_result(*target, tool, brush, brush_cells(cell), exact);
    if (brush.kind == tile_brush::kind_t::stamp && tool == tile_tool::brush)
      state.tile_last_stamp = first.cells;
    apply_tile_stroke(state, gs, *target, first);
    break;
  }
  case tile_tool::none:
    break;
  }
}

/// @brief The `TileStampPicker` drag in progress, in stamp cells.
class stamp_picker_state : public bison::userdata {
 public:
  bool dragging = false;
  tile_coord start{};
};

void draw_stamp_picker(wish::imgui_renderer& r, const wish::ui_element& node, const wish::context& s) {
  auto& gs = const_cast<context&>(static_cast<const context&>(s));
  if (!gs.editor_manager)
    return;
  tile_brush brush = gs.editor_manager->current_tile_brush();
  auto target = brush.kind == tile_brush::kind_t::stamp ? selected_tilemap(gs) : std::nullopt;
  const tile_group* g = target ? target->ts->group(brush.id) : nullptr;
  if (!g || g->variants.empty() || !target->atlas)
    return;
  auto state = std::dynamic_pointer_cast<stamp_picker_state>(node.getUserdata());
  if (!state) {
    state = std::make_shared<stamp_picker_state>();
    const_cast<wish::ui_element&>(node).setUserdata(state);
  }
  const auto& layout = g->variants[static_cast<size_t>(
      std::clamp<int32_t>(brush.variant, 0, static_cast<int32_t>(g->variants.size()) - 1))];
  const int32_t cols = g->size[0], rows = g->size[1];
  const float cell = static_cast<float>(std::max(node.get_as<int32_t>("cell"_key, 32), 8));
  const ImVec2 size{static_cast<float>(cols) * cell, static_cast<float>(rows) * cell};
  const float max_height = node.get_as<float>("max_height"_key, 480.0f);

  ImGui::TextUnformatted("Drag to paint part of the stamp");
  const float height = std::min(size.y, max_height) + ImGui::GetStyle().ScrollbarSize + 2.0f;
  if (ImGui::BeginChild("##stamp_picker", ImVec2(0.0f, height), ImGuiChildFlags_None,
          ImGuiWindowFlags_HorizontalScrollbar | ImGuiWindowFlags_NoMove)) {
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    ImGui::InvisibleButton("##cells", size);
    const vec2 page = target->atlas->page_size();
    for (size_t i = 0; i < layout.size() && cols > 0; ++i) {
      const tile_def* def = layout[i] ? target->ts->tile(layout[i]) : nullptr;
      const int32_t tile_image = def ? target->ts->image_at(*def, *target->atlas, 0.0) : -1;
      if (tile_image < 0)
        continue;
      const atlas_image_entry* entry = &target->atlas->image(tile_image);
      ImTextureID tex = resolve_atlas_page_texture(
          r, *target->atlas, target->ts->definition().atlas, atlas_channel::Albedo, entry->page, s);
      if (!tex)
        continue;
      const ImVec2 at{origin.x + static_cast<float>(static_cast<int32_t>(i) % cols) * cell,
          origin.y + static_cast<float>(static_cast<int32_t>(i) / cols) * cell};
      // Images larger than a tile are fitted into their cell.
      const float w = (entry->uv.max.x - entry->uv.min.x) * page.x;
      const float h = (entry->uv.max.y - entry->uv.min.y) * page.y;
      const float scale = cell / std::max(std::max(w, h), 1.0f);
      dl->AddImage(tex, at, ImVec2(at.x + w * scale, at.y + h * scale), ImVec2(entry->uv.min.x, entry->uv.min.y),
          ImVec2(entry->uv.max.x, entry->uv.max.y));
    }

    auto cell_at = [&](ImVec2 p) {
      return tile_coord{std::clamp(static_cast<int32_t>(std::floor((p.x - origin.x) / cell)), 0, cols - 1),
          std::clamp(static_cast<int32_t>(std::floor((p.y - origin.y) / cell)), 0, rows - 1)};
    };
    const tile_coord now = cell_at(ImGui::GetIO().MousePos);
    if (ImGui::IsItemActivated()) {
      state->dragging = true;
      state->start = now;
    }
    stamp_region shown = brush.region[2] > 0 ? brush.region : stamp_region{0, 0, cols, rows};
    if (state->dragging) {
      shown = {std::min(state->start.x, now.x), std::min(state->start.y, now.y),
          std::abs(now.x - state->start.x) + 1, std::abs(now.y - state->start.y) + 1};
      if (!ImGui::IsItemActive()) {
        state->dragging = false;
        brush.region = shown == stamp_region{0, 0, cols, rows} ? stamp_region{} : shown;
        gs.editor_manager->set_tile_brush(brush);
        const tile_tool tool = gs.editor_manager->current_tile_tool();
        if (tool == tile_tool::none || tool == tile_tool::pick || tool == tile_tool::erase)
          gs.editor_manager->set_tile_tool(tile_tool::brush);
      }
    }
    const ImVec2 lo{origin.x + static_cast<float>(shown[0]) * cell, origin.y + static_cast<float>(shown[1]) * cell};
    const ImVec2 hi{lo.x + static_cast<float>(shown[2]) * cell, lo.y + static_cast<float>(shown[3]) * cell};
    // Nothing is highlighted while the whole stamp is the brush.
    if (state->dragging || brush.region[2] > 0) {
      dl->AddRectFilled(lo, hi, IM_COL32(80, 160, 255, 60));
      dl->AddRect(lo, hi, IM_COL32(120, 190, 255, 255), 0.0f, 0, 2.0f);
    }
  }
  ImGui::EndChild();
}

/// @brief Makes the Scene view's image (the last ImGui item) a drop target
///        for prefabs dragged from the Assets panel ("GenieAsset" payloads
///        `PrefabAsset|<path>`): a drop instantiates the prefab under the
///        cursor, as a child of the selected object, keeping the selection
///        (`drop_prefab_at()`, spec/24_prefabs/DESIGN.md section 7.3).
void handle_prefab_drop(const wish::context& s, const view_2d& base, key_t scene_name) {
  if (!ImGui::BeginDragDropTarget())
    return;
  // Peek first so other asset kinds show no drop highlight.
  const ImGuiPayload* peek = ImGui::GetDragDropPayload();
  static constexpr std::string_view kPrefabPrefix = "PrefabAsset|";
  const bool is_prefab = peek && peek->IsDataType("GenieAsset") && peek->Data &&
      std::string_view(static_cast<const char*>(peek->Data), static_cast<size_t>(peek->DataSize))
              .substr(0, kPrefabPrefix.size()) == kPrefabPrefix;
  if (is_prefab) {
    if (const ImGuiPayload* accepted = ImGui::AcceptDragDropPayload("GenieAsset")) {
      const std::string text(static_cast<const char*>(accepted->Data), static_cast<size_t>(accepted->DataSize));
      // Same in-process mutation of the wlock'd session as
      // draw_and_handle_gizmo() below.
      auto& mut_gs = const_cast<context&>(static_cast<const context&>(s));
      drop_prefab_at(mut_gs, scene_name, text.substr(kPrefabPrefix.size()), base, to_vec(ImGui::GetMousePos()));
    }
  }
  ImGui::EndDragDropTarget();
}

/// @brief Sets the zoom of the Scene view @p node, showing @p base, to
///        @p new_zoom, keeping what a layer of scale @p anchor_scale shows
///        under @p mouse there: a ground point, or from the side a column and
///        height.
void zoom_view_at(wish::ui_element& node, const view_2d& base, float anchor_scale, float new_zoom, vec2 mouse) {
  const float new_layer_zoom = new_zoom * anchor_scale;
  node["camera_zoom"_key] = new_zoom;
  vec2_field_view camera_position_view(node["camera_position"_key]);
  if (base.pitch == view_pitch::side) {
    const vec2 screen_rel = mouse - base.origin - base.size * 0.5f;
    const float k = 1.0f / (base.zoom * anchor_scale) - 1.0f / new_layer_zoom;
    camera_position_view = base.camera + base.unturn_vector({screen_rel.x * k, 0.0f});
    node["camera_height"_key] = -base.lift - screen_rel.y * k;
    return;
  }
  // Ground positions move with the camera, so the difference is the shift
  // that keeps the point under the cursor (with perspective too).
  const view_2d anchor = base.for_scale(anchor_scale);
  view_2d zoomed = anchor;
  zoomed.zoom = new_layer_zoom;
  camera_position_view = base.camera + (anchor.to_world(mouse) - zoomed.to_world(mouse));
}

/// @brief Moves the camera of the Scene view @p node, showing @p base, so that
///        what a layer of scale @p anchor_scale shows follows the mouse, which
///        moved by @p moved to @p mouse; from the side, across and in height.
void pan_view(wish::ui_element& node, const view_2d& base, float anchor_scale, vec2 mouse, vec2 moved) {
  vec2_field_view camera_position_view(node["camera_position"_key]);
  if (base.pitch == view_pitch::side) {
    const float zoom = base.zoom * anchor_scale;
    node["camera_height"_key] = -base.lift + moved.y / zoom;
    camera_position_view = base.camera - base.unturn_vector({moved.x / zoom, 0.0f});
    return;
  }
  const view_2d anchor = base.for_scale(anchor_scale);
  camera_position_view = base.camera - (anchor.to_world(mouse) - anchor.to_world(mouse - moved));
}

/// @brief Draws the current tool's gizmo for the current selection (if any)
///        and drives its click-and-drag interaction, plus the "Pan" tool's
///        click-and-drag camera control and viewport click-to-select --
///        called once per `Viewport` render, right after its
///        `ImageWithBg()` composite so `ImGui::IsItemHovered()`/
///        `GetItemRectMin()` refer to that image. See
///        `spec/09_editor/DESIGN.md` for the full design.
/// @param sc          The rendered scene, for click-to-select's object
///                     lookup (the same one the caller already resolved).
/// @param base        The Viewport's on-screen base view (`on_item()`).
/// @param scene_name  @p sc's own lookup key, forwarded so a click-selected
///                     object's `object_ref` doesn't need to re-resolve it.
///
/// Pan and wheel zoom are anchored to the editor's active layer
/// (spec/25_camera_parallax/DESIGN.md section 5): its content stays under the
/// cursor. The gizmo uses the selected object's own layer view.
/// @brief The Scene view's right-click menu: create an object under the
///        selection (else in the active layer). A right drag still zooms.
void viewport_create_menu(context& gs, key_t scene_name) {
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) &&
      ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
    const ImVec2 drag = ImGui::GetMouseDragDelta(ImGuiMouseButton_Right); // zero below the drag threshold
    if (drag.x == 0.0f && drag.y == 0.0f)
      ImGui::OpenPopup("##viewport_create");
  }
  if (!ImGui::BeginPopup("##viewport_create"))
    return;
  ImGui::TextDisabled("Create");
  ImGui::Separator();
  for (const auto& [category, choices] : object_create_choices(gs.project_dir, gs.resource_dir))
    if (ImGui::BeginMenu(category.c_str())) {
      for (const create_choice& choice : choices) {
        ImGui::PushID(&choice);
        if (ImGui::MenuItem(choice.label.c_str()))
          create_under_selection(gs, scene_name, choice.tmpl);
        ImGui::PopID();
      }
      ImGui::EndMenu();
    }
  ImGui::EndPopup();
}

void draw_and_handle_gizmo(
    const wish::ui_element& node, const wish::context& s, const view_2d& base, scene& sc, key_t scene_name) {
  const auto& gs = static_cast<const context&>(s);
  if (!gs.editor_manager)
    return;
  // render_viewport() is handed a `const wish::context&` by render_fn's
  // uniform signature, but the underlying session object is the very same
  // one the render loop already holds wlock'd for the whole render pass
  // (spec/09_editor/DESIGN.md) -- mutating it here (editor_manager::execute(),
  // resolve_object()) is exactly as safe as this file's existing
  // `const_cast<ui_element&>(node)[...] = ...` field writes (see
  // DragFloat's identical pattern in wish's own imgui_ui_renderer.cpp).
  auto& mut_gs = const_cast<context&>(gs);

  viewport_create_menu(mut_gs, scene_name);

  gizmo_drag_state& state = gizmo_state_for(node);
  transform_tool tool = gs.editor_manager->current_tool();
  auto selection = gs.editor_manager->current_selection();
  const float camera_zoom = base.zoom;
  // Scale of the active layer: pan/zoom keep its content under the cursor
  // (1 for a screen-space layer, which cannot be panned).
  layer* active = active_layer_of(mut_gs, scene_name);
  const float anchor_scale = active ? active->parallax_scale() : 1.0f;

  // 0. Mouse-wheel zoom, any tool: keeps the active layer's point under the
  //    cursor fixed (zooms toward the pointer), clamped like the drag zoom.
  if (state.handle == gizmo_handle::none && ImGui::IsItemHovered() && ImGui::GetIO().MouseWheel != 0.0f) {
    const float wheel = ImGui::GetIO().MouseWheel;
    const float new_zoom = std::clamp(camera_zoom * std::pow(1.15f, wheel), kMinCameraZoom, kMaxCameraZoom);
    const vec2 mouse = to_vec(ImGui::GetMousePos());
    const view_2d anchor = base.for_scale(anchor_scale);
    zoom_view_at(const_cast<wish::ui_element&>(node), base, anchor_scale, new_zoom, mouse);
  }

  // 1. Continue or end whatever drag (if any) is already in progress. This
  //    runs before hit-testing a *new* interaction so a drag started last
  //    frame keeps tracking the mouse even if it has since left the
  //    viewport's bounds (ImGui::IsItemHovered() would go false) -- the
  //    same "capture until release" feel every real click-drag UI has.
  if (state.handle == gizmo_handle::camera_pan) {
    ImGuiIO& io = ImGui::GetIO();
    pan_view(const_cast<wish::ui_element&>(node), base, anchor_scale, to_vec(io.MousePos), to_vec(io.MouseDelta));
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
      state.handle = gizmo_handle::none;
    return;
  }
  if (state.handle == gizmo_handle::camera_zoom) {
    ImGuiIO& io = ImGui::GetIO();
    float factor = std::exp(-io.MouseDelta.y * kCameraZoomDragSpeed);
    float new_zoom = std::clamp(camera_zoom * factor, kMinCameraZoom, kMaxCameraZoom);
    const_cast<wish::ui_element&>(node)["camera_zoom"_key] = new_zoom;
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Right))
      state.handle = gizmo_handle::none;
    return;
  }
  if (state.handle == gizmo_handle::rect_edit) {
    update_rect_drag(state, mut_gs, base);
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
      commit_rect_drag(state, mut_gs);
  } else if (state.handle == gizmo_handle::light_edit) {
    update_light_drag(state, mut_gs, base);
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
      commit_light_drag(state, mut_gs);
  } else if (state.handle != gizmo_handle::none) {
    update_gizmo_drag(state, mut_gs, base);
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
      commit_gizmo_drag(state, mut_gs);
    // Fall through to redraw below at the position/rotation/scale just
    // applied above -- no one-frame lag between dragging and redrawing.
  }

  // 2. Draw the gizmo for the current tool/selection, if any.
  std::optional<shown_gizmo> gizmo;

  std::vector<std::pair<object_ref, object*>> targets;
  bool orbit = false;
  if (tool != transform_tool::none && tool != transform_tool::bone && tool != transform_tool::rect && selection)
    targets = transform_targets(mut_gs);
  if (tool == transform_tool::rect && selection) {
    ui_rect_component* rc = nullptr;
    if (object* obj = rect_tool_target(mut_gs, &rc))
      draw_rect_tool(ImGui::GetWindowDrawList(), object_view(base, *obj), *obj, *rc,
          state.handle == gizmo_handle::rect_edit ? state.rect_part : ui::rect_handle::none);
  }
  {
    light_component* light = nullptr;
    if (object* obj = light_gizmo_target(mut_gs, &light)) {
      const view_2d light_view = light_gizmo_view(base, *obj, *light);
      const light_part active = state.handle == gizmo_handle::light_edit ? state.light_handle : light_part::none;
      // Clipped to the Viewport image so the gizmo never spills over the
      // toolbars around it.
      ImDrawList* dl = ImGui::GetWindowDrawList();
      dl->PushClipRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), true);
      if (light->light_type() == "Directional"_key)
        draw_sun_gizmo(dl, light_view, sun_shape_of(light_view, *obj, *light), active);
      else
        draw_spot_gizmo(dl, light_view, spot_shape_of(light_view, *obj, *light), active);
      dl->PopClipRect();
    }
  }
  if (selection) {
    if (object* obj = resolve_object(mut_gs, *selection)) {
      auto* viewer = dynamic_cast<vision_component*>(obj->find_component("VisionComponent"_key));
      if (viewer && viewer->enabled()) {
        sc.for_each_component<vision_component>("VisionComponent"_key, [&](layer& lyr, object& o, vision_component&) {
          if (&o != obj)
            return;
          ImDrawList* dl = ImGui::GetWindowDrawList();
          dl->PushClipRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), true);
          draw_viewer_gizmo(dl, object_view(base, *obj), lyr, *obj, *viewer);
          dl->PopClipRect();
        });
      }
    }
  }
  std::vector<bone_joint> bones;
  if (tool == transform_tool::bone && selection) {
    bones = collect_bones(mut_gs, *selection, base);
    draw_bones(ImGui::GetWindowDrawList(), bones, resolve_object(mut_gs, *selection));
  }
  {
    if (!targets.empty()) {
      // The gizmo sits on the primary object, or on the center of the
      // selection; with several objects, the pivot mode decides how rotate
      // and scale treat their positions.
      object* obj = targets.front().second;
      const pivot_mode mode = gs.editor_manager->current_pivot_mode();
      const bool side = object_view(base, *obj).pitch == view_pitch::side;
      transform2d world = obj->world_transform();
      vec2 pivot_world = world.apply({0.0f, 0.0f});
      vec2 axis_x = safe_normalized(world.apply_vector({1.0f, 0.0f}), {1.0f, 0.0f});
      vec2 axis_y = safe_normalized(world.apply_vector({0.0f, 1.0f}), {0.0f, 1.0f});
      if (targets.size() > 1) {
        // From the side, turning a group would move objects in depth.
        orbit = mode != pivot_mode::individual && !side;
        if (mode == pivot_mode::center) {
          vec2 lo = pivot_world, hi = pivot_world;
          for (const auto& target : targets) {
            const vec2 p = target.second->world_transform().apply({0.0f, 0.0f});
            lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
            hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
          }
          // Mid-drag the gizmo stays where the drag began (plus a move's
          // delta, which shifts the center itself).
          pivot_world = (lo + hi) * 0.5f;
          if (state.handle == gizmo_handle::rotate || state.handle == gizmo_handle::scale_x ||
              state.handle == gizmo_handle::scale_y || state.handle == gizmo_handle::scale_free)
            pivot_world = state.pivot_world;
        }
      }
      if (gs.editor_manager->current_gizmo_space() == gizmo_space::world) {
        axis_x = {1.0f, 0.0f};
        axis_y = {0.0f, 1.0f};
      }
      // Rotation and scale act on what is drawn: on a billboard in its own
      // plane, which faces the viewer, else (and to move a group's objects
      // about its pivot) on the ground.
      const bool moves = tool == transform_tool::move;
      const bool standing = side || (!moves && !orbit && drawn_upright(*obj));
      gizmo = shown_gizmo{make_gizmo_frame(base, *obj, pivot_world, standing),
          make_gizmo_frame(base, *obj, pivot_world, true), pivot_world, {}};
      const float arm = kGizmoArmLength / gizmo->plane.view.zoom;
      if (moves)
        gizmo->axes = move_axes(gizmo->plane, gizmo->standing, pivot_world, axis_x, axis_y);
      else if (tool == transform_tool::scale)
        gizmo->axes = {
            {gizmo_handle::scale_x, axis_x, gizmo->plane.screen(pivot_world + axis_x * arm), kGizmoAxisXColor},
            {gizmo_handle::scale_y, axis_y, gizmo->plane.screen(pivot_world + axis_y * arm), kGizmoAxisYColor}};

      ImDrawList* dl = ImGui::GetWindowDrawList();
      dl->PushClipRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), true);
      if (tool == transform_tool::rotate)
        draw_rotate_gizmo(dl, gizmo->plane, pivot_world, axis_x, state.handle == gizmo_handle::rotate);
      else
        draw_move_or_scale_gizmo(dl, tool, gizmo->plane.screen(pivot_world), gizmo->axes, state.handle);
      dl->PopClipRect();
    }
  }

  // 3. Try to start a new interaction this frame -- only once nothing else
  //    is being dragged, and only while hovering the viewport image itself
  //    (see IsItemHovered()'s doc comment on why step 1 above doesn't need
  //    this same check for an *ongoing* drag).
  if (state.handle == gizmo_handle::none && ImGui::IsItemHovered()) {
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && tile_tool_owns_clicks(mut_gs)) {
      // The tile tool paints instead (draw_and_handle_tile_tool()).
    } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) &&
        try_begin_light_drag(state, mut_gs, base, ImGui::GetMousePos())) {
      // Grabbed a handle of the selected light's gizmo; no click-to-select.
    } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && tool == transform_tool::rect &&
        try_begin_rect_drag(state, mut_gs, base, ImGui::GetMousePos())) {
      // Grabbed the selected UI element's rect; no click-to-select.
    } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
      if (gizmo) {
        try_begin_gizmo_drag(state, tool, targets, orbit, base, *gizmo, ImGui::GetMousePos(),
            gs.editor_manager->current_gizmo_space() == gizmo_space::world);
      }
      // Click-to-select: whenever the click didn't grab a gizmo handle --
      // either because there was no gizmo to grab (no selection, or the
      // "Pan" tool), or because it missed every handle -- try selecting
      // whatever object is under the cursor instead. Runs regardless of
      // which tool is active, matching Unity's own "click a different
      // object while a transform tool is active re-selects it" behavior.
      // A component icon (light, audio source...) wins over what is drawn
      // under it: it is small and exists to be clicked.
      if (const bone_joint* joint = hit_bone(bones, ImGui::GetMousePos())) {
        mut_gs.editor_manager->select(object_ref{scene_name, joint->obj->id()});
        begin_bone_drag(state, mut_gs, scene_name, *joint, base);
      } else if (state.handle == gizmo_handle::none &&
          !try_select_viewport_icon_at(mut_gs, sc, scene_name, base, ImGui::GetMousePos()))
        try_select_object_at(mut_gs, sc, scene_name, base, to_vec(ImGui::GetMousePos()));
      if (tool == transform_tool::none) {
        // "Pan" tool (spec/09_editor/DESIGN.md's "Camera pan/zoom" section):
        // click-drag with no transform tool selected moves/scales the camera
        // instead of any object. Still armed after a click-to-select above -- a
        // plain click (no subsequent movement) only selects, since a zero-delta
        // "drag" never actually moves the camera.
        state.handle = gizmo_handle::camera_pan;
      }
    } else if (tool == transform_tool::none && ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
      state.handle = gizmo_handle::camera_zoom;
    }
  }
}

// ── Curve editor (Inspector's ParticleCurve-tagged field widget, milestone
// (g), spec/19_particles/DESIGN.md) ───────────────────────────────────────────
//
// Structurally mirrors the transform gizmo just above: a per-node
// bison::userdata drag state, live no-undo feedback while dragging, one
// set_field_command commit on release. v1 scope is value-only dragging (a
// keyframe's time stays fixed as authored) -- see render_curve_editor()'s
// own doc comment (genie_ui_renderer.hpp) for why.

constexpr float kCurveNodeRadius = 4.0f;
constexpr float kCurveNodeHitRadius = 6.0f;

/// @brief Per-node drag state for one CurveEditor -- mirrors
///        gizmo_drag_state/gizmo_state_for()'s exact "transient, node-scoped,
///        never a serialized field" convention.
class curve_drag_state : public bison::userdata {
 public:
  bool dragging = false;
  int32_t keyframe_index = -1;
  int32_t channel_index = -1; ///< Which value channel (0-based, excludes time).
  object_ref target{};        ///< Captured at drag-begin from current_selection().
  key_t component_class{};
  key_t field_name{};
  float start_value = 0.0f; ///< This channel's value at drag start.
};

curve_drag_state& curve_state_for(const wish::ui_element& node) {
  auto state = std::dynamic_pointer_cast<curve_drag_state>(node.getUserdata());
  if (!state) {
    state = std::make_shared<curve_drag_state>();
    const_cast<wish::ui_element&>(node).setUserdata(state);
  }
  return *state;
}

/// @brief A small, fixed per-channel color palette: a single-channel curve
///        (`"frame_curve"`) gets a neutral gray/white node; a 4-channel
///        curve (`"tint_curve"`) gets R/G/B/A-tinted nodes so its 4
///        overlaid curves stay visually distinguishable.
ImU32 curve_channel_color(int32_t value_components, int32_t channel) {
  if (value_components <= 1)
    return IM_COL32(220, 220, 220, 255);
  static constexpr ImU32 kPalette[4] = {
      IM_COL32(230, 80, 80, 255),   // r
      IM_COL32(80, 200, 100, 255),  // g
      IM_COL32(100, 140, 230, 255), // b
      IM_COL32(220, 220, 220, 255), // a
  };
  return kPalette[std::clamp(channel, 0, 3)];
}
#endif // GENIE_PLAYER_ONLY

} // namespace

#ifndef GENIE_PLAYER_ONLY
void render_curve_editor(wish::imgui_renderer&, const wish::ui_element& node, const wish::context& s) {
  const auto& gs = static_cast<const context&>(s);
  auto& mut_gs = const_cast<context&>(gs);

  float width = node.get_as<float>("width"_key, 240.0f);
  float height = node.get_as<float>("height"_key, 120.0f);
  if (width <= 0.0f || height <= 0.0f) {
    ImGui::Dummy(ImVec2(width, height));
    return;
  }

  int32_t value_components = std::max(node.get_as<int32_t>("value_components"_key, 1), 1);
  auto stride = static_cast<size_t>(std::max(node.get_as<int32_t>("stride"_key, value_components + 1), value_components + 1));
  key_t interpolation = node.get_as<key_t>("interpolation"_key, "Linear"_key);
  float domain_max = std::max(node.get_as<float>("domain_max"_key, 5.0f), 1e-3f);
  float value_min = node.get_as<float>("value_min"_key, 0.0f);
  float value_max = node.get_as<float>("value_max"_key, 1.0f);
  if (value_max <= value_min)
    value_max = value_min + 1.0f;

  ImGui::Dummy(ImVec2(width, height));
  ImVec2 origin = ImGui::GetItemRectMin();

  auto time_to_x = [&](float t) { return origin.x + (t / domain_max) * width; };
  auto value_to_y = [&](float v) { return origin.y + height - ((v - value_min) / (value_max - value_min)) * height; };
  auto y_to_value = [&](float y) {
    float f = (origin.y + height - y) / height;
    return value_min + std::clamp(f, 0.0f, 1.0f) * (value_max - value_min);
  };

  std::vector<float> keyframes = node.get_as<std::vector<float>>("keyframes"_key, {});
  size_t count = keyframes.size() / stride;

  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(origin, ImVec2(origin.x + width, origin.y + height), true);
  dl->AddRectFilled(origin, ImVec2(origin.x + width, origin.y + height), IM_COL32(30, 30, 30, 200));

  for (int32_t c = 0; c < value_components; ++c) {
    ImU32 color = curve_channel_color(value_components, c);
    ImVec2 prev{};
    bool have_prev = false;
    for (size_t i = 0; i < count; ++i) {
      float t = keyframes[i * stride];
      float v = keyframes[i * stride + 1 + static_cast<size_t>(c)];
      ImVec2 p{time_to_x(t), value_to_y(v)};
      if (have_prev) {
        if (interpolation.id == "Step"_key.id) {
          ImVec2 corner{p.x, prev.y};
          dl->AddLine(prev, corner, color, 1.5f);
          dl->AddLine(corner, p, color, 1.5f);
        } else {
          dl->AddLine(prev, p, color, 1.5f);
        }
      }
      dl->AddCircleFilled(p, kCurveNodeRadius, color);
      prev = p;
      have_prev = true;
    }
  }
  dl->PopClipRect();

  curve_drag_state& state = curve_state_for(node);

  // Continue (or end) an in-progress drag before hit-testing a new one --
  // same ordering reason draw_and_handle_gizmo()'s own step 1/3 split gives.
  if (state.dragging) {
    size_t idx = static_cast<size_t>(state.keyframe_index) * stride + 1 + static_cast<size_t>(state.channel_index);
    if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
      if (idx < keyframes.size()) {
        keyframes[idx] = y_to_value(ImGui::GetMousePos().y);
        const_cast<wish::ui_element&>(node)["keyframes"_key] = keyframes;
      }
    }
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
      state.dragging = false; // Reset first -- an early return below must not wedge the drag open.
      float final_value = idx < keyframes.size() ? keyframes[idx] : state.start_value;
      if (changed(final_value, state.start_value) && gs.editor_manager) {
        object* obj = resolve_object(mut_gs, state.target);
        bool target_exists = obj != nullptr;
        if (obj && state.component_class.id != 0)
          target_exists = obj->find_component(state.component_class) != nullptr;
        if (target_exists) {
          dynamic new_value;
          new_value[state.field_name] = keyframes;
          auto component_class =
              state.component_class.id != 0 ? std::optional<key_t>(state.component_class) : std::nullopt;
          auto cmd = std::make_unique<set_field_command>(
              state.target, state.field_name, std::move(new_value), component_class);
          mut_gs.editor_manager->execute(mut_gs, std::move(cmd));
        }
      }
    }
    return;
  }

  if (ImGui::IsItemHovered() && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && gs.editor_manager) {
    ImVec2 mouse = ImGui::GetMousePos();
    for (int32_t c = 0; c < value_components && !state.dragging; ++c) {
      for (size_t i = 0; i < count; ++i) {
        float t = keyframes[i * stride];
        float v = keyframes[i * stride + 1 + static_cast<size_t>(c)];
        ImVec2 p{time_to_x(t), value_to_y(v)};
        float dx = mouse.x - p.x;
        float dy = mouse.y - p.y;
        if (dx * dx + dy * dy > kCurveNodeHitRadius * kCurveNodeHitRadius)
          continue;
        auto selection = gs.editor_manager->current_selection();
        if (!selection)
          break;
        state.dragging = true;
        state.keyframe_index = static_cast<int32_t>(i);
        state.channel_index = c;
        state.target = *selection;
        // The Inspector's object, which its lock keeps apart from the selection.
        if (const key_t shown = node.get_as<key_t>("target_object"_key, key_t{0U}); shown.id != 0U)
          state.target.object_id = shown;
        state.component_class = node.get_as<key_t>("target_component_class"_key, key_t{0U});
        state.field_name = node.get_as<key_t>("target_field"_key, key_t{0U});
        state.start_value = v;
        break;
      }
    }
  }
}
#endif // GENIE_PLAYER_ONLY

namespace {

#ifndef GENIE_PLAYER_ONLY
// ── Grid + wireframe overlays (shared, mode-agnostic) ────────────────────
//
// Both driven by editor_manager (show_grid()/current_debug_view(), src/
// editor/DESIGN.md), and both, like render_text_overlay() below, called
// from render_viewport_deferred() right after its composite
// ImGui::ImageWithBg() call, drawn directly onto the window's real draw list
// rather than baked into the offscreen render target.
//
// Wireframe is deliberately an overlay, not a real GPU polygon-mode switch:
// a true wireframe fill mode would need a new field on the genie-owned
// deferred_capable_renderer/gpu_pipeline_desc interface, an
// SDL_GPU_FILLMODE_LINE-based implementation in sdl3_gpu_renderer, *and* a
// line-emulation path in sdl3_gl_renderer's GLES profile (WebGL2 has no
// polygon-mode primitive at all) -- real work, on both of genie's
// renderers (spec/01_core_architecture/DESIGN.md's
// "Architectural decisions" section), for a debug visualization this
// iteration's scope is a mesh-cell outline view, not a render-pipeline feature.
// Drawing outlines the same way the gizmo/grid already do gets a mode-agnostic
// wireframe view "for free": zero GPU-pipeline changes, independent of the
// G-buffer, and is exactly as useful for spotting a mesh cell's
// actual bounds. The composited image is dimmed first (a scrim rect) so the
// outlines read clearly against it, rather than competing with full-brightness
// shading underneath.

/// @brief Draws reference grid lines, spaced `kGridSize` units of @p view's
///        space apart -- the active layer's view (spec/25_camera_parallax/
///        DESIGN.md section 6.3), so a nearer layer gets bigger cells and a
///        farther one smaller -- across whatever of that space the viewport
///        sees. `editor_manager::show_grid()`'s visual half;
///        `update_gizmo_drag()`'s Ctrl-held move-snap is the other half,
///        snapping to the same `kGridSize` so a moved object visibly lands on
///        a drawn line. When a cell would be smaller than `kMinGridPixels` on
///        screen, only every 2^k-th line is drawn; snapped positions still
///        lie on lines of the full grid.
void render_grid_overlay(const view_2d& view) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  float step = kGridSize;
  while (step * view.zoom < kMinGridPixels)
    step *= 2.0f;

  const rect visible = view.visible_rect();
  float min_x = std::floor(visible.min.x / step) * step;
  float min_y = std::floor(visible.min.y / step) * step;

  dl->PushClipRect(to_im(view.origin), to_im(view.origin + view.size), true);
  for (float x = min_x; x <= visible.max.x; x += step)
    dl->AddLine(to_im(view.to_screen({x, visible.min.y})), to_im(view.to_screen({x, visible.max.y})),
        kGridLineColor, 1.0f);
  for (float y = min_y; y <= visible.max.y; y += step)
    dl->AddLine(to_im(view.to_screen({visible.min.x, y})), to_im(view.to_screen({visible.max.x, y})),
        kGridLineColor, 1.0f);
  dl->PopClipRect();
}

/// @brief Screen corners of @p obj's local rect @p local as @p obj is drawn in
///        @p base: at its height, standing up or lying on the ground.
std::array<ImVec2, 4> drawn_corners(const view_2d& base, object& obj, const rect& local) {
  view_2d view = standing_view(object_view(base, obj), obj);
  transform2d world = obj.world_transform();
  if (!view.stand && view.heading != view_heading::north && drawn_upright(obj)) {
    // An upright sprite stays standing in a turned view.
    world = view.view_transform(world, true, object_floor_offset(obj));
    view = view.facing_north();
  }
  auto at = [&](float x, float y) { return to_im(view.to_screen(world.apply({x, y}))); };
  return {at(local.min.x, local.min.y), at(local.max.x, local.min.y), at(local.max.x, local.max.y),
      at(local.min.x, local.max.y)};
}

/// @brief Dims the already-composited image, then draws every visible mesh
///        cell's outline on top -- `editor_manager::viewport_debug_view::wireframe`'s
///        implementation (see the section comment above for why this is an
///        overlay rather than a real GPU fill-mode change). No image
///        resolution needed: only `SpriteComponent`'s own cell rect and the
///        object's `world_transform()` matter for an outline, the same
///        "requires only a mesh, not an image" contract
///        `find_object_at_point()` already established for picking.
void render_wireframe_overlay(scene& sc, const view_2d& base) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(to_im(base.origin), to_im(base.origin + base.size), kWireframeScrimColor);

  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    if (!lyr.visible())
      return;
    const view_2d view = layer_view(base, lyr);
    for (const mesh_cell_ref& cell : lyr.query(view.visible_rect())) {
      object* obj = cell.obj;
      auto* mesh = dynamic_cast<sprite_component*>(obj->find_component("SpriteComponent"_key));
      if (!mesh)
        continue;
      const auto p = drawn_corners(
          base, *obj, shown_image(*obj, *mesh, nullptr, &view).place(mesh->local_cell_rect(cell.cell_index)));
      dl->AddQuad(p[0], p[1], p[2], p[3], kWireframeLineColor, 1.5f);
    }
  });
}

/// @brief Draws points of the physics plane where the simulation has them
///        (spec/55_side_view/DESIGN.md section 3.4), so every view shows the
///        same shapes: lying on the ground of a floor-plane scene, standing at
///        their depth in a vertical-plane one. A view along the plane sees it
///        edge on, as a line.
struct physics_plane_view {
  view_2d view;
  /// Points are (x, -height), else floor points.
  bool vertical = false;

  /// @param lyr  The collider's layer.
  physics_plane_view(const view_2d& base, const layer& lyr, bool vertical_physics) : view(layer_view(base, lyr)) {
    // A planar layer (HUD, backdrop) has no heights: it shows (x, y).
    vertical = vertical_physics && !planar();
  }

  bool planar() const { return view.level_height <= 0.0f; }

  /// @brief Screen position of plane point @p p; @p across is its coordinate
  ///        across the plane: the height, or in a vertical scene the depth.
  ImVec2 at(vec2 p, float across) const {
    if (planar())
      return to_im(view.to_screen(p));
    if (vertical)
      return to_im(view.to_screen_upright({p.x, across}, {p.x, across + p.y}));
    return to_im(view.to_screen_upright(p, {p.x, p.y - across}));
  }
};

/// @brief Outlines every collider the physics system builds -- rigidbody
///        shapes (green static, orange dynamic, blue kinematic, including
///        their `"offset"`), trigger volumes (cyan), tilemap and tile sprite
///        collision polygons (green) -- gated by
///        `editor_manager::show_physics_overlay()`. Which shapes there are
///        follows the scene's physics plane, never the view
///        (`physics_plane_view`): this mirrors `sync_tilemaps()` in
///        physics_manager.cpp. Rigidbodies come from `rigidbody_collider()`,
///        which `physics_manager` also builds them from, so the outlines
///        match the simulated shapes (bodies move because play mode writes
///        their pose back).
void render_physics_overlay(scene& sc, const view_2d& base, asset_manager* assets) {
  constexpr ImU32 kStaticColor = IM_COL32(80, 230, 110, 255);
  constexpr ImU32 kDynamicColor = IM_COL32(255, 150, 40, 255);
  constexpr ImU32 kKinematicColor = IM_COL32(90, 160, 255, 255);
  constexpr ImU32 kTriggerColor = IM_COL32(60, 230, 230, 255);
  constexpr int kCircleSegments = 24;
  const bool vertical = sc.vertical_physics();

  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(to_im(base.origin), to_im(base.origin + base.size), true);

  // One closed outline of local-space points; `world` maps them to the plane.
  auto draw_outline = [&](const physics_plane_view& view, const transform2d& world, const std::vector<vec2>& local,
                          float across, ImU32 color) {
    if (local.size() < 3)
      return;
    std::vector<ImVec2> points;
    points.reserve(local.size());
    ImVec2 lo{FLT_MAX, FLT_MAX}, hi{-FLT_MAX, -FLT_MAX};
    for (vec2 p : local) {
      points.push_back(view.at(world.apply(p), across));
      lo = {std::min(lo.x, points.back().x), std::min(lo.y, points.back().y)};
      hi = {std::max(hi.x, points.back().x), std::max(hi.y, points.back().y)};
    }
    // Edge on: a closed polyline would fold back over itself.
    if (hi.x - lo.x < 0.5f || hi.y - lo.y < 0.5f)
      dl->AddLine(lo, hi, color, 1.5f);
    else
      dl->AddPolyline(points.data(), static_cast<int>(points.size()), color, ImDrawFlags_Closed, 1.5f);
  };
  // Box or circle outline in local space around `center`.
  auto shape_points = [&](key_t shape, vec2 center, float width, float height, float radius) {
    std::vector<vec2> pts;
    if (shape.id == "Circle"_key.id) {
      for (int i = 0; i < kCircleSegments; ++i) {
        const float a = 6.2831853f * float(i) / float(kCircleSegments);
        pts.push_back({center.x + radius * std::cos(a), center.y + radius * std::sin(a)});
      }
    } else {
      const float hw = 0.5f * width;
      const float hh = 0.5f * height;
      pts = {{center.x - hw, center.y - hh}, {center.x + hw, center.y - hh}, {center.x + hw, center.y + hh},
          {center.x - hw, center.y + hh}};
    }
    return pts;
  };
  // An object's own shape, placed as `plane_transform()` in
  // physics_manager.cpp places it.
  auto draw_object_shape = [&](const physics_plane_view& view, object& obj, const std::vector<vec2>& local,
                               ImU32 color) {
    transform2d world = obj.world_transform();
    const float height = height_of(obj);
    const float across = view.vertical ? world.ty : height;
    if (view.vertical)
      world.ty = -height;
    draw_outline(view, world, local, across, color);
  };
  auto body_color = [&](const rigidbody_component& rb) {
    const key_t type = rb.get_as<key_t>("body_type"_key, "Static"_key);
    return type.id == "Dynamic"_key.id ? kDynamicColor
        : type.id == "Kinematic"_key.id ? kKinematicColor
                                        : kStaticColor;
  };

  sc.for_each_component<rigidbody_component>(
      "RigidbodyComponent"_key, [&](layer& lyr, object& obj, rigidbody_component& rb) {
        const body_collider c = rigidbody_collider(obj, rb, assets);
        if (c.pending)
          return;
        draw_object_shape({base, lyr, vertical}, obj,
            shape_points(c.circle ? "Circle"_key : "Box"_key, c.centre, 2.0f * c.half.x, 2.0f * c.half.y, c.radius),
            body_color(rb));
      });

  sc.for_each_component<trigger_component>(
      "TriggerComponent"_key, [&](layer& lyr, object& obj, trigger_component& tr) {
        draw_object_shape({base, lyr, vertical}, obj,
            shape_points(tr.get_as<key_t>("shape"_key, "Box"_key), {0.0f, 0.0f}, tr.get_as<float>("width"_key, 1.0f),
                tr.get_as<float>("height"_key, 1.0f), tr.get_as<float>("radius"_key, 0.5f)),
            kTriggerColor);
      });

  sc.for_each_component<tilemap_component>(
      "TilemapComponent"_key, [&](layer& lyr, object& obj, tilemap_component& map) {
        if (map.tile_sprite() || !map.collision_enabled())
          return;
        tileset_asset* ts = map.cached_tileset();
        if (!ts || ts->state() != "loaded"_key)
          return;
        const physics_plane_view view{base, lyr, vertical};
        const transform2d world = map.world_transform(ts);
        const float height = placed_height(obj);
        auto draw_all = [&](const transform2d& to_plane, const std::vector<collision_polygon>& polys, float across) {
          for (const collision_polygon& poly : polys)
            draw_outline(view, to_plane, poly, across, kStaticColor);
        };
        if (view.vertical) {
          const transform2d plane{world.m00, 0.0f, 0.0f, world.m11, world.tx, -height};
          // Facing the plane, only the focused depth row: rows do not touch,
          // and they would cover each other.
          const bool facing = view.view.pitch == view_pitch::side &&
              (view.view.heading == view_heading::north || view.view.heading == view_heading::south);
          for (const slice_collision& slice : tilemap_slice_collision(map, *ts)) {
            const float depth = map.grid(ts).cell_size().y;
            const vec2 far_edge = world.apply({0.0f, static_cast<float>(slice.row) * depth});
            const vec2 near_edge = world.apply({0.0f, static_cast<float>(slice.row + 1) * depth});
            const vec2 row = (far_edge + near_edge) * 0.5f;
            if (facing && !in_focus_row(view.view, row, view.view.level_height))
              continue;
            // The shapes fill the row's depth: drawn on its edge nearest the
            // viewer, where the faces it sees are painted.
            const float toward = view.view.turn(near_edge).y - view.view.turn(far_edge).y;
            const float across = std::abs(toward) < 1e-3f ? row.y : toward > 0.0f ? near_edge.y : far_edge.y;
            for (const auto* polys : {&slice.polygons, &slice.platforms, &slice.one_way, &slice.walls})
              draw_all(plane, *polys, across);
          }
          return;
        }
        // Each level's shapes on that level's floor. A ramp's belong to the
        // level above too; they are drawn once, where the ramp starts.
        std::set<int32_t> wall_levels, ramp_levels;
        for (const face_ref& at : map.faces())
          if (is_ramp(at.face))
            ramp_levels.insert(at.level);
          else if (at.face != tile_face::floor)
            wall_levels.insert(at.level);
        // As high as `make_wall()` draws the level.
        const float level_rise = map.grid(ts).cell_size().y * world.m11;
        auto level_height = [&](int32_t level) { return height + static_cast<float>(level) * level_rise; };
        for (tile_coord chunk : tilemap_level_collision_chunks(map)) {
          for (const face_ref& at : map.faces())
            if (at.face == tile_face::floor)
              draw_all(world, tilemap_chunk_collision(map, *ts, chunk, {}, at), level_height(at.level));
          for (int32_t level : wall_levels)
            draw_all(world, tilemap_chunk_wall_collision(map, *ts, chunk, 0.0f, level), level_height(level));
          for (int32_t level : ramp_levels) {
            draw_all(world, tilemap_chunk_ramp_guards(map, *ts, chunk, level), level_height(level));
            draw_all(world, tilemap_chunk_ramp_blocks(map, *ts, chunk, level), level_height(level));
          }
        }
      });

  // A tile sprite's tiles collide on its object's body.
  sc.for_each_component<tilemap_component>(
      "TileSpriteComponent"_key, [&](layer& lyr, object& obj, tilemap_component& map) {
        tileset_asset* ts = map.cached_tileset();
        if (!map.collision_enabled() || !ts || ts->state() != "loaded"_key)
          return;
        const auto* rb = dynamic_cast<rigidbody_component*>(obj.find_component("RigidbodyComponent"_key));
        for (tile_coord chunk : tilemap_collision_chunks(map))
          for (const collision_polygon& poly : tilemap_chunk_collision(map, *ts, chunk))
            draw_object_shape({base, lyr, vertical}, obj, poly, rb ? body_color(*rb) : kStaticColor);
      });

  // Light occluders (spec/50_light_occlusion/DESIGN.md 5.3): the edges that
  // block light -- components and merged tile outlines -- in yellow, and a red
  // cross on every occluding light whose floor point lies inside one (such a
  // light ignores that occluder).
  constexpr ImU32 kOccluderColor = IM_COL32(250, 210, 60, 255);
  constexpr ImU32 kInsideColor = IM_COL32(255, 70, 60, 255);
  std::vector<layer*> occluder_layers;
  auto note_layer = [&](layer& lyr) {
    if (std::find(occluder_layers.begin(), occluder_layers.end(), &lyr) == occluder_layers.end())
      occluder_layers.push_back(&lyr);
  };
  sc.for_each_component<occluder_component>(
      "OccluderComponent"_key, [&](layer& lyr, object&, occluder_component&) { note_layer(lyr); });
  sc.for_each_component<tilemap_component>("TilemapComponent"_key, [&](layer& lyr, object&, tilemap_component& map) {
    if (map.occludes())
      note_layer(lyr);
  });
  std::vector<std::vector<occlusion::edge>> layer_edges(occluder_layers.size());
  for (size_t i = 0; i < occluder_layers.size(); ++i) {
    const view_2d view = layer_view(base, *occluder_layers[i]);
    // Occluders are floor shapes; a side view's are those of its collision.
    if (view.pitch == view_pitch::side)
      continue;
    gather_occluder_edges(*occluder_layers[i], view.visible_rect(), layer_edges[i]);
    for (const occlusion::edge& e : layer_edges[i])
      dl->AddLine(to_im(view.to_screen(e.a)), to_im(view.to_screen(e.b)), kOccluderColor, 2.0f);
  }
  sc.for_each_component<light_component>("LightComponent"_key, [&](layer& lyr, object& obj, light_component& light) {
    if (!light.occludes() || light.get_as<key_t>("light_type"_key, "Point"_key).id != "Point"_key.id)
      return;
    const auto it = std::find(occluder_layers.begin(), occluder_layers.end(), &lyr);
    if (it == occluder_layers.end())
      return;
    const vec2 floor = light.placement(obj.world_transform()).floor;
    const auto& edges = layer_edges[static_cast<size_t>(it - occluder_layers.begin())];
    if (occlusion::polygons_containing(edges, floor, 1.0f).empty())
      return;
    const ImVec2 c = to_im(object_view(base, obj).to_screen(floor));
    dl->AddLine({c.x - 6, c.y - 6}, {c.x + 6, c.y + 6}, kInsideColor, 2.5f);
    dl->AddLine({c.x - 6, c.y + 6}, {c.x + 6, c.y - 6}, kInsideColor, 2.5f);
  });

  dl->PopClipRect();
}

/// @brief ImGui color from a `color4`, with its alpha scaled by @p alpha.
ImU32 sketch_im_color(const color4& c, float alpha) {
  auto b = [](float v) { return static_cast<int>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
  return IM_COL32(b(c.r), b(c.g), b(c.b), b(c.a * alpha));
}

/// @brief Draws a stroke primitive, splitting it into dashes when needed.
void draw_sketch_stroke(ImDrawList* dl, const std::vector<ImVec2>& pts, bool closed, ImU32 color, float width_px,
    int dash) {
  if (pts.size() < 2)
    return;
  if (dash == 0) {
    dl->AddPolyline(pts.data(), static_cast<int>(pts.size()), color, closed ? ImDrawFlags_Closed : ImDrawFlags_None,
        width_px);
    return;
  }
  const float on = dash == 1 ? 10.0f : width_px;
  const float off = dash == 1 ? 7.0f : width_px * 2.5f;
  std::vector<ImVec2> run;
  float phase = 0.0f;
  bool drawing = true;
  const std::size_t n = closed ? pts.size() + 1 : pts.size();
  for (std::size_t i = 0; i + 1 < n; ++i) {
    ImVec2 a = pts[i];
    ImVec2 b = pts[(i + 1) % pts.size()];
    float len = std::sqrt((b.x - a.x) * (b.x - a.x) + (b.y - a.y) * (b.y - a.y));
    if (len < 1e-3f)
      continue;
    float pos = 0.0f;
    if (drawing && run.empty())
      run.push_back(a);
    while (pos < len) {
      float limit = drawing ? on : off;
      float step = std::min(limit - phase, len - pos);
      pos += step;
      phase += step;
      ImVec2 p{a.x + (b.x - a.x) * pos / len, a.y + (b.y - a.y) * pos / len};
      if (drawing)
        run.push_back(p);
      if (phase >= limit - 1e-4f) {
        if (drawing && run.size() >= 2)
          dl->AddPolyline(run.data(), static_cast<int>(run.size()), color, ImDrawFlags_None, width_px);
        run.clear();
        drawing = !drawing;
        phase = 0.0f;
        if (drawing)
          run.push_back(p);
      }
    }
  }
  if (drawing && run.size() >= 2)
    dl->AddPolyline(run.data(), static_cast<int>(run.size()), color, ImDrawFlags_None, width_px);
}

/// @brief Draw primitives of @p e, cached per element: rebuilding the rough
///        geometry every frame made slider drags lag. The cache key is the
///        element's address plus a signature of every field that changes how it
///        looks, so an edit (a command swaps in a fresh element) rebuilds it.
const std::vector<sketch_prim>& cached_element_primitives(const sketch_element& e) {
  struct entry {
    std::size_t signature = 0;
    std::vector<sketch_prim> prims;
  };
  static std::unordered_map<const sketch_element*, entry> cache;
  std::size_t sig = 1469598103934665603ull;
  auto mix = [&sig](std::size_t v) { sig = (sig ^ v) * 1099511628211ull; };
  auto mix_f = [&](float v) { mix(std::hash<float>{}(v)); };
  const sketch_shape shape = e.to_shape();
  mix(static_cast<std::size_t>(shape.kind));
  mix_f(shape.origin.x);
  mix_f(shape.origin.y);
  mix_f(shape.angle);
  mix_f(shape.size.x);
  mix_f(shape.size.y);
  mix(shape.points.size());
  for (const vec2& p : shape.points) {
    mix_f(p.x);
    mix_f(p.y);
  }
  mix(shape.closed);
  mix_f(shape.cell_size);
  mix(shape.cells.count());
  for (const auto& c : shape.cells.chunks())
    for (int r = 0; r < 16; ++r)
      mix(c.rows[r] ^ (static_cast<std::size_t>(c.cx) << 20) ^ (static_cast<std::size_t>(c.cy) << 40));
  const sketch_style st = sketch_element_style(e);
  for (float v : {st.stroke_color.r, st.stroke_color.g, st.stroke_color.b, st.stroke_color.a, st.fill_color.r,
           st.fill_color.g, st.fill_color.b, st.fill_color.a, st.stroke_width, st.opacity, st.font_size})
    mix_f(v);
  mix(static_cast<std::size_t>(st.fill_style));
  mix(static_cast<std::size_t>(st.stroke_style));
  mix(static_cast<std::size_t>(st.roughness));
  mix(static_cast<std::size_t>(st.seed));
  mix(st.rounded_corners);
  mix(std::hash<std::string>{}(st.text));
  mix(std::hash<std::string>{}(e.get_as<std::string>("symbol"_key, std::string{})));
  mix(std::hash<std::string>{}(e.name()));
  mix(e.get_as<bool>("show_label"_key, false));
  if (cache.size() > 6000)
    cache.clear();
  entry& en = cache[&e];
  if (en.signature != sig || en.prims.empty()) {
    en.signature = sig;
    en.prims.clear();
    build_element_primitives(e, en.prims);
  }
  return en.prims;
}

/// @brief The screen box of the rectangle @p r drawn on @p plane.
rect sketch_screen_box(const sketch_plane& plane, const view_2d& view, const rect& r) {
  const vec2 first = plane.to_screen(view, r.min);
  rect out{first, first};
  for (const vec2 corner : {vec2{r.max.x, r.min.y}, r.max, vec2{r.min.x, r.max.y}}) {
    const vec2 p = plane.to_screen(view, corner);
    out.min = {std::min(out.min.x, p.x), std::min(out.min.y, p.y)};
    out.max = {std::max(out.max.x, p.x), std::max(out.max.y, p.y)};
  }
  return out;
}

/// @brief Draws every visible sketch layer (spec/32_sketch_layer/DESIGN.md 5.4,
///        5.5): inactive sketches first at `opacity * inactive_alpha` (the
///        onion-paper effect, only when several are visible), the active
///        sketch last at its own opacity. Each is drawn on its own sheet
///        (`sketch_plane`) and left out where that is seen edge on. Elements
///        are culled to the view.
void render_sketch_overlay(scene& sc, const view_2d& view, float inactive_alpha) {
  struct entry {
    sketch_layer* layer;
    bool active;
  };
  std::vector<entry> visible;
  const std::string active_name = sc.get_as<std::string>("active_sketch"_key, std::string{});
  for (auto& [name, sl] : sketch_layers(sc))
    if (sl->visible() && !sl->plane().edge_on(view))
      visible.push_back({sl, name == active_name});
  if (visible.empty())
    return;
  const bool onion = visible.size() > 1;
  std::stable_sort(visible.begin(), visible.end(), [](const entry& a, const entry& b) { return !a.active && b.active; });

  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(to_im(view.origin), to_im(view.origin + view.size), true);
  const rect vis{view.origin, view.origin + view.size};
  std::vector<ImVec2> pts;
  for (const entry& en : visible) {
    const sketch_plane plane = en.layer->plane();
    auto at = [&](vec2 p) { return to_im(plane.to_screen(view, p)); };
    const float layer_alpha = en.layer->opacity() * ((onion && !en.active) ? inactive_alpha : 1.0f);
    for (sketch_element* e : en.layer->elements()) {
      sketch_shape shape = e->to_shape();
      rect b = shape_bounds(shape);
      const float pad = e->get_as<float>("stroke_width"_key, 2.0f) + 40.0f;
      if (!vis.intersects(sketch_screen_box(plane, view, {{b.min.x - pad, b.min.y - pad}, {b.max.x + pad, b.max.y + pad}})))
        continue;
      const std::vector<sketch_prim>& cached = cached_element_primitives(*e);
      for (const sketch_prim& p : cached) {
        const ImU32 color = sketch_im_color(p.color, layer_alpha);
        switch (p.type) {
          case sketch_prim::kind::Fill:
            for (std::size_t i = 0; i + 2 < p.points.size(); i += 3)
              dl->AddTriangleFilled(at(p.points[i]), at(p.points[i + 1]), at(p.points[i + 2]), color);
            break;
          case sketch_prim::kind::Stroke:
            pts.clear();
            for (vec2 v : p.points)
              pts.push_back(at(v));
            draw_sketch_stroke(dl, pts, p.closed, color, std::max(1.0f, p.width * view.zoom), p.dash);
            break;
          case sketch_prim::kind::Text: {
            const float size_px = p.font_size * view.zoom;
            if (size_px < 4.0f || p.points.empty() || p.text.empty())
              break;
            ImVec2 pos = at(p.points[0]);
            if (p.centered) {
              ImVec2 ext = ImGui::GetFont()->CalcTextSizeA(size_px, FLT_MAX, 0.0f, p.text.c_str());
              pos.x -= ext.x * 0.5f;
              pos.y -= ext.y * 0.5f;
            }
            dl->AddText(ImGui::GetFont(), size_px, pos, color, p.text.c_str());
            break;
          }
        }
      }
    }
  }
  dl->PopClipRect();
}

/// @brief Sketch mode's Scene-view input and overlay (spec/32_sketch_layer
///        DESIGN 6): pointer events become `sketch_tool` gestures on the
///        active sketch's sheet, shortcut keys pick tools and run actions, and the
///        in-progress shape, the selection boxes and the cell/brush guides
///        are drawn. Wheel zoom and middle-drag / Space-drag panning stay.
void draw_and_handle_sketch_tool(const wish::ui_element& node, const wish::context& s, const view_2d& base) {
  auto& gs = const_cast<context&>(static_cast<const context&>(s));
  if (!gs.editor_manager)
    return;
  auto& em = *gs.editor_manager;
  auto& tool = em.sketch();
  ImGuiIO& io = ImGui::GetIO();
  const bool hovered = ImGui::IsItemHovered();
  auto& mut_node = const_cast<wish::ui_element&>(node);

  // Wheel zoom about the cursor.
  if (hovered && io.MouseWheel != 0.0f && !tool.gesture_active()) {
    const float new_zoom = std::clamp(base.zoom * std::pow(1.15f, io.MouseWheel), kMinCameraZoom, kMaxCameraZoom);
    zoom_view_at(mut_node, base, 1.0f, new_zoom, to_vec(ImGui::GetMousePos()));
  }
  // Pan: middle drag, Space + left drag, or the hand tool.
  const bool panning = (hovered || ImGui::IsMouseDown(ImGuiMouseButton_Middle)) &&
      (ImGui::IsMouseDown(ImGuiMouseButton_Middle) ||
          (ImGui::IsMouseDown(ImGuiMouseButton_Left) &&
              (ImGui::IsKeyDown(ImGuiKey_Space) || tool.tool() == sketch_tool_kind::hand)));
  if (panning && base.zoom != 0.0f) {
    pan_view(mut_node, base, 1.0f, to_vec(io.MousePos), to_vec(io.MouseDelta));
    return;
  }

  // The sheet drawn on. A view that sees it edge on cannot draw on it: an
  // empty sketch then turns to the view when drawing starts, any other says so.
  scene_ptr sc = gs.scene_manager ? gs.scene_manager->find(em.active_scene()) : nullptr;
  sketch_layer* active =
      sc ? find_sketch_layer(*sc, sc->get_as<std::string>("active_sketch"_key, std::string{})) : nullptr;
  sketch_plane plane = active ? active->plane() : sketch_plane{};
  const bool drawing = tool.tool() != sketch_tool_kind::select && tool.tool() != sketch_tool_kind::eraser;
  if (active && drawing && hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !active->locked() &&
      active->visible() && active->element_count() == 0 && plane.edge_on(base) &&
      em.current_play_state(gs) == editor_manager::play_state::editing) {
    em.execute(gs, std::make_unique<set_sketch_plane_command>(
                       em.active_scene(), *sketch_layer_key(*sc, active),
                       sketch_plane_for(em, *sc, sketch_view_for(base.pitch, base.heading))));
    plane = active->plane();
  }
  if (active && active->visible() && active->element_count() != 0 && plane.edge_on(base)) {
    const std::string hint = std::string{"This sketch is drawn "} +
        (plane.standing() ? "from the side" : "on the ground") +
        ": change its View in the Sketch panel, or add a sketch for this view.";
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float wrap = std::max(80.0f, base.size.x - 40.0f);
    const ImVec2 extent = ImGui::CalcTextSize(hint.c_str(), nullptr, false, wrap);
    const ImVec2 at{base.origin.x + (base.size.x - extent.x) * 0.5f, base.origin.y + base.size.y - extent.y - 12.0f};
    dl->AddRectFilled({at.x - 8.0f, at.y - 4.0f}, {at.x + extent.x + 8.0f, at.y + extent.y + 4.0f},
        IM_COL32(20, 20, 20, 200), 4.0f);
    dl->AddText(nullptr, 0.0f, at, IM_COL32(255, 255, 255, 255), hint.c_str(), nullptr, wrap);
  }

  const std::optional<vec2> pointer = plane.from_screen(base, to_vec(io.MousePos));
  // The view turned away from the sheet, or the button came up off it.
  if (!pointer && tool.gesture_active() && (plane.edge_on(base) || ImGui::IsMouseReleased(ImGuiMouseButton_Left)))
    tool.cancel(gs, em);
  const vec2 world = pointer.value_or(vec2{});
  const sketch_modifiers mods{io.KeyShift, io.KeyCtrl, io.KeyAlt};
  auto notify = [&] {
    // Enqueue only: the render holds the session lock, and the panel's handler
    // takes it; the event pump thread dispatches once the lock is released.
    if (gs.event_manager)
      gs.event_manager->send("on_editor_sketch_changed"_key, key_t{0U}, nullptr);
  };

  if (pointer && (tool.gesture_active() || hovered)) {
    if (hovered && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
      tool.double_click(gs, em, world, base.zoom);
      notify();
    } else if (hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
      tool.pointer_down(gs, em, world, base.zoom, mods);
    }
    if (io.MouseDelta.x != 0.0f || io.MouseDelta.y != 0.0f || hovered)
      tool.pointer_move(gs, em, world, base.zoom, mods);
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
      tool.pointer_up(gs, em, world, base.zoom, mods);
      notify();
    }
  }

  // Keys (only while the pointer is over the Scene view, like the tile tool).
  if (hovered && !io.WantTextInput) {
    auto key = [](ImGuiKey k) { return ImGui::IsKeyPressed(k, false); };
    const struct {
      ImGuiKey key;
      sketch_tool_kind tool;
    } letters[] = {{ImGuiKey_V, sketch_tool_kind::select}, {ImGuiKey_H, sketch_tool_kind::hand},
        {ImGuiKey_P, sketch_tool_kind::pen}, {ImGuiKey_L, sketch_tool_kind::line},
        {ImGuiKey_A, sketch_tool_kind::arrow}, {ImGuiKey_R, sketch_tool_kind::rectangle},
        {ImGuiKey_O, sketch_tool_kind::ellipse}, {ImGuiKey_G, sketch_tool_kind::polygon},
        {ImGuiKey_C, sketch_tool_kind::cells}, {ImGuiKey_T, sketch_tool_kind::text},
        {ImGuiKey_S, sketch_tool_kind::symbol}, {ImGuiKey_X, sketch_tool_kind::eraser}};
    bool changed = false;
    if (!io.KeyCtrl) {
      for (const auto& l : letters)
        if (key(l.key)) {
          tool.set_tool(l.tool);
          changed = true;
        }
      for (int n = 1; n <= 5 && tool.tool() == sketch_tool_kind::cells; ++n)
        if (key(static_cast<ImGuiKey>(ImGuiKey_1 + n - 1))) {
          tool.set_brush_size(n);
          changed = true;
        }
    }
    if (key(ImGuiKey_Escape)) {
      if (tool.gesture_active())
        tool.cancel(gs, em);
      else
        em.set_sketch_selection(em.active_scene(), em.sketch_selection().layer_key, {});
      changed = true;
    }
    if (!tool.gesture_active()) {
      const float step = io.KeyShift ? 10.0f : 1.0f;
      if (key(ImGuiKey_Delete) || key(ImGuiKey_Backspace))
        changed = tool.delete_selection(gs, em) || changed;
      if (io.KeyCtrl && key(ImGuiKey_D))
        changed = tool.duplicate_selection(gs, em) || changed;
      if (io.KeyCtrl && key(ImGuiKey_A))
        changed = tool.select_all(gs, em) || changed;
      if (io.KeyCtrl && key(ImGuiKey_G))
        changed = tool.group_selection(gs, em, !io.KeyShift) || changed;
      if (key(ImGuiKey_RightBracket))
        changed = tool.reorder_selection(gs, em,
                      io.KeyCtrl ? sketch_tool::reorder::to_front : sketch_tool::reorder::forward) ||
            changed;
      if (key(ImGuiKey_LeftBracket))
        changed = tool.reorder_selection(gs, em,
                      io.KeyCtrl ? sketch_tool::reorder::to_back : sketch_tool::reorder::backward) ||
            changed;
      // Arrows move along the screen where the sheet's axes do.
      auto nudge = [&](vec2 dir) {
        if (is_diagonal(base.heading) || !pointer)
          return dir * step;
        const auto to = plane.from_screen(base, to_vec(io.MousePos) + dir);
        if (!to)
          return dir * step;
        const vec2 d = *to - *pointer;
        return std::abs(d.x) >= std::abs(d.y) ? vec2{d.x < 0.0f ? -step : step, 0.0f}
                                              : vec2{0.0f, d.y < 0.0f ? -step : step};
      };
      if (key(ImGuiKey_LeftArrow))
        changed = tool.nudge_selection(gs, em, nudge({-1.0f, 0.0f})) || changed;
      if (key(ImGuiKey_RightArrow))
        changed = tool.nudge_selection(gs, em, nudge({1.0f, 0.0f})) || changed;
      if (key(ImGuiKey_UpArrow))
        changed = tool.nudge_selection(gs, em, nudge({0.0f, -1.0f})) || changed;
      if (key(ImGuiKey_DownArrow))
        changed = tool.nudge_selection(gs, em, nudge({0.0f, 1.0f})) || changed;
    }
    if (changed)
      notify();
  }

  // Overlay: guides, the shape being made, and the selection.
  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(to_im(base.origin), to_im(base.origin + base.size), true);
  std::vector<ImVec2> pts;
  auto at = [&](vec2 p) { return to_im(plane.to_screen(base, p)); };
  for (const sketch_prim& p : pointer ? tool.preview() : std::vector<sketch_prim>{}) {
    const ImU32 color = sketch_im_color(p.color, 1.0f);
    if (p.type == sketch_prim::kind::Fill) {
      for (std::size_t i = 0; i + 2 < p.points.size(); i += 3)
        dl->AddTriangleFilled(at(p.points[i]), at(p.points[i + 1]), at(p.points[i + 2]), color);
    } else if (p.type == sketch_prim::kind::Stroke) {
      pts.clear();
      for (vec2 v : p.points)
        pts.push_back(at(v));
      draw_sketch_stroke(dl, pts, p.closed, color, std::max(1.0f, p.width * base.zoom), p.dash);
    }
  }
  auto sel = em.sketch_selection();
  scene_ptr selected_scene = !sel.ids.empty() && gs.scene_manager ? gs.scene_manager->find(sel.scene_name) : nullptr;
  auto* sl = selected_scene ? find_sketch_layer_by_key(*selected_scene, sel.layer_key) : nullptr;
  if (sl && !sl->plane().edge_on(base)) {
    const sketch_plane sheet = sl->plane();
    for (int32_t id : sel.ids)
      if (auto* e = sl->find_element(id)) {
        const rect b = shape_bounds(e->to_shape());
        const float pad = 4.0f / std::max(base.zoom, 1e-4f);
        const vec2 lo{b.min.x - pad, b.min.y - pad}, hi{b.max.x + pad, b.max.y + pad};
        auto corner = [&](vec2 p) { return to_im(sheet.to_screen(base, p)); };
        draw_sketch_stroke(dl, {corner(lo), corner({hi.x, lo.y}), corner(hi), corner({lo.x, hi.y})}, true,
            IM_COL32(60, 130, 255, 230), 1.5f, 1);
      }
  }
  dl->PopClipRect();
}

/// @brief Draws `NavMeshEditorWindow`'s baked navigation grid -- every
///        visible cell tinted by walkable/blocked/dynamically-blocked/cost
///        state (see `kNavWalkableColor`'s doc comment for the color
///        legend) via `nav_manager::for_each_cell_in_view()`, plus
///        `editor_manager::nav_test_path()`'s last queried path as a
///        polyline -- gated by `editor_manager::show_nav_overlay()`, same
///        call-site shape as `render_grid_overlay()`/`render_wireframe_overlay()`
///        above (right after each render mode's own composite).
///
///        Drawn with the base (distance-1) view: navigation is not projected
///        (spec/25_camera_parallax/DESIGN.md section 6.8).
void render_nav_overlay(const context& gs, scene& sc, const view_2d& view) {
  if (!gs.nav_manager)
    return;
  ImDrawList* dl = ImGui::GetWindowDrawList();
  auto to_screen = [&](vec2 world) { return to_im(view.to_screen(world)); };
  // A vertical-plane row's points are (x, -height) at its depth.
  auto in_row = [&](vec2 p, std::optional<float> depth) {
    return depth ? to_im(view.to_screen_upright({p.x, *depth}, {p.x, *depth + p.y})) : to_screen(p);
  };

  dl->PushClipRect(to_im(view.origin), to_im(view.origin + view.size), true);
  // The floor plane shows the editor's active level, raised to its height
  // (spec/54_tilemap_levels DESIGN 3.5).
  const int32_t shown_level = gs.editor_manager && !sc.vertical_physics() ? gs.editor_manager->tile_level() : 0;
  const float lift = static_cast<float>(shown_level) * sc.cell_size();
  gs.nav_manager->for_each_cell_in_view(sc, view.visible_rect(), [&](const nav_overlay_cell& cell) {
    if (!cell.depth && cell.level != shown_level)
      return;
    // From the side, only the focused depth row: rows cover each other. A
    // vertical-plane row seen along itself does not.
    const vec2 mid = (cell.world_rect.min + cell.world_rect.max) * 0.5f;
    if (view.pitch == view_pitch::side &&
        (!cell.depth || view.heading == view_heading::north || view.heading == view_heading::south) &&
        !in_focus_row(view, cell.depth ? vec2{mid.x, *cell.depth} : mid, sc.cell_size()))
      return;
    auto at = [&](vec2 p) {
      return cell.depth || lift == 0.0f ? in_row(p, cell.depth) : to_im(view.to_screen_upright(p, {p.x, p.y - lift}));
    };
    ImU32 color;
    if (cell.dynamically_blocked)
      color = kNavDynamicBlockedColor;
    else if (!cell.walkable)
      color = kNavBlockedColor;
    else if (cell.terrain_cost != 1.0f)
      color = kNavCostColor;
    else
      color = kNavWalkableColor;
    const rect& r = cell.world_rect;
    const ImVec2 q[4] = {at(r.min), at({r.max.x, r.min.y}), at(r.max), at({r.min.x, r.max.y})};
    ImVec2 lo = q[0], hi = q[0];
    for (const ImVec2& p : q) {
      lo = {std::min(lo.x, p.x), std::min(lo.y, p.y)};
      hi = {std::max(hi.x, p.x), std::max(hi.y, p.y)};
    }
    if (hi.x - lo.x < 0.5f || hi.y - lo.y < 0.5f)
      dl->AddLine(lo, hi, color, 3.0f); // edge on
    else
      dl->AddQuadFilled(q[0], q[1], q[2], q[3], color);
    if (cell.ramp_dx || cell.ramp_dy) {
      // A ramp cell: a tick from its centre uphill.
      const vec2 c = (r.min + r.max) * 0.5f;
      const vec2 up{static_cast<float>(cell.ramp_dx), static_cast<float>(cell.ramp_dy)};
      dl->AddLine(at(c - up * ((r.max.x - r.min.x) * 0.3f)), at(c + up * ((r.max.x - r.min.x) * 0.3f)),
          kNavPathColor, 2.0f);
    }
  });
  gs.nav_manager->for_each_wall(sc, [&](const std::vector<vec2>& polygon, std::optional<float> depth) {
    std::vector<ImVec2> points;
    for (vec2 p : polygon)
      points.push_back(in_row(p, depth));
    dl->AddPolyline(points.data(), static_cast<int>(points.size()), kNavBlockedColor, ImDrawFlags_Closed, 2.0f);
  });

  if (gs.editor_manager) {
    std::vector<vec2> path = gs.editor_manager->nav_test_path();
    // The navmesh window queries the row at depth 0.
    const std::optional<float> depth =
        sc.vertical_physics() ? std::optional<float>(sc.cell_size() * 0.5f) : std::nullopt;
    for (std::size_t i = 1; i < path.size(); ++i)
      dl->AddLine(in_row(path[i - 1], depth), in_row(path[i], depth), kNavPathColor, 2.5f);
    for (const vec2& p : path)
      dl->AddCircleFilled(in_row(p, depth), 4.0f, kNavPathColor);
  }
  dl->PopClipRect();
}
#endif // GENIE_PLAYER_ONLY

// ── Game camera ──────────────────────────────────────────────────────────────
//
// A Viewport with `"game_view"` renders through the scene's active
// CameraComponent instead of its own camera fields, and hides every editor
// overlay (grid, gizmos, icons, selection outline).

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
};

/// @brief The enabled camera with the highest priority (first wins ties),
///        resolved against a viewport @p height pixels tall. With a non-zero
///        @p reference size a pixel-snapping camera frames what it would on a
///        screen of that size (`camera_component::snap_to_reference()`).
game_camera resolve_game_camera(scene& sc, float width, float height, vec2 reference = {}) {
  game_camera out;
  int32_t best = 0;
  sc.for_each_component<camera_component>("CameraComponent"_key, [&](layer&, object& obj, camera_component& cam) {
    if (!cam.enabled() || (out.found && cam.priority() <= best))
      return;
    best = cam.priority();
    out.found = true;
    out.component = &cam;
    out.object_id = static_cast<uint64_t>(obj.id());
    out.position = obj.draw_transform().apply({0.0f, 0.0f});
    const float size = std::max(cam.orthographic_size(), 0.001f);
    out.zoom = height / (2.0f * size);
    if (cam.pixel_snap()) {
      auto snapped = reference.x > 0.0f && reference.y > 0.0f
          ? camera_component::snap_to_reference(out.position, out.zoom, height, reference.x, reference.y)
          : camera_component::snap_to_pixels(out.position, out.zoom, width, height);
      out.position = snapped.position;
      out.zoom = snapped.zoom;
    }
    const float g = cam.gamma();
    const float k = g * cam.exposure();
    const color3 f = cam.color_filter();
    out.tint = ImVec4(k * f.r, k * f.g, k * f.b, 1.0f);
    out.exposure = cam.exposure();
    out.filter_gamma = ImVec4(g * f.r, g * f.g, g * f.b, 1.0f);
    out.clears = cam.clears();
    out.perspective = cam.perspective();
    out.lean = cam.perspective_lean();
    out.heading = cam.heading();
    out.pitch = cam.pitch();
    out.horizon = cam.horizon() * sc.cell_size();
    out.height = height_of(obj);
    out.cull_nearer = cam.get_as<key_t>("level_cull"_key, "Auto"_key).id != "All"_key.id;
    if (cam.clears()) {
      const color4 b = cam.background_color();
      out.background = ImVec4(b.r, b.g, b.b, b.a);
    } else {
      out.background = ImVec4(0, 0, 0, 0);
    }
  });
  return out;
}

#ifndef GENIE_PLAYER_ONLY
// ── Selection outline ────────────────────────────────────────────────────────
//
// Draws the oriented bounds (mesh footprint and/or text box, rotated and
// scaled with the object) of every selected object, in edit mode, on top of
// the scene. Shared by both render modes.

/// @brief Local-space bounds of @p obj's drawable components; `nullopt` if it
///        has none (lights etc. get their icon ring instead). @p view is its
///        layer's view.
std::optional<rect> object_local_bounds(object& obj, const view_2d& view) {
  std::optional<rect> out;
  auto grow = [&](const rect& r) {
    if (!out) {
      out = r;
      return;
    }
    out->min = {std::min(out->min.x, r.min.x), std::min(out->min.y, r.min.y)};
    out->max = {std::max(out->max.x, r.max.x), std::max(out->max.y, r.max.y)};
  };
  if (auto* mesh = dynamic_cast<sprite_component*>(obj.find_component("SpriteComponent"_key))) {
    // Same placement as sprite_component::local_cell_rect(): the pivot (0..1 of
    // the mesh size) sits at the object's origin, not the mesh center.
    float w = mesh->width();
    float h = mesh->height();
    vec2 p = mesh->pivot();
    if (w > 0.0f && h > 0.0f)
      grow(shown_image(obj, *mesh, nullptr, &view).place(rect{{-w * p.x, -h * p.y}, {w * (1.0f - p.x), h * (1.0f - p.y)}}));
  }
  if (auto* text = dynamic_cast<text_component*>(obj.find_component("TextComponent"_key))) {
    rect r = text->local_rect();
    if (r.max.x > r.min.x && r.max.y > r.min.y)
      grow(r);
  }
  return out;
}

/// @brief Size, in screen pixels, of each arm of the sort-point marker.
constexpr float kSortPointMarkerArm = 5.0f;
/// @brief Draws the selection's sort-point marker: a small cyan cross at
///        @p center (screen space).
void draw_sort_point_marker(ImDrawList& dl, ImVec2 center) {
  const ImU32 col = IM_COL32(60, 220, 255, 255);
  const float k = kSortPointMarkerArm;
  dl.AddLine(ImVec2(center.x - k, center.y), ImVec2(center.x + k, center.y), col, 2.0f);
  dl.AddLine(ImVec2(center.x, center.y - k), ImVec2(center.x, center.y + k), col, 2.0f);
}

/// @brief Draws an arrow pointing uphill over every ramp of the maps
///        (spec/54_tilemap_levels DESIGN 4), so a flat view tells ramps from
///        floors.
void render_ramp_arrows(scene& sc, const view_2d& base) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(to_im(base.origin), to_im(base.origin + base.size), true);
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    if (!lyr.visible())
      return;
    const view_2d view = layer_view(base, lyr);
    const rect seen = view.visible_rect();
    lyr.for_each_component<tilemap_component>("TilemapComponent"_key, [&](object& obj, tilemap_component& map) {
      if (!map.has_structure() || !visible_in_tree(obj))
        return;
      std::vector<tile_coord> chunks;
      for (const face_ref& at : map.faces())
        if (is_ramp(at.face))
          for (tile_coord c : map.chunk_coords(std::nullopt, at))
            if (std::find(chunks.begin(), chunks.end(), c) == chunks.end() &&
                tilemap_chunk_world_rect(map, c).intersects(seen))
              chunks.push_back(c);
      if (chunks.empty())
        return;
      view_2d north = view.facing_north();
      north.lift += placed_height(obj);
      face_view ramps;
      ramps.faces = kRampFaces;
      for (const wall_draw& w : visible_walls(map, chunks, 0.0, ramps)) {
        vec2 corner[4];
        for (int i = 0; i < 4; ++i) {
          const vec2 g = view.turn(w.ground[i]);
          corner[i] = north.to_screen_raised(g, {g.x, g.y - w.heights[i]});
        }
        // ground[0..1] is the uphill edge, ground[2..3] the downhill one.
        const vec2 high = (corner[0] + corner[1]) * 0.5f, low = (corner[2] + corner[3]) * 0.5f;
        const vec2 centre = (high + low) * 0.5f, span = high - low;
        const float length = span.length();
        const float width = (corner[1] - corner[0]).length();
        if (length < 6.0f || width < 6.0f)
          continue;
        const vec2 dir = span * (1.0f / length), side{-dir.y, dir.x};
        const float reach = std::min(length, width) * 0.35f;
        const vec2 tip = centre + dir * reach, tail = centre - dir * reach;
        const vec2 head = tip - dir * (reach * 0.8f);
        const ImVec2 arrow[3] = {to_im(tip), to_im(head + side * (reach * 0.6f)), to_im(head - side * (reach * 0.6f))};
        const float thick = std::clamp(reach * 0.18f, 1.5f, 4.0f);
        dl->AddLine(to_im(tail), to_im(head), IM_COL32(20, 20, 30, 200), thick + 2.0f);
        dl->AddLine(to_im(tail), to_im(head), IM_COL32(255, 255, 255, 230), thick);
        dl->AddTriangleFilled(arrow[0], arrow[1], arrow[2], IM_COL32(255, 255, 255, 230));
        dl->AddPolyline(arrow, 3, IM_COL32(20, 20, 30, 200), ImDrawFlags_Closed, 1.5f);
      }
    });
  });
  dl->PopClipRect();
}

/// @brief Marks the walls seen edge on, which a flat view cannot draw. An
///        isometric view looks along the cells' diagonals and has none.
void render_side_walls(scene& sc, const view_2d& base) {
  if (base.pitch == view_pitch::isometric)
    return;
  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(to_im(base.origin), to_im(base.origin + base.size), true);
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    if (!lyr.visible())
      return;
    lyr.for_each_component<tilemap_component>("TilemapComponent"_key, [&](object& obj, tilemap_component& map) {
      if (!map.has_structure() || !visible_in_tree(obj))
        return;
      const view_2d view = object_view(base, obj);
      const bool side = view.pitch == view_pitch::side;
      std::vector<tile_coord> chunks;
      for (const face_ref& at : map.faces())
        for (tile_coord c : map.chunk_coords(std::nullopt, at))
          if (std::find(chunks.begin(), chunks.end(), c) == chunks.end())
            chunks.push_back(c);
      for (const wall_draw& w : visible_walls(map, chunks, 0.0)) {
        const vec2 a = view.turn(w.left), b = view.turn(w.right);
        if (w.flat() || std::abs(a.y - b.y) <= std::abs(a.x - b.x))
          continue;
        auto at = [&](vec2 ground, float height) {
          return to_im(view.to_screen_raised(ground, {ground.x, ground.y - height}));
        };
        // Down on it a wall is its foot, from the side an upright line.
        const vec2 nearer = a.y > b.y ? w.left : w.right;
        dl->AddLine(side ? at(nearer, w.bottom) : at(w.left, w.bottom),
            side ? at(nearer, w.top) : at(w.right, w.bottom), IM_COL32(170, 200, 255, 220), 2.0f);
      }
    });
  });
  dl->PopClipRect();
}

/// @brief `,` and `.` turn Scene view @p view left and right while hovered.
void handle_view_direction_keys(const context& gs, int32_t view) {
  if (!gs.editor_manager || !ImGui::IsItemHovered() || ImGui::GetIO().WantTextInput)
    return;
  const int turn = (ImGui::IsKeyPressed(ImGuiKey_Period, false) ? 1 : 0) -
      (ImGui::IsKeyPressed(ImGuiKey_Comma, false) ? 1 : 0);
  if (turn != 0) {
    gs.editor_manager->set_view_direction(turned_heading(gs.editor_manager->view_direction(view), turn), view);
    gs.editor_manager->notify_view_changed();
  }
}

// ── Active plane (spec/55_side_view section 4) ──────────────────────────────

/// @brief Ground perspective of the Scene view's 3D mode when the scene's
///        camera has none.
constexpr float kScenePerspective = 0.35f;

/// @brief The plane of the grid the Scene view edits: a level of the floor in a
///        top view, the facing side of a depth row in a side view.
struct edit_plane {
  view_2d view;          ///< Draws the plane (includes the tilemap's height).
  bool vertical = false; ///< Side view.
  vec2 origin{};         ///< World position of cell (0, 0).
  vec2 cell{32.0f, 32.0f};
  float level_height = 32.0f;
  float z = 0.0f;    ///< Top view: the plane's height in world units.
  int32_t level = 0; ///< The slice: a level, or in a side view a depth row or column.
  float row = 0.0f;  ///< Side view: the plane's view-space y.

  /// Screen position of (@p u, @p v) on the plane: a floor point, or in a side
  /// view a view-space x and a height.
  ImVec2 at(float u, float v) const {
    if (vertical) {
      const vec2 base = view.unturn({u, row});
      return to_im(view.to_screen_raised(base, {base.x, base.y - v}));
    }
    return to_im(view.to_screen_raised({u, v}, {u, v - z}));
  }
  /// The plane coordinates under @p screen, if it shows there.
  std::optional<vec2> point(vec2 screen) const {
    if (vertical)
      return view.point_on_row(screen, row);
    return view.point_on_floor(screen, z);
  }
  /// Where the grid lines start in plane coordinates, and their spacing.
  vec2 start() const {
    return vertical ? vec2{view.turn(origin).x, 0.0f} : origin;
  }
  vec2 step() const {
    if (!vertical)
      return cell;
    const bool sideways = view.heading == view_heading::east || view.heading == view_heading::west;
    return {sideways ? cell.y : cell.x, level_height};
  }
};

/// @brief The active plane of @p scene_name: the selected tilemap's cells and
///        level, else the active layer's with the editor grid's cells.
edit_plane make_edit_plane(context& gs, scene& sc, key_t scene_name, const view_2d& base) {
  edit_plane p;
  const editor_manager& em = *gs.editor_manager;
  auto target = selected_tilemap(gs);
  p.vertical = base.pitch == view_pitch::side;
  p.level = em.tile_slice(slice_axis(base.pitch, base.heading));
  p.level_height = sc.cell_size();
  if (target) {
    p.view = object_view(base, *target->obj);
    const transform2d world = target->map->world_transform();
    const vec2 cell = target->map->grid(target->ts).cell_size();
    p.origin = {world.tx, world.ty};
    p.cell = {cell.x * std::abs(world.m00), cell.y * std::abs(world.m11)};
    if (!p.vertical && target->map->takes_structure(target->ts) && em.current_tile_tool() != tile_tool::none)
      p.level = painted_level(em);
    // A map's levels are whole scene cells, subdivided or not
    // (spec/56_scene_grid/DESIGN.md 3.4); a tile sprite is edited in its own
    // local grid (3.5).
    if (target->map->tile_sprite())
      p.level_height = p.cell.y;
  } else {
    p.view = grid_view(gs, scene_name, base);
    p.cell = {p.level_height, p.level_height};
  }
  if (p.vertical)
    p.row = facing_row(p.view, p.origin, p.cell, p.level);
  else
    p.z = static_cast<float>(p.level) * p.level_height;
  return p;
}

/// @brief The plane coordinates the view shows, (min, max).
std::optional<rect> plane_bounds(const edit_plane& p) {
  if (!p.vertical) {
    // The visible ground, shifted to the plane's height.
    const rect seen = p.view.visible_rect();
    const vec2 rise = p.view.ground_vector({0.0f, p.z + p.view.lift});
    return rect{{seen.min.x + rise.x, seen.min.y + rise.y}, {seen.max.x + rise.x, seen.max.y + rise.y}};
  }
  const vec2 lo = p.view.point_on_row(p.view.origin, p.row);
  const vec2 hi = p.view.point_on_row(p.view.origin + p.view.size, p.row);
  return rect{{std::min(lo.x, hi.x), std::min(lo.y, hi.y)}, {std::max(lo.x, hi.x), std::max(lo.y, hi.y)}};
}

void draw_plane_grid(ImDrawList* dl, const edit_plane& p) {
  const auto bounds = plane_bounds(p);
  if (!bounds || p.step().x <= 0.0f || p.step().y <= 0.0f)
    return;
  vec2 step = p.step();
  // Zoomed far out, only every 2^k-th line is drawn.
  while (step.x * p.view.zoom < kMinGridPixels)
    step.x *= 2.0f;
  while (step.y * p.view.zoom < kMinGridPixels)
    step.y *= 2.0f;
  const vec2 start = p.start();
  const float u0 = start.x + std::floor((bounds->min.x - start.x) / step.x) * step.x;
  const float v0 = start.y + std::floor((bounds->min.y - start.y) / step.y) * step.y;
  if ((bounds->max.x - u0) / step.x > 500.0f || (bounds->max.y - v0) / step.y > 500.0f)
    return;
  constexpr ImU32 kPlaneColor = IM_COL32(150, 200, 255, 70);
  constexpr ImU32 kAxisColor = IM_COL32(150, 200, 255, 160);
  for (float u = u0; u <= bounds->max.x + step.x; u += step.x)
    dl->AddLine(p.at(u, v0), p.at(u, bounds->max.y), std::abs(u - start.x) < 0.5f ? kAxisColor : kPlaneColor, 1.0f);
  for (float v = v0; v <= bounds->max.y + step.y; v += step.y)
    dl->AddLine(p.at(u0, v), p.at(bounds->max.x, v), std::abs(v - start.y) < 0.5f ? kAxisColor : kPlaneColor, 1.0f);
}

/// @brief Marks where the pointer meets the plane: the cell under it, lines
///        along the plane through the point, its drop to the floor and its
///        coordinates.
void draw_plane_cursor(ImDrawList* dl, const edit_plane& p) {
  if (!ImGui::IsItemHovered())
    return;
  const vec2 mouse = to_vec(ImGui::GetIO().MousePos);
  const auto point = p.point(mouse);
  const auto bounds = plane_bounds(p);
  if (!point || !bounds)
    return;
  const vec2 step = p.step(), start = p.start();
  if (step.x <= 0.0f || step.y <= 0.0f)
    return;
  const int32_t cu = static_cast<int32_t>(std::floor((point->x - start.x) / step.x));
  const int32_t cv = static_cast<int32_t>(std::floor((point->y - start.y) / step.y));
  const float u = start.x + static_cast<float>(cu) * step.x, v = start.y + static_cast<float>(cv) * step.y;
  constexpr ImU32 kCursorColor = IM_COL32(120, 220, 255, 255);
  dl->AddQuadFilled(p.at(u, v), p.at(u + step.x, v), p.at(u + step.x, v + step.y), p.at(u, v + step.y),
      IM_COL32(120, 220, 255, 45));
  dl->AddQuad(p.at(u, v), p.at(u + step.x, v), p.at(u + step.x, v + step.y), p.at(u, v + step.y), kCursorColor, 1.5f);
  dl->AddLine(p.at(bounds->min.x, point->y), p.at(bounds->max.x, point->y), IM_COL32(120, 220, 255, 110), 1.0f);
  dl->AddLine(p.at(point->x, bounds->min.y), p.at(point->x, bounds->max.y), IM_COL32(120, 220, 255, 110), 1.0f);
  const ImVec2 hit = p.at(point->x, point->y);
  // A raised point drops to the floor below, so its height reads.
  const float height = p.vertical ? point->y : p.z;
  if (std::abs(height) > 0.5f) {
    ImVec2 floor;
    if (p.vertical) {
      floor = p.at(point->x, 0.0f);
    } else {
      floor = to_im(p.view.to_screen_upright(*point, *point));
    }
    dl->AddLine(hit, floor, IM_COL32(255, 220, 90, 220), 1.5f);
    dl->AddEllipse(floor, ImVec2(6.0f, 3.0f), IM_COL32(255, 220, 90, 220), 0.0f, 0, 1.5f);
  }
  dl->AddCircleFilled(hit, 4.0f, IM_COL32(20, 22, 28, 220));
  dl->AddCircleFilled(hit, 2.5f, kCursorColor);
  char label[64];
  if (p.vertical)
    std::snprintf(label, sizeof(label), "column %d  level %d  depth %d", cu, cv, p.level);
  else
    std::snprintf(label, sizeof(label), "x %d  y %d  level %d", cu, cv, p.level);
  const ImVec2 extent = ImGui::CalcTextSize(label);
  ImVec2 at(mouse.x + 16.0f, mouse.y + 14.0f);
  // Kept inside the view.
  if (at.x + extent.x + 3.0f > p.view.origin.x + p.view.size.x)
    at.x = mouse.x - extent.x - 12.0f;
  if (at.y + extent.y + 1.0f > p.view.origin.y + p.view.size.y)
    at.y = mouse.y - extent.y - 10.0f;
  dl->AddRectFilled(ImVec2(at.x - 3.0f, at.y - 1.0f), ImVec2(at.x + extent.x + 3.0f, at.y + extent.y + 1.0f),
      IM_COL32(20, 22, 28, 200));
  dl->AddText(at, IM_COL32_WHITE, label);
}

/// @brief While a tile tool is active, shows in this view what the other
///        Scene views are doing (spec/21_editor_ux/DESIGN.md section 4.1): the
///        slices they paint on, as strips where those cross this view's plane
///        @p p, and the block under the pointer in one of them. Tells the
///        others the same about this view, which the pointer is over when
///        @p hovered.
void share_tile_guides(ImDrawList* dl, context& gs, const edit_plane& p, int32_t view, bool hovered) {
  editor_manager& em = *gs.editor_manager;
  const auto target = selected_tilemap(gs);
  if (em.current_tile_tool() == tile_tool::none || !target || !target->map->takes_structure(target->ts) ||
      p.cell.x <= 0.0f || p.cell.y <= 0.0f || p.level_height <= 0.0f)
    return;
  const int32_t frame = ImGui::GetFrameCount();
  const tile_axis own = slice_axis(p.view.pitch, p.view.heading);
  tile_guides guides = em.current_tile_guides();
  guides.shown_frame[static_cast<size_t>(view)] = frame;
  if (hovered)
    if (const auto point = p.point(to_vec(ImGui::GetIO().MousePos))) {
      const vec2 ground = p.vertical ? p.view.unturn({point->x, p.row}) : *point;
      const vec2 at = ground - p.origin;
      guides.cell = {static_cast<int32_t>(std::floor(at.x / p.cell.x)), static_cast<int32_t>(std::floor(at.y / p.cell.y))};
      guides.level = p.vertical ? static_cast<int32_t>(std::floor(point->y / p.level_height)) : em.tile_level();
      // A side view's plane is a face of its blocks, on the edge of two rows.
      if (own == tile_axis::row)
        guides.cell.y = p.level;
      else if (own == tile_axis::column)
        guides.cell.x = p.level;
      guides.map = target->ref;
      guides.cursor_view = view;
      guides.cursor_frame = frame;
    }
  em.set_tile_guides(guides);
  if (!em.show_tile_grid())
    return;

  // A view drawn later in the frame than this one was last seen in the previous.
  auto recent = [&](int32_t then) { return frame - then <= 1; };
  const auto bounds = plane_bounds(p);
  std::array<bool, 3> cut{}; // the axes the other views cut
  for (int32_t v = 0; v < kMaxSceneViews; ++v)
    if (v != view && recent(guides.shown_frame[static_cast<size_t>(v)]))
      cut[static_cast<size_t>(slice_axis(em.scene_view_pitch(v), em.view_direction(v)))] = true;
  cut[static_cast<size_t>(own)] = false;
  const std::pair<tile_axis, ImU32> axes[] = {{tile_axis::level, IM_COL32(90, 150, 255, 0)},
      {tile_axis::row, IM_COL32(110, 220, 100, 0)}, {tile_axis::column, IM_COL32(255, 100, 90, 0)}};
  for (const auto& [axis, color] : axes) {
    if (!bounds || !cut[static_cast<size_t>(axis)])
      continue;
    const float slice = static_cast<float>(em.tile_slice(axis));
    bool across = axis != tile_axis::column; // the strip runs along u
    float from = 0.0f, to = 0.0f;
    if (axis == tile_axis::level) {
      from = slice * p.level_height;
      to = from + p.level_height;
    } else {
      const vec2 lo = p.origin + vec2{slice * p.cell.x, slice * p.cell.y}, hi = lo + p.cell;
      if (p.vertical) {
        across = false;
        from = p.view.turn(lo).x;
        to = p.view.turn(hi).x;
      } else {
        from = across ? lo.y : lo.x;
        to = across ? hi.y : hi.x;
      }
    }
    auto at = [&](float side, bool end) {
      return across ? p.at(end ? bounds->max.x : bounds->min.x, side) : p.at(side, end ? bounds->max.y : bounds->min.y);
    };
    dl->AddQuadFilled(at(from, false), at(from, true), at(to, true), at(to, false), color | IM_COL32(0, 0, 0, 28));
    for (const float side : {from, to})
      dl->AddLine(at(side, false), at(side, true), color | IM_COL32(0, 0, 0, 150), 1.0f);
  }

  if (guides.cursor_view == view || !recent(guides.cursor_frame) || guides.map.object_id != target->ref.object_id ||
      guides.map.scene_name != target->ref.scene_name)
    return;
  const vec2 lo = p.origin + vec2{static_cast<float>(guides.cell.x) * p.cell.x, static_cast<float>(guides.cell.y) * p.cell.y};
  const float z = static_cast<float>(guides.level) * p.level_height;
  // Corners of the block's bottom (0-3) and top (4-7).
  ImVec2 corners[8];
  for (int i = 0; i < 8; ++i) {
    const vec2 g{lo.x + (i % 4 == 1 || i % 4 == 2 ? p.cell.x : 0.0f), lo.y + (i % 4 >= 2 ? p.cell.y : 0.0f)};
    corners[i] = to_im(p.view.to_screen_raised(g, {g.x, g.y - z - (i >= 4 ? p.level_height : 0.0f)}));
  }
  constexpr ImU32 kCursor = IM_COL32(255, 220, 60, 230);
  dl->AddConvexPolyFilled(corners, 4, IM_COL32(255, 220, 60, 60));
  dl->AddPolyline(corners, 4, kCursor, ImDrawFlags_Closed, 2.0f);
  dl->AddPolyline(corners + 4, 4, kCursor, ImDrawFlags_Closed, 1.0f);
  for (int i = 0; i < 4; ++i)
    dl->AddLine(corners[i], corners[i + 4], kCursor, 1.0f);
}

/// @brief A compass in a turned view's top-right corner: the needle points to
///        the world's north.
void draw_view_compass(const view_2d& view) {
  if (view.heading == view_heading::north)
    return;
  constexpr float kRadius = 16.0f;
  ImDrawList* dl = ImGui::GetWindowDrawList();
  const ImVec2 c(view.origin.x + view.size.x - kRadius - 8.0f, view.origin.y + kRadius + 8.0f);
  // Along the ground as drawn, which an isometric view foreshortens.
  vec2 north = view.turn_vector({0.0f, -1.0f});
  north.y *= view.ground_squash();
  north = safe_normalized(north, {0.0f, -1.0f});
  const ImVec2 tip(c.x + north.x * (kRadius - 3.0f), c.y + north.y * (kRadius - 3.0f));
  dl->AddCircleFilled(c, kRadius, IM_COL32(20, 20, 20, 170));
  dl->AddCircle(c, kRadius, IM_COL32(200, 200, 200, 200));
  dl->AddLine(c, tip, IM_COL32(255, 90, 80, 255), 2.5f);
  dl->AddText(ImVec2(tip.x - 3.5f, tip.y - 6.5f), IM_COL32(255, 255, 255, 255), "N");
}

/// @brief Whether @p obj, or a child that follows its facing, shows another
///        image per direction (spec/64_directional_sprites).
bool shows_directions(const object& obj) {
  if (auto* sprite = dynamic_cast<sprite_component*>(obj.find_component("SpriteComponent"_key));
      sprite && sprite->last_source().handle().set >= 0)
    return true;
  if (auto* map = dynamic_cast<tilemap_component*>(obj.find_component("TileSpriteComponent"_key));
      map && map->directional())
    return true;
  bool any = false;
  if (const auto* children = obj.findField<dynamic_ptr>("children"_key); children && *children)
    (*children)->forEachChild<object>([&](key_t, object& child) { any = any || shows_directions(child); });
  return any;
}

/// @brief An arrow on the ground from @p obj's origin the way it faces.
void draw_facing_arrow(ImDrawList& dl, const view_2d& view, const object& obj) {
  constexpr float kLength = 36.0f, kHead = 9.0f;
  constexpr ImU32 kColor = IM_COL32(255, 210, 60, 255);
  const vec2 at = obj.draw_transform().apply({0.0f, 0.0f});
  const vec2 along = safe_normalized(facing_vector(obj.world_facing()), {0.0f, 1.0f}) * (kLength / view.zoom);
  const vec2 from = view.to_screen(at), tip = view.to_screen(at + along);
  const vec2 back = safe_normalized(from - tip, {0.0f, -1.0f}) * kHead;
  const vec2 side{-back.y * 0.6f, back.x * 0.6f};
  dl.AddLine(to_im(from), to_im(tip + back), kColor, 2.5f);
  dl.AddTriangleFilled(to_im(tip), to_im(tip + back + side), to_im(tip + back - side), kColor);
}

void render_selection_outline(const wish::context& s, const view_2d& base, scene& sc) {
  auto& gs = const_cast<context&>(static_cast<const context&>(s));
  if (!gs.editor_manager || gs.editor_manager->current_play_state(gs) == editor_manager::play_state::playing)
    return;
  auto selected = gs.editor_manager->selected_objects();
  if (selected.empty())
    return;
  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(to_im(base.origin), to_im(base.origin + base.size), true);
  for (const auto& ref : selected) {
    object* obj = resolve_object(gs, ref);
    if (!obj)
      continue;
    // On a sorted layer, a cross marks the point the object is sorted by:
    // its group root's sort point (spec/27_sprite_sorting/DESIGN.md
    // section 9), drawn even for objects without visible bounds.
    layer* lyr = owning_layer_of(*obj);
    if (lyr) {
      const view_2d view = standing_view(object_view(base, *obj), *obj);
      draw_sort_point_marker(*dl, to_im(view.to_screen(sort_point(group_root(*obj), view.heading))));
      if (shows_directions(*obj))
        draw_facing_arrow(*dl, view, *obj);
    }
    auto bounds = object_local_bounds(*obj, lyr ? layer_view(base, *lyr) : base);
    if (!bounds)
      continue;
    const auto pts = drawn_corners(base, *obj, *bounds);
    dl->AddPolyline(pts.data(), 4, IM_COL32(255, 160, 40, 255), ImDrawFlags_Closed, 2.0f);
  }
  dl->PopClipRect();
}
#endif // GENIE_PLAYER_ONLY

#if defined(GENIE_SDL3_GPU_ENABLED) || defined(GENIE_SDL3_GL_ENABLED)

constexpr int kMaxLights = 16;

// Deferred geometry pass vertex (spec/28_unified_deferred_rendering/DESIGN.md
// section 3.2): clip-space (NDC) position, texture uv, emissive and an RGBA
// tint (the mesh colour, or a particle's colour). There
// is no depth: draw order decides overlap.
struct geometry_vertex {
  float x, y;
  float u, v;
  float emissive; // 0 = lit, 1 = unlit albedo (geometry pass writes normal.a = 1 - emissive)
  float r, g, b, a;
  // Upright sprites only (zero for tiles, particles and flat decals): height
  // above the sprite's base in reference-plane units, and the upright flag.
  float height = 0.0f;
  float upright = 0.0f;
  // Multiplied into the normal map's x and y: -1 for a mirrored tile.
  float normal_x = 1.0f;
  float normal_y = 1.0f;
  // Clip-space w: 1 except for ground-perspective flat quads, where it is the
  // depth factor so the GPU interpolates uv perspective-correctly (spec/49
  // DESIGN 3.5). x and y stay NDC; the vertex shader multiplies them by w.
  float w = 1.0f;
};
static_assert(sizeof(geometry_vertex) == 14 * sizeof(float), "mirrors the vertex layout in the geometry shaders");

// Deferred lighting pass vertex: a hardcoded full-screen quad needs only
// clip-space position and uv, no per-object data.
struct fullscreen_vertex {
  float x, y, u, v;
};

/// @brief Everything about a deferred geometry-pass draw that must match
///        exactly for two consecutive quads to share one draw_gpu() call:
///        pipeline, bound textures (in order), and uniform bytes. Batching
///        never changes what gets drawn or in which order, only how many
///        draw_gpu() calls it takes.
struct geometry_batch_key {
  gpu_pipeline_id pipeline = nullptr;
  std::vector<ImTextureID> textures;
  std::vector<uint8_t> uniform_bytes;
  /// Clip-space scissor of a UI mask (spec/44_game_ui section 9.3); set by
  /// append_geometry_quad() from `g_clip`, never by callers.
  std::optional<rect> scissor;

  static bool same_scissor(const std::optional<rect>& a, const std::optional<rect>& b) {
    if (a.has_value() != b.has_value())
      return false;
    return !a || (a->min.x == b->min.x && a->min.y == b->min.y && a->max.x == b->max.x && a->max.y == b->max.y);
  }

  bool operator==(const geometry_batch_key& o) const {
    return pipeline == o.pipeline && textures == o.textures && uniform_bytes == o.uniform_bytes &&
           same_scissor(scissor, o.scissor);
  }
};

/// @brief The clip-space scissor of the cell being drawn (UI masks), set
///        by the geometry pass around each cell; null outside it.
const std::optional<rect>* g_clip = nullptr;
/// Fade of the object being appended while sight tracking hides it
/// (spec/52_visibility/DESIGN.md 3.4).
float g_sight_alpha = 1.0f;

/// @brief One draw_gpu() call's worth of consecutive same-key quads.
struct geometry_run {
  geometry_batch_key key;
  std::vector<geometry_vertex> vertices;
  std::vector<uint16_t> indices;
};

/// @brief Max quads per `geometry_run`: each quad contributes 4 unique
///        vertices, and `draw_gpu()`'s index buffer is `uint16_t` (max
///        value 65535), so this stays comfortably under `65536 / 4`.
constexpr size_t kMaxQuadsPerBatch = 16000;

/// @brief Appends one quad's 4 vertices + 6 indices in submission order
///        (spec/28_unified_deferred_rendering/DESIGN.md section 3.1): it
///        extends the last run when @p key matches it and the run has room,
///        and starts a new run otherwise. Runs are drawn in order, so
///        batching never reorders quads.
// ── Post-processing aux data (spec/34_post_processing/DESIGN.md section 3.5) ─
//
// When a camera's chain samples motion, depth or mask, every quad the
// geometry walk appends also gets aux vertices, kept in runs parallel to the
// geometry runs so the aux pass re-submits the same quads in the same order.

/// One aux-pass vertex (aux_pass.vert.glsl's layout).
struct aux_vertex {
  float x, y;        ///< clip position (as the geometry vertex)
  float u, v, alpha; ///< atlas uv and tint alpha (coverage)
  float vx, vy;      ///< velocity, pixels per frame (screen y down)
  float depth;       ///< layer camera distance mapped to 0..1
  float mr, mg, mb;  ///< mask channels
  float w;           ///< clip w (the geometry vertex's; perspective-correct uv)
};

/// The walk's current cell, set before each cell's quads are appended.
struct aux_recorder {
  bool track_motion = false; ///< Velocity (only the motion input needs it).
  view_2d lv;                ///< The cell's layer view now ...
  view_2d lv_prev;           ///< ... and last frame (previous camera).
  bool has_prev = false;
  bool object_moved = false;
  transform2d now_to_prev;   ///< Maps this frame's world positions to last frame's.
  float depth = 1.0f;
  color3 mask{0.0f, 0.0f, 0.0f};
  std::vector<std::vector<aux_vertex>> runs; ///< Parallel to the geometry runs.
};

/// Set by render_viewport_deferred() while it walks a frame needing aux data.
aux_recorder* g_aux = nullptr;

transform2d inverse_of(const transform2d& t) {
  transform2d inv;
  const float det = t.m00 * t.m11 - t.m01 * t.m10;
  if (std::abs(det) < 1e-12f)
    return inv;
  inv.m00 = t.m11 / det;
  inv.m01 = -t.m01 / det;
  inv.m10 = -t.m10 / det;
  inv.m11 = t.m00 / det;
  inv.tx = -(inv.m00 * t.tx + inv.m01 * t.ty);
  inv.ty = -(inv.m10 * t.tx + inv.m11 * t.ty);
  return inv;
}

/// @brief Records @p verts' aux vertices for the run they just joined.
void record_aux_quad(size_t run_count, const geometry_vertex (&verts)[4]) {
  aux_recorder& aux = *g_aux;
  if (aux.runs.size() < run_count)
    aux.runs.resize(run_count);
  std::vector<aux_vertex>& out = aux.runs[run_count - 1];
  const vec2 size = aux.lv.size;
  for (const geometry_vertex& v : verts) {
    float vx = 0.0f;
    float vy = 0.0f;
    if (aux.track_motion && aux.has_prev) {
      // Clip -> this layer's world, back through last frame's transform and
      // camera, -> last frame's clip.
      const vec2 world = aux.lv.to_world(
          {(v.x * 0.5f + 0.5f) * size.x + aux.lv.origin.x, (v.y * 0.5f + 0.5f) * size.y + aux.lv.origin.y});
      const vec2 prev_world = aux.object_moved ? aux.now_to_prev.apply(world) : world;
      const vec2 prev_clip = aux.lv_prev.to_clip(prev_world);
      vx = (v.x - prev_clip.x) * 0.5f * size.x;
      vy = (v.y - prev_clip.y) * 0.5f * size.y;
    }
    out.push_back({v.x, v.y, v.u, v.v, v.a, vx, vy, aux.depth, aux.mask.r, aux.mask.g, aux.mask.b, v.w});
  }
}

// ── Performance counters (spec/38_performance_panel/DESIGN.md section 3) ──

/// What the geometry walk gathers while the performance monitor collects.
struct draw_stats {
  size_t quads = 0;
  double overdraw = 0.0; ///< summed quad area / view area
  std::unordered_set<uint64_t> textures;
};

/// Set by render_viewport_deferred() while it walks a measured frame.
draw_stats* g_stats = nullptr;

/// @brief The part of the view (clip space, area 4) a quad covers.
double view_coverage(const geometry_vertex (&v)[4]) {
  double area = 0.0;
  float min_x = v[0].x, max_x = v[0].x, min_y = v[0].y, max_y = v[0].y;
  for (int i = 0; i < 4; ++i) {
    const geometry_vertex& a = v[i];
    const geometry_vertex& b = v[(i + 1) % 4];
    area += static_cast<double>(a.x) * b.y - static_cast<double>(b.x) * a.y;
    min_x = std::min(min_x, a.x);
    max_x = std::max(max_x, a.x);
    min_y = std::min(min_y, a.y);
    max_y = std::max(max_y, a.y);
  }
  const double w = max_x - min_x, h = max_y - min_y;
  if (w <= 0.0 || h <= 0.0)
    return 0.0;
  // Only the visible share of the quad's bounding box counts.
  const double in_w = std::max(0.0f, std::min(max_x, 1.0f) - std::max(min_x, -1.0f));
  const double in_h = std::max(0.0f, std::min(max_y, 1.0f) - std::max(min_y, -1.0f));
  return std::abs(area) * 0.5 / 4.0 * (in_w * in_h) / (w * h);
}

/// @brief Draws @p runs in order, setting the scissor when it changes, and
///        leaves the pass unrestricted.
void draw_geometry_runs(deferred_capable_renderer& gpu, const std::vector<geometry_run>& runs) {
  std::optional<rect> current;
  for (const geometry_run& run : runs) {
    if (!geometry_batch_key::same_scissor(current, run.key.scissor)) {
      gpu.set_gpu_scissor(run.key.scissor);
      current = run.key.scissor;
    }
    gpu.draw_gpu(run.key.pipeline, run.vertices.data(), static_cast<int>(run.vertices.size()), run.indices.data(),
        static_cast<int>(run.indices.size()), run.key.textures,
        run.key.uniform_bytes.empty() ? nullptr : run.key.uniform_bytes.data(), run.key.uniform_bytes.size());
  }
  if (current)
    gpu.set_gpu_scissor(std::nullopt);
}

void append_geometry_quad(std::vector<geometry_run>& runs, geometry_batch_key key, const geometry_vertex (&source)[4]) {
  geometry_vertex verts[4] = {source[0], source[1], source[2], source[3]};
  if (g_sight_alpha < 1.0f) {
    for (geometry_vertex& vert : verts)
      vert.a *= g_sight_alpha;
  }
  if (g_clip)
    key.scissor = *g_clip;
  if (g_stats) {
    ++g_stats->quads;
    g_stats->overdraw += view_coverage(verts);
    for (ImTextureID tex : key.textures)
      g_stats->textures.insert((uint64_t)tex);
    // Why this quad cannot join the run before it.
    if (!runs.empty() && !(runs.back().key == key)) {
      const geometry_batch_key& last = runs.back().key;
      perf::count(last.pipeline != key.pipeline ? perf::counter_id::breaks_shader
              : last.textures != key.textures   ? perf::counter_id::breaks_texture
                                                : perf::counter_id::breaks_params,
          1);
    }
  }
  if (runs.empty() || !(runs.back().key == key) || runs.back().vertices.size() + 4 > kMaxQuadsPerBatch * 4) {
    runs.emplace_back();
    runs.back().key = std::move(key);
  }
  geometry_run& run = runs.back();
  auto base = static_cast<uint16_t>(run.vertices.size());
  run.vertices.insert(run.vertices.end(), std::begin(verts), std::end(verts));
  static constexpr uint16_t kQuadIndexOffsets[6] = {0, 1, 2, 0, 2, 3};
  for (uint16_t offset : kQuadIndexOffsets)
    run.indices.push_back(static_cast<uint16_t>(base + offset));
  if (g_aux)
    record_aux_quad(runs.size(), verts);
}

// ── Text in the frame (spec/34_post_processing/DESIGN.md section 3.8) ──────

/// One font in one rendering mode on one renderer: glyph atlas + its pages
/// on the GPU.
struct gpu_font {
  std::shared_ptr<text::font_face> face;
  std::vector<gpu_dynamic_texture> pages;
  bool failed = false;
};

using gpu_font_key = std::tuple<const deferred_capable_renderer*, std::string, bool>;

std::map<gpu_font_key, gpu_font>& gpu_fonts() {
  static std::map<gpu_font_key, gpu_font> fonts;
  return fonts;
}

void forget_gpu_fonts(const deferred_capable_renderer* gpu) {
  auto& fonts = gpu_fonts();
  for (auto it = fonts.begin(); it != fonts.end();) {
    if (std::get<0>(it->first) == gpu)
      it = fonts.erase(it);
    else
      ++it;
  }
}

/// @brief The glyph atlas of @p fa on @p gpu, loading the font file on first
///        use; null if the file cannot be read or parsed (logged once).
gpu_font* resolve_gpu_font(deferred_capable_renderer& gpu, font_asset& fa, const wish::context& s) {
  static const bool hooked = (add_renderer_forget_hook(&forget_gpu_fonts), true);
  (void)hooked;
  const std::string path = fa.get_as<std::string>("path"_key, "");
  if (path.empty())
    return nullptr;
  const bool bitmap = fa.bitmap_rendering();
  gpu_font& font = gpu_fonts()[gpu_font_key{&gpu, path, bitmap}];
  if (font.face)
    return &font;
  if (font.failed)
    return nullptr;
  auto full_path = wish::file_service::resolve_or_fetch(
      path, s.resource_dir, s.allow_absolute_paths, s.allow_url_fetch, font_extensions());
  std::vector<uint8_t> bytes;
  if (!full_path.empty())
    if (auto data = vfs::read_all(full_path))
      bytes.assign(data->begin(), data->end());
  const text::glyph_mode mode = bitmap ? text::glyph_mode::bitmap : text::glyph_mode::sdf;
  font.face = full_path.empty() ? nullptr : text::font_face::load(std::move(bytes), mode);
  if (!font.face) {
    font.failed = true;
    log_error(kLogRendering, "text: cannot load font \"" + path + "\"");
    return nullptr;
  }
  // Fallback faces for codepoints the font lacks (CJK, symbols).
  std::vector<std::shared_ptr<text::font_face>> fallbacks;
  const std::string fallback_list = fa.get_as<std::string>("fallback_fonts"_key, "");
  size_t start = 0;
  while (start <= fallback_list.size() && !fallback_list.empty()) {
    size_t bar = fallback_list.find('|', start);
    if (bar == std::string::npos)
      bar = fallback_list.size();
    const std::string fallback_path = fallback_list.substr(start, bar - start);
    start = bar + 1;
    if (fallback_path.empty())
      continue;
    auto resolved = wish::file_service::resolve_or_fetch(
        fallback_path, s.resource_dir, s.allow_absolute_paths, s.allow_url_fetch, font_extensions());
    std::shared_ptr<text::font_face> face;
    if (!resolved.empty())
      if (auto data = vfs::read_all(resolved))
        face = text::font_face::load(std::vector<uint8_t>(data->begin(), data->end()), mode);
    if (face)
      fallbacks.push_back(std::move(face));
    else
      log_warning(kLogRendering, "text: cannot load fallback font \"" + fallback_path + "\"");
  }
  if (!fallbacks.empty())
    font.face->set_fallbacks(std::move(fallbacks));
  return &font;
}

/// @brief Uploads the dirty glyph pages of @p font (creating their GPU
///        textures) and returns page @p index's texture, or null if it is
///        not ready this frame.
ImTextureID glyph_page_texture(deferred_capable_renderer& gpu, gpu_font& font, int index) {
  auto& pages = font.face->pages();
  if (index < 0 || static_cast<size_t>(index) >= pages.size())
    return ImTextureID{};
  while (font.pages.size() < pages.size()) {
    font.pages.push_back(gpu.create_dynamic_texture(text::kPageSize, text::kPageSize));
    perf::memory_monitor::instance().label(font.pages.back(), perf::memory_category::fonts, "Text glyph page");
  }
  text::glyph_page& page = pages[static_cast<size_t>(index)];
  gpu_dynamic_texture handle = font.pages[static_cast<size_t>(index)];
  if (page.dirty) {
    gpu.update_dynamic_texture(handle, page.rgba.data());
    page.dirty = false;
  }
  ImTextureID tex = gpu.dynamic_texture_handle(handle);
  if (tex)
    gpu.set_texture_filter(tex, font.face->mode() == text::glyph_mode::bitmap ? texture_filter::Nearest
                                                                              : texture_filter::Linear);
  return tex;
}

gpu_pipeline_desc geometry_pipeline_desc();

/// @brief The font shader's pipeline: the geometry pass's vertex stage and
///        targets with text.frag.glsl (one sampler, the glyph page).
gpu_pipeline_desc text_pipeline_desc() {
  gpu_pipeline_desc desc = geometry_pipeline_desc();
#ifdef GENIE_SDL3_GPU_ENABLED
  desc.fragment_shader.bytecode = text_frag_spv();
#endif
#ifdef GENIE_SDL3_GL_ENABLED
  desc.fragment_shader.glsl_desktop_source = std::string(post_builtin_shaders::kTextFragSrc);
#endif
  desc.fragment_shader.sampler_count = 1;
  desc.fragment_shader.glsl_sampler_names = {"glyph_tex"};
  desc.fragment_shader.glsl_uniform_block = "TextUniforms";
  desc.fragment_shader.uniform_buffer_size = 32;
  return desc;
}

/// @brief Copies @p text's vertical alignment, overflow, minimum size and
///        line spacing fields into @p options.
void apply_text_style(const text_component& text, text::layout_options& options) {
  const uint32_t valign = text.get_as<bison::key_t>("vertical_align"_key, "Top"_key).id;
  options.valign = valign == "Middle"_key.id ? text::text_valign::middle
      : valign == "Bottom"_key.id            ? text::text_valign::bottom
                                             : text::text_valign::top;
  const uint32_t overflow = text.get_as<bison::key_t>("overflow"_key, "Wrap"_key).id;
  options.overflow = overflow == "Clip"_key.id ? text::text_overflow::clip
      : overflow == "Ellipsis"_key.id          ? text::text_overflow::ellipsis
      : overflow == "Shrink"_key.id            ? text::text_overflow::shrink
      : overflow == "Overflow"_key.id          ? text::text_overflow::overflow
                                               : text::text_overflow::wrap;
  options.min_font_size = text.get_as<float>("min_font_size"_key, 0.0f);
  options.line_spacing = text.get_as<float>("line_spacing"_key, 1.0f);
}

color4 color4_of(const field* f, color4 fallback) {
  return f ? static_cast<color4>(color4_field_view(const_cast<field&>(*f))) : fallback;
}

// ── Ground perspective (spec/49_fake_perspective/DESIGN.md) ─────────────────

/// @brief Appends the quad with world corners @p p (top-left, top-right,
///        bottom-right, bottom-left) and atlas uvs @p uv under @p view's
///        ground perspective. An @p upright surface is one billboard about
///        the ground point @p base (`view_2d::to_clip_upright()`). A flat one
///        is one quad whose vertices come from `view_2d::to_clip()` and carry
///        their depth factor as clip `w`, so the GPU interpolates uv
///        perspective-correctly: exact for any size or rotation, with no
///        subdivision. Quads sharing a corner share its projected vertex, so
///        tiles never crack (DESIGN 3.4, 3.5). @p tmpl supplies emissive,
///        tint and normal signs; @p mark_upright records the height above
///        @p base for the lighting pass.
/// @brief The world x an upright sprite is judged at by light occlusion and
///        sight: the centre of its object's own occluder when that is narrower
///        than the sprite (a tree's trunk under its canopy). Judged column by
///        column, the canopy would fall in its own trunk's shadow. None: each
///        column is judged at its own x (a wall as wide as its art).
/// @param width  The drawn sprite's local width.
std::optional<float> own_occluder_center(object& obj, float width, const view_2d& view) {
  const auto* occ = dynamic_cast<const occluder_component*>(obj.find_component("OccluderComponent"_key));
  if (!occ || !occ->enabled())
    return std::nullopt;
  std::vector<occlusion::edge> edges;
  if (!occ->append_edges(obj, 0, edges))
    return std::nullopt;
  float lo = view.turn(edges.front().a).x, hi = lo;
  for (const occlusion::edge& e : edges) {
    const float a = view.turn(e.a).x, b = view.turn(e.b).x;
    lo = std::min({lo, a, b});
    hi = std::max({hi, a, b});
  }
  if (hi - lo >= width * std::abs(obj.draw_transform().apply_vector({1.0f, 0.0f}).x))
    return std::nullopt;
  return 0.5f * (lo + hi);
}

/// @brief `geometry_vertex::upright` of an isometric view's walls facing
///        down-right and down-left on the ground (lighting.frag.glsl).
constexpr float kFacesRight = 253.0f / 255.0f;
constexpr float kFacesLeft = 252.0f / 255.0f;

/// @brief `geometry_vertex::upright` of a column @p dx world units right of
///        the x it is judged at: 2 + (128 + dx / 2) / 255, which the geometry
///        shader tells apart from a plain upright pixel (1).
float upright_offset_code(float dx) {
  return 2.0f + (128.0f + std::clamp(dx * 0.5f, -127.0f, 127.0f)) / 255.0f;
}

/// @brief Turns a ground surface's normal map with the view
///        (spec/53_view_directions 3.1): @p v's mirror signs become the signs
///        of the turned normal; a magnitude of 2 tells the geometry shader to
///        swap the map's x and y first.
void turn_normals(geometry_vertex& v, view_heading heading) {
  const float mx = v.normal_x, my = v.normal_y;
  switch (quarter_heading(heading)) {
  case view_heading::east:
    v.normal_x = 2.0f * my;
    v.normal_y = -2.0f * mx;
    break;
  case view_heading::south:
    v.normal_x = -mx;
    v.normal_y = -my;
    break;
  case view_heading::west:
    v.normal_x = -2.0f * my;
    v.normal_y = 2.0f * mx;
    break;
  default:
    break;
  }
  // Two more: turn the result an eighth (spec/61_isometric_view).
  if (is_diagonal(heading)) {
    v.normal_x += std::copysign(2.0f, v.normal_x);
    v.normal_y += std::copysign(2.0f, v.normal_y);
  }
}

void append_perspective_quad(std::vector<geometry_run>& runs, const geometry_batch_key& key, const view_2d& view,
    bool upright, bool mark_upright, vec2 base, const vec2 (&p)[4], const vec2 (&uv)[4], const geometry_vertex& tmpl,
    std::optional<float> judged_x = std::nullopt) {
  geometry_vertex verts[4];
  for (int i = 0; i < 4; ++i) {
    geometry_vertex v = tmpl;
    const vec2 c = upright ? view.to_clip_upright(base, p[i]) : view.to_clip(p[i]);
    v.x = c.x;
    v.y = c.y;
    v.u = uv[i].x;
    v.v = uv[i].y;
    if (!upright)
      v.w = view.depth(p[i].y);
    if (upright && mark_upright) {
      v.height = base.y - p[i].y;
      v.upright = judged_x ? upright_offset_code(p[i].x - *judged_x) : 1.0f;
    }
    verts[i] = v;
  }
  append_geometry_quad(runs, key, verts);
}

/// @brief Appends @p text's glyph quads (shadow first, then the text) to
///        @p runs, in the font shader, at the current sort position.
void append_text_quads(deferred_capable_renderer& gpu, const wish::context& s, asset_manager& am,
    const localization_manager* l10n, object& obj, text_component& text, const view_2d& view,
    std::vector<geometry_run>& runs) {
  const std::string& shown = text.display_text(l10n);
  if (shown.empty())
    return;
  font_asset* fa = text.resolved_font(am, l10n);
  if (!fa || fa->state().id != "loaded"_key.id)
    return;
  gpu_font* font = resolve_gpu_font(gpu, *fa, s);
  if (!font)
    return;

  // Laid out in view space and drawn through the north view.
  const view_2d draw = view.facing_north();
  const transform2d world =
      view.view_transform(obj.draw_transform(), !text.flat_on_ground(), object_floor_offset(obj));
  const rect box = text.local_rect();
  float font_size = text.font_size();
  if (font_size <= 0.0f)
    font_size = fa->get_as<float>("size"_key, 16.0f);
  font_size *= text.size_scale();
  const float sy = std::hypot(world.m01, world.m11);

  text::layout_options options;
  options.font_size = font_size;
  options.box_width = box.max.x - box.min.x;
  options.box_height = box.max.y - box.min.y;
  const uint32_t align = text.get_as<bison::key_t>("align"_key, "Left"_key).id;
  options.align = align == "Center"_key.id ? text::text_align::center
      : align == "Right"_key.id            ? text::text_align::right
                                           : text::text_align::left;
  options.pixel_size = std::max(1, static_cast<int>(std::lround(font_size * sy * view.zoom)));
  apply_text_style(text, options);
  const std::vector<text::laid_glyph> glyphs = text::layout_text(*font->face, shown, options);
  if (glyphs.empty())
    return;

  const bool sdf = font->face->mode() == text::glyph_mode::sdf;
  const float emissive = text.get_as<bool>("lit"_key, false) ? 0.0f : 1.0f;
  const color4 color = text.color();
  const color4 outline = color4_of(text.findField("outline_color"_key), color4{0, 0, 0, 1});
  const color4 shadow = color4_of(text.findField("shadow_color"_key), color4{0, 0, 0, 0.5f});
  const float outline_width = std::clamp(text.get_as<float>("outline_width"_key, 0.0f), 0.0f, 0.4f);
  // Fraction of the em -> SDF alpha units (kSdfDistanceScale per raster pixel).
  const float outline_sdf =
      sdf ? std::min(outline_width * text::kSdfPixels * text::kSdfDistanceScale / 255.0f, 0.49f) : 0.0f;
  vec2 shadow_offset{0.0f, 0.0f};
  if (const field* f = text.findField("shadow_offset"_key))
    shadow_offset = static_cast<vec2>(vec2_field_view(const_cast<field&>(*f)));

  gpu_pipeline_id pipeline = gpu.create_gpu_pipeline(text_pipeline_desc());

  auto uniforms = [&](const color4& outline_color) {
    std::vector<uint8_t> bytes(32, 0);
    const float data[8] = {outline_color.r, outline_color.g, outline_color.b, outline_color.a, sdf ? 1.0f : 0.0f,
        outline_sdf, 0.0f, 0.0f};
    std::memcpy(bytes.data(), data, sizeof(data));
    return bytes;
  };
  auto emit = [&](vec2 offset, const color4& tint, const std::vector<uint8_t>& bytes) {
    for (const text::laid_glyph& g : glyphs) {
      ImTextureID page = glyph_page_texture(gpu, *font, g.page);
      if (!page)
        continue;
      if (view.needs_upright()) {
        // Glyphs lie in the ground or stand on it with the text (spec/49 3.3).
        const vec2 corners[4] = {world.apply({g.x0 + offset.x, g.y0 + offset.y}),
            world.apply({g.x1 + offset.x, g.y0 + offset.y}), world.apply({g.x1 + offset.x, g.y1 + offset.y}),
            world.apply({g.x0 + offset.x, g.y1 + offset.y})};
        const vec2 uvs[4] = {{g.u0, g.v0}, {g.u1, g.v0}, {g.u1, g.v1}, {g.u0, g.v1}};
        geometry_vertex tmpl{};
        tmpl.emissive = emissive;
        tmpl.r = tint.r;
        tmpl.g = tint.g;
        tmpl.b = tint.b;
        tmpl.a = tint.a;
        append_perspective_quad(runs, geometry_batch_key{pipeline, {page}, bytes}, draw, !text.flat_on_ground(),
            false, world.apply(object_floor_offset(obj)), corners, uvs, tmpl);
        continue;
      }
      const ImVec2 c1 = to_im(draw.to_clip(world.apply({g.x0 + offset.x, g.y0 + offset.y})));
      const ImVec2 c2 = to_im(draw.to_clip(world.apply({g.x1 + offset.x, g.y0 + offset.y})));
      const ImVec2 c3 = to_im(draw.to_clip(world.apply({g.x1 + offset.x, g.y1 + offset.y})));
      const ImVec2 c4 = to_im(draw.to_clip(world.apply({g.x0 + offset.x, g.y1 + offset.y})));
      geometry_vertex verts[4] = {
          {c1.x, c1.y, g.u0, g.v0, emissive, tint.r, tint.g, tint.b, tint.a},
          {c2.x, c2.y, g.u1, g.v0, emissive, tint.r, tint.g, tint.b, tint.a},
          {c3.x, c3.y, g.u1, g.v1, emissive, tint.r, tint.g, tint.b, tint.a},
          {c4.x, c4.y, g.u0, g.v1, emissive, tint.r, tint.g, tint.b, tint.a},
      };
      append_geometry_quad(runs, geometry_batch_key{pipeline, {page}, bytes}, verts);
    }
  };
  if (shadow_offset.x != 0.0f || shadow_offset.y != 0.0f)
    emit(shadow_offset, shadow, uniforms(shadow));
  emit({0.0f, 0.0f}, color, uniforms(outline));
}

/// @brief The natural size of @p text (UI `Content` sizing, spec/44_game_ui
///        section 5.2), wrapped at @p wrap_width when > 0; `std::nullopt`
///        while its font is not loaded.
std::optional<vec2> measure_ui_text(deferred_capable_renderer& gpu, const wish::context& s, asset_manager& am,
    const localization_manager* l10n, text_component& text, float wrap_width, float zoom) {
  font_asset* fa = text.resolved_font(am, l10n);
  if (!fa || fa->state().id != "loaded"_key.id)
    return std::nullopt;
  gpu_font* font = resolve_gpu_font(gpu, *fa, s);
  if (!font)
    return std::nullopt;
  const std::string& shown = text.display_text(l10n);
  float font_size = text.font_size();
  if (font_size <= 0.0f)
    font_size = fa->get_as<float>("size"_key, 16.0f);
  font_size *= text.size_scale();
  text::layout_options options;
  apply_text_style(text, options);
  options.font_size = font_size;
  options.box_width = std::max(0.0f, wrap_width);
  options.box_height = 0.0f;
  options.overflow = text::text_overflow::wrap;
  options.pixel_size = std::max(1, static_cast<int>(std::lround(font_size * zoom)));
  const text::layout_result measured = text::measure_text(*font->face, shown, options);
  return vec2{measured.width, measured.height};
}

/// @brief Measures @p str in @p text's font and size on one line (text
///        input caret placement, spec/44_game_ui section 6.10).
std::optional<vec2> measure_ui_string(deferred_capable_renderer& gpu, const wish::context& s, asset_manager& am,
    const localization_manager* l10n, text_component& text, const std::string& str, float zoom) {
  font_asset* fa = text.resolved_font(am, l10n);
  if (!fa || fa->state().id != "loaded"_key.id)
    return std::nullopt;
  gpu_font* font = resolve_gpu_font(gpu, *fa, s);
  if (!font)
    return std::nullopt;
  float font_size = text.font_size();
  if (font_size <= 0.0f)
    font_size = fa->get_as<float>("size"_key, 16.0f);
  font_size *= text.size_scale();
  text::layout_options options;
  apply_text_style(text, options);
  options.font_size = font_size;
  options.box_width = 0.0f;
  options.box_height = 0.0f;
  options.overflow = text::text_overflow::wrap; // box_width 0: no wrapping
  options.pixel_size = std::max(1, static_cast<int>(std::lround(font_size * zoom)));
  const text::layout_result measured = text::measure_text(*font->face, str, options);
  return vec2{measured.width, measured.height};
}

/// @brief Appends one geometry quad per live particle of @p emitter (owned
///        by @p obj) to @p runs, **oldest first** so newer particles cover
///        older ones (spec/28_unified_deferred_rendering/DESIGN.md section
///        3.6). Called at the emitter's `kEmitterCell` place in
///        `sort_cells()` order, so the particles are drawn, blended and lit
///        exactly like sprites. Each particle shows its own frame of
///        `particle_emitter_component::source()`.
/// @param view         The emitter's layer view (`layer_view()`).
/// @param pipeline     The fixed geometry pipeline.
/// @param flat_normal  Placeholder for an atlas without normal pages.
void append_emitter_particle_quads(wish::imgui_renderer& r, object& obj, particle_emitter_component& emitter,
    asset_manager& am, const wish::context& s, particle_manager& pm, const view_2d& view, gpu_pipeline_id pipeline,
    ImTextureID flat_normal, std::vector<geometry_run>& runs, bool vertical) {
  std::vector<particle_manager::particle_draw_info> particles;
  pm.for_each_live_particle(obj.id(), [&](const particle_manager::particle_draw_info& p) { particles.push_back(p); });
  std::stable_sort(particles.begin(), particles.end(),
      [](const particle_manager::particle_draw_info& a, const particle_manager::particle_draw_info& b) {
        return a.age > b.age;
      });

  const rect camera_rect = view.visible_rect();
  const view_2d draw = view.facing_north();
  auto to_clip = [&](vec2 world) { return to_im(draw.to_clip(world)); };
  const float emissive = emitter.emissive();
  // In a vertical-plane scene an upright emitter's y is height above its own
  // ground point, not depth (spec/55_side_view 3.4).
  const bool standing = vertical && !emitter.flat_on_ground();
  const vec2 base = obj.world_transform().apply({0.0f, 0.0f});
  const atlas_ref& source = emitter.source(am);
  for (const auto& p : particles) {
    const atlas_image_entry* entry = source.image(p.frame);
    if (!entry)
      break; // no such image, or still loading
    auto image = resolve_atlas_image(r, *source.atlas(), source.path(), *entry, s);
    if (!image)
      continue;

    float half = p.size * 0.5f;
    rect world_rect{{p.world_position.x - half, p.world_position.y - half},
        {p.world_position.x + half, p.world_position.y + half}};
    if (world_rect.max.x < camera_rect.min.x || world_rect.min.x > camera_rect.max.x ||
        (!standing && (world_rect.max.y < camera_rect.min.y || world_rect.min.y > camera_rect.max.y)))
      continue;

    // The quad in view space: a flat particle turns with the ground, an
    // upright one only moves to its turned position.
    vec2 corners[4] = {{world_rect.min.x, world_rect.min.y}, {world_rect.max.x, world_rect.min.y},
        {world_rect.max.x, world_rect.max.y}, {world_rect.min.x, world_rect.max.y}};
    const vec2 moved = standing ? view.turn(base) - base : view.turn(p.world_position) - p.world_position;
    for (vec2& c : corners)
      c = emitter.flat_on_ground() ? view.turn(c) : c + moved;
    if (view.needs_upright()) {
      // Each particle lies in the ground or stands on it at its own position.
      const vec2 uvs[4] = {{image->uv.min.x, image->uv.min.y}, {image->uv.max.x, image->uv.min.y},
          {image->uv.max.x, image->uv.max.y}, {image->uv.min.x, image->uv.max.y}};
      geometry_vertex tmpl{};
      tmpl.emissive = emissive;
      tmpl.r = p.tint.r;
      tmpl.g = p.tint.g;
      tmpl.b = p.tint.b;
      tmpl.a = p.tint.a;
      if (emitter.flat_on_ground())
        turn_normals(tmpl, view.heading);
      append_perspective_quad(runs,
          geometry_batch_key{pipeline, {image->albedo, image->normal ? image->normal : flat_normal}, {}}, draw,
          !emitter.flat_on_ground(), false, view.turn(standing ? base : p.world_position), corners, uvs, tmpl);
      continue;
    }
    ImVec2 c1 = to_clip(corners[0]);
    ImVec2 c2 = to_clip(corners[1]);
    ImVec2 c3 = to_clip(corners[2]);
    ImVec2 c4 = to_clip(corners[3]);
    const color4& t = p.tint;
    geometry_vertex verts[4] = {
        {c1.x, c1.y, image->uv.min.x, image->uv.min.y, emissive, t.r, t.g, t.b, t.a},
        {c2.x, c2.y, image->uv.max.x, image->uv.min.y, emissive, t.r, t.g, t.b, t.a},
        {c3.x, c3.y, image->uv.max.x, image->uv.max.y, emissive, t.r, t.g, t.b, t.a},
        {c4.x, c4.y, image->uv.min.x, image->uv.max.y, emissive, t.r, t.g, t.b, t.a},
    };
    if (emitter.flat_on_ground()) {
      for (geometry_vertex& vert : verts)
        turn_normals(vert, view.heading);
    }
    ImTextureID normal = image->normal ? image->normal : flat_normal;
    append_geometry_quad(runs, geometry_batch_key{pipeline, {image->albedo, normal}, {}}, verts);
  }
}

/// @brief Appends the ambient occlusion bands of a tile face right after its
///        quad (spec/60_tilemap_ambient_occlusion/DESIGN.md section 3.5): parts
///        of the same quad, drawn again in black at the band's occlusion. The
///        blend darkens the albedo and rewrites the other targets with the
///        values they hold; @p key is the tile's, so the run goes on.
/// @param vertex_at  The tile quad's vertex at a point of the face's unit
///                   square ((0, 0) the image's top left).
template <typename VertexAt>
void append_ao_quads(std::vector<geometry_run>& runs, const geometry_batch_key& key, const tilemap_component& map,
    ao_mask mask, const VertexAt& vertex_at) {
  std::array<ao_band, 8> bands;
  const size_t count = ao_bands(mask, map.ao_radius(), map.ao_strength(), bands);
  for (size_t b = 0; b < count; ++b) {
    geometry_vertex verts[4];
    for (size_t i = 0; i < 4; ++i) {
      verts[i] = vertex_at(bands[b].at[i]);
      verts[i].r = verts[i].g = verts[i].b = 0.0f;
      // A glowing surface is not darkened.
      verts[i].a *= bands[b].occlusion[i] * (1.0f - verts[i].emissive);
    }
    append_geometry_quad(runs, key, verts);
  }
  if (g_stats)
    perf::count(perf::counter_id::ao_quads, static_cast<double>(count));
}

/// @brief The slice of the grid a Scene view paints on, while the tiles
///        outside it are faded (`editor_manager::highlight_tile_slice()`).
struct tile_focus {
  tile_axis axis = tile_axis::level;
  float lo = 0.0f, hi = 0.0f; ///< World units along the axis.
  bool top = false;           ///< Floors at `hi` belong too (painting block tops).
};

/// Set while a Scene view draws its tiles with a focus.
const tile_focus* g_tile_focus = nullptr;

/// @brief The tint of the faces of one map: its colour, faded for those
///        outside `g_tile_focus`.
class tile_tint {
 public:
  tile_tint(const tilemap_component& map, const tileset_asset& ts) : color_(map.color()) {
    if (!g_tile_focus || map.tile_sprite())
      return;
    focus_ = g_tile_focus;
    grid_ = map.grid(&ts);
    world_ = map.draw_transform();
    base_ = map.owner() ? placed_height(*map.owner()) : 0.0f;
    unit_ = map.level_unit();
  }

  color4 operator()(tile_coord cell, face_ref at) const {
    if (!focus_ || shows(cell, at))
      return color_;
    // See-through, so a floor does not hide the slice under it.
    constexpr float kShade = 0.4f, kAlpha = 0.3f;
    return {color_.r * kShade, color_.g * kShade, color_.b * kShade, color_.a * kAlpha};
  }

 private:
  bool shows(tile_coord cell, face_ref at) const {
    constexpr float kSlack = 0.01f;
    if (focus_->axis != tile_axis::level) {
      const vec2 centre = world_.apply(grid_.cell_centre(cell));
      const float along = focus_->axis == tile_axis::row ? centre.y : centre.x;
      return along > focus_->lo && along < focus_->hi;
    }
    const float z = base_ + static_cast<float>(at.level) * unit_;
    return (z > focus_->lo - kSlack && z < focus_->hi - kSlack) ||
        (focus_->top && at.face == tile_face::floor && std::abs(z - focus_->hi) < kSlack);
  }

  color4 color_;
  const tile_focus* focus_ = nullptr;
  tile_grid grid_;
  transform2d world_;
  float base_ = 0.0f, unit_ = 0.0f;
};

#ifndef GENIE_PLAYER_ONLY
/// @brief The slice Scene view @p base paints on, for `g_tile_focus`: nothing
///        unless the editor highlights it and the selected map has slices.
std::optional<tile_focus> make_tile_focus(context& gs, const view_2d& base) {
  const editor_manager& em = *gs.editor_manager;
  if (!em.highlight_tile_slice())
    return std::nullopt;
  const auto target = selected_tilemap(gs);
  if (!target || !target->map->takes_structure(target->ts))
    return std::nullopt;
  tile_focus f;
  f.axis = slice_axis(base.pitch, base.heading);
  const auto slice = static_cast<float>(em.tile_slice(f.axis));
  if (f.axis == tile_axis::level) {
    const float unit = target->map->level_unit();
    f.lo = placed_height(*target->obj) + slice * unit;
    f.hi = f.lo + unit;
    f.top = em.current_tile_surface() == tile_surface::top;
    return f;
  }
  const transform2d world = target->map->world_transform();
  const vec2 cell = target->map->grid(target->ts).cell_size();
  const bool row = f.axis == tile_axis::row;
  const float size = row ? cell.y * std::abs(world.m11) : cell.x * std::abs(world.m00);
  f.lo = (row ? world.ty : world.tx) + slice * size;
  f.hi = f.lo + size;
  return f;
}
#endif // GENIE_PLAYER_ONLY

/// @brief The map whose tile edges are drawn, while a Scene view draws it
///        (`editor_manager::show_tile_edges()`).
struct tile_edge_overlay {
  const tilemap_component* map = nullptr;
  ImTextureID white{};
};

/// Set while a Scene view draws its tiles with their edges.
const tile_edge_overlay* g_tile_edges = nullptr;

/**
 * @brief Draws the edges of a map's faces as unlit lines among its quads, so
 *        that whatever is drawn over a face hides them too
 *        (spec/30_tilemaps/DESIGN.md section 6.1).
 *
 * Lines need a texture of their own, which would end the batch at every tile.
 * Faces of one plane never cover each other, so their lines wait until the
 * plane changes. Does nothing unless `g_tile_edges` names the map.
 */
class tile_edge_lines {
 public:
  /// The plane a face lies in: its direction, level and ground line.
  using plane = std::tuple<tile_face, int32_t, float>;

  tile_edge_lines(std::vector<geometry_run>& runs, const tilemap_component& map, const view_2d& view,
      gpu_pipeline_id pipeline, ImTextureID flat_normal)
      : runs_(runs), size_(view.size) {
    if (g_tile_edges && g_tile_edges->map == &map)
      key_ = {pipeline, {g_tile_edges->white, flat_normal}, {}};
  }
  ~tile_edge_lines() { flush(); }
  tile_edge_lines(const tile_edge_lines&) = delete;
  tile_edge_lines& operator=(const tile_edge_lines&) = delete;

  bool active() const { return key_.pipeline != nullptr; }

  /// @brief Call before appending a face of @p next: draws the lines of the
  ///        former plane, which that face may cover.
  void enter(const plane& next) {
    if (plane_ != next)
      flush();
    plane_ = next;
  }

  /// @brief Adds the outline of a face, inside its edges so that it never
  ///        shows past the face. A face turned away or edge on has none.
  /// @param vertex_at  The face's vertex at a point of its unit square ((0, 0)
  ///                   the image's top left).
  /// @param mirrored   Its image is mirrored, so its front runs the other way.
  template <typename VertexAt>
  void add(const VertexAt& vertex_at, bool mirrored = false) {
    constexpr float kPixels = 1.0f;  // two where faces meet
    constexpr float kMaxShare = 0.2f; // of a small face
    constexpr float kMinArea = 0.5f;
    if (!active())
      return;
    vec2 p[4];
    const vec2 square[4] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}};
    for (int i = 0; i < 4; ++i) {
      const geometry_vertex v = vertex_at(square[i]);
      p[i] = {v.x * 0.5f * size_.x, v.y * 0.5f * size_.y};
    }
    float area = 0.0f;
    for (int i = 0; i < 4; ++i)
      area += 0.5f * (p[i].x * p[(i + 1) % 4].y - p[(i + 1) % 4].x * p[i].y);
    if (mirrored)
      area = -area;
    if (area < kMinArea)
      return;
    const float across = 0.5f * ((p[1] - p[0]).length() + (p[2] - p[3]).length());
    const float down = 0.5f * ((p[3] - p[0]).length() + (p[2] - p[1]).length());
    const float du = std::min(kPixels * down / area, kMaxShare);
    const float dv = std::min(kPixels * across / area, kMaxShare);
    const rect bands[4] = {{{0.0f, 0.0f}, {1.0f, dv}}, {{0.0f, 1.0f - dv}, {1.0f, 1.0f}},
        {{0.0f, dv}, {du, 1.0f - dv}}, {{1.0f - du, dv}, {1.0f, 1.0f - dv}}};
    for (const rect& b : bands)
      for (const vec2 at : {b.min, vec2{b.max.x, b.min.y}, b.max, vec2{b.min.x, b.max.y}}) {
        geometry_vertex v = vertex_at(at);
        v.u = v.v = 0.5f;
        v.r = 0.45f;
        v.g = 0.95f;
        v.b = 1.0f;
        v.emissive = 1.0f;
        v.height = v.upright = 0.0f;
        pending_.push_back(v);
      }
  }

  void flush() {
    for (size_t i = 0; i + 3 < pending_.size(); i += 4) {
      const geometry_vertex quad[4] = {pending_[i], pending_[i + 1], pending_[i + 2], pending_[i + 3]};
      append_geometry_quad(runs_, key_, quad);
    }
    pending_.clear();
  }

 private:
  std::vector<geometry_run>& runs_;
  vec2 size_;
  geometry_batch_key key_;
  std::optional<plane> plane_;
  std::vector<geometry_vertex> pending_; ///< Four per line.
};

/// @brief Appends one quad per tile of @p tiles (already in draw order) of
///        tilemap @p map: atlas albedo/normal pages, the map's tint and
///        emissive (spec/30_tilemaps/DESIGN.md section 4.2). Called at the
///        tilemap's `kTilemapCell` place, or per `kTilemapTileCell`.
///        Shadows (spec/33_2d_shadows/DESIGN.md section 5.3): with
///        @p shadow_rec, each tile's receiver record is appended when it
///        affects the mask; @p facing_scale > 0 (clip y to reference-plane
///        units) writes the upright facing data of an `Upright` map that
///        receives (section 3.6).
void append_tile_quads(wish::imgui_renderer& r, tilemap_component& map, const std::vector<tile_draw>& tiles,
    const wish::context& s, const view_2d& view, gpu_pipeline_id pipeline, ImTextureID flat_normal,
    std::vector<geometry_run>& runs, shadow_layer* shadow_rec = nullptr, float facing_scale = 0.0f,
    bool ambient_occlusion = false) {
  atlas_asset* atlas = map.cached_atlas();
  tileset_asset* ts = map.cached_tileset();
  if (!atlas || !ts || tiles.empty())
    return;
  tilemap_ao_cache* ao = prepare_tilemap_ao(map, *ts, ambient_occlusion);
  const tile_grid grid = map.grid(ts);
  const std::string& atlas_path = ts->definition().atlas;
  const bool has_normal = atlas->page_count(atlas_channel::Normal) > 0;
  const view_2d draw = view.facing_north();
  const transform2d map_world = map.draw_transform();
  // A mirrored tile's normals are mirrored with it.
  const float normal_x = map.flip_x() ? -1.0f : 1.0f;
  const float normal_y = map.flip_y() ? -1.0f : 1.0f;
  const tile_tint tint(map, *ts);
  const tilemap_component::page_ref page = map.shown_page(view.heading);
  const float emissive = std::clamp(map.emissive(), 0.0f, 1.0f);
  auto to_clip = [&](vec2 w) { return to_im(draw.to_clip(w)); };
  const bool upright = facing_scale > 0.0f && !map.flat_on_ground() && map.receives_shadows();
  const object* owner = map.owner();
  // The owner's Floor Pivot shifts where every upright tile stands: a tilemap
  // drawn as the upper boxes of a stack shares the bottom box's floor.
  const vec2 floor_pivot = map.owner() ? object_floor_offset(*map.owner()) : vec2{0.0f, 0.0f};
  tile_edge_lines edges(runs, map, view, pipeline, flat_normal);
  for (const tile_draw& tile : tiles) {
    const atlas_image_entry* entry = &atlas->image(tile.image);
    ImTextureID albedo = resolve_atlas_page_texture(r, *atlas, atlas_path, atlas_channel::Albedo, entry->page, s);
    if (!albedo)
      continue;
    ImTextureID normal = has_normal
        ? resolve_atlas_page_texture(r, *atlas, atlas_path, atlas_channel::Normal, entry->page, s)
        : ImTextureID{};
    if (!normal)
      normal = flat_normal;
    const color4 t = tint(tile.cell, {});
    const rect& l = tile.local;
    // In view space: the ground turns; a billboard moves to its turned feet.
    const transform2d world = view.heading == view_heading::north ? map_world
        : map.flat_on_ground()
        ? view.view_transform(map_world, false)
        : view.view_transform(map_world, true, tile_floor_point(map, tile.cell, view.heading) + floor_pivot);
    // The outline of the tile just appended: a floor's cell, or an upright
    // tile's card, which the next one may cover.
    auto append_edges = [&] {
      if (!edges.active())
        return;
      if (!map.flat_on_ground()) {
        const geometry_vertex* card = runs.back().vertices.data() + runs.back().vertices.size() - 4;
        const geometry_vertex c[4] = {card[0], card[1], card[2], card[3]};
        edges.add([&](vec2 at) {
          geometry_vertex v = c[0];
          v.x += (c[1].x - c[0].x) * at.x + (c[3].x - c[0].x) * at.y;
          v.y += (c[1].y - c[0].y) * at.x + (c[3].y - c[0].y) * at.y;
          return v;
        }, map.flip_x() != map.flip_y());
        edges.flush();
        return;
      }
      const tile_polygon poly = grid.cell_polygon(tile.cell); // top left, top right, bottom right, bottom left
      edges.add([&](vec2 at) {
        const vec2 ground = world.apply(poly[0] + (poly[1] - poly[0]) * at.x + (poly[3] - poly[0]) * at.y);
        const vec2 clip = draw.to_clip(ground);
        geometry_vertex v{};
        v.x = clip.x;
        v.y = clip.y;
        v.a = t.a;
        if (view.needs_upright())
          v.w = draw.depth(ground.y);
        return v;
      }, world.m00 * world.m11 - world.m01 * world.m10 < 0.0f);
    };
    // The cell's part of the image, darkened along its creases. Only floors get
    // here with a cache, so every point lies on the ground. An image smaller
    // than its cell has no texels to redraw there.
    auto append_ao = [&](const geometry_vertex& tmpl) {
      const ao_mask mask = ao ? ao->mask(tile.cell, {}) : ao_mask{0};
      if (!mask)
        return;
      const rect cell = grid.cell_bounds(tile.cell);
      const vec2 size = l.max - l.min;
      constexpr float kSlack = 1e-2f;
      if (cell.min.x < l.min.x - kSlack || cell.min.y < l.min.y - kSlack || cell.max.x > l.max.x + kSlack ||
          cell.max.y > l.max.y + kSlack)
        return;
      const tile_polygon poly = grid.cell_polygon(tile.cell); // top left, top right, bottom right, bottom left
      const vec2 origin = poly[0], across = poly[1] - origin, down = poly[3] - origin;
      append_ao_quads(runs, geometry_batch_key{pipeline, {albedo, normal}, {}}, map, mask, [&](vec2 at) {
        const vec2 local = origin + across * at.x + down * at.y;
        const vec2 ground = world.apply(local);
        const vec2 clip = draw.to_clip(ground);
        geometry_vertex v = tmpl;
        v.x = clip.x;
        v.y = clip.y;
        v.u = entry->uv.min.x + (entry->uv.max.x - entry->uv.min.x) * (local.x - l.min.x) / size.x;
        v.v = entry->uv.min.y + (entry->uv.max.y - entry->uv.min.y) * (local.y - l.min.y) / size.y;
        if (view.needs_upright())
          v.w = draw.depth(ground.y);
        return v;
      });
    };
    if (view.needs_upright()) {
      // Flat tiles are ground; upright tiles stand on their cell's bottom
      // edge (spec/49 DESIGN 3.4).
      const vec2 corners[4] = {world.apply({l.min.x, l.min.y}), world.apply({l.max.x, l.min.y}),
          world.apply({l.max.x, l.max.y}), world.apply({l.min.x, l.max.y})};
      const vec2 uvs[4] = {{entry->uv.min.x, entry->uv.min.y}, {entry->uv.max.x, entry->uv.min.y},
          {entry->uv.max.x, entry->uv.max.y}, {entry->uv.min.x, entry->uv.max.y}};
      // The floor: the tile's own cell bottom, or for a piece stacked in z on
      // other pieces of its stamp, the bottom of the stack (spec/49 3.4).
      const float foot = map.flat_on_ground() ? (map.flip_y() ? l.min.y : l.max.y)
                                              : tile_floor_y(map, tile.cell, page);
      geometry_vertex tmpl{};
      tmpl.emissive = emissive;
      tmpl.r = t.r;
      tmpl.g = t.g;
      tmpl.b = t.b;
      tmpl.a = t.a;
      tmpl.normal_x = normal_x;
      tmpl.normal_y = normal_y;
      if (map.flat_on_ground())
        turn_normals(tmpl, view.heading);
      append_perspective_quad(runs, geometry_batch_key{pipeline, {albedo, normal}, {}}, draw,
          !map.flat_on_ground(), facing_scale > 0.0f && map.receives_shadows(),
          world.apply({(l.min.x + l.max.x) * 0.5f + floor_pivot.x, foot + floor_pivot.y}), corners, uvs, tmpl);
      append_ao(tmpl);
      append_edges();
      if (shadow_rec) {
        shadow_receiver rec =
            make_tile_shadow_receiver(map, tile.cell, l, world, owner, entry->uv.min, entry->uv.max, albedo);
        if (shadow_receiver_matters(rec))
          shadow_rec->cells.push_back(rec);
      }
      continue;
    }
    ImVec2 c1 = to_clip(world.apply({l.min.x, l.min.y}));
    ImVec2 c2 = to_clip(world.apply({l.max.x, l.min.y}));
    ImVec2 c3 = to_clip(world.apply({l.max.x, l.max.y}));
    ImVec2 c4 = to_clip(world.apply({l.min.x, l.max.y}));
    geometry_vertex verts[4] = {
        {c1.x, c1.y, entry->uv.min.x, entry->uv.min.y, emissive, t.r, t.g, t.b, t.a},
        {c2.x, c2.y, entry->uv.max.x, entry->uv.min.y, emissive, t.r, t.g, t.b, t.a},
        {c3.x, c3.y, entry->uv.max.x, entry->uv.max.y, emissive, t.r, t.g, t.b, t.a},
        {c4.x, c4.y, entry->uv.min.x, entry->uv.max.y, emissive, t.r, t.g, t.b, t.a},
    };
    for (geometry_vertex& vert : verts) {
      vert.normal_x = normal_x;
      vert.normal_y = normal_y;
      if (map.flat_on_ground())
        turn_normals(vert, view.heading);
    }
    if (upright) {
      const float foot = map.flip_y() ? l.min.y : l.max.y;
      const float base_y = draw.to_clip(world.apply({(l.min.x + l.max.x) * 0.5f, foot})).y;
      for (geometry_vertex& vert : verts) {
        vert.height = (base_y - vert.y) * facing_scale;
        vert.upright = 1.0f;
      }
    }
    append_geometry_quad(runs, geometry_batch_key{pipeline, {albedo, normal}, {}}, verts);
    append_ao(verts[0]);
    append_edges();
    if (shadow_rec) {
      shadow_receiver rec =
          make_tile_shadow_receiver(map, tile.cell, l, world, owner, entry->uv.min, entry->uv.max, albedo);
      if (shadow_receiver_matters(rec))
        shadow_rec->cells.push_back(rec);
    }
  }
}

/// @brief Appends wall faces (spec/53_view_directions/DESIGN.md section 3.5):
///        every vertex is a ground point and a height, projected on its own,
///        so faces and floor tiles meet without cracks.
void append_wall_quads(wish::imgui_renderer& r, tilemap_component& map, const std::vector<wall_draw>& walls,
    const wish::context& s, const view_2d& view, gpu_pipeline_id pipeline, ImTextureID flat_normal,
    std::vector<geometry_run>& runs, float facing_scale, shadow_layer* shadow_rec = nullptr,
    const void* owner = nullptr, bool ambient_occlusion = false) {
  atlas_asset* atlas = map.cached_atlas();
  tileset_asset* ts = map.cached_tileset();
  if (!atlas || !ts || walls.empty())
    return;
  tilemap_ao_cache* ao = prepare_tilemap_ao(map, *ts, ambient_occlusion);
  // The world size of a cell; a level is as tall as a cell is deep.
  const vec2 cell_size = map.grid(ts).cell_size();
  const transform2d map_world = map.draw_transform();
  const vec2 cell_world{cell_size.x * map_world.m00, cell_size.y * map_world.m11};
  const std::string& atlas_path = ts->definition().atlas;
  const bool has_normal = atlas->page_count(atlas_channel::Normal) > 0;
  const view_2d draw = view.facing_north();
  const tile_tint tint(map, *ts);
  const float emissive = std::clamp(map.emissive(), 0.0f, 1.0f);
  const bool lit_upright = facing_scale > 0.0f && map.receives_shadows();
  tile_edge_lines edges(runs, map, view, pipeline, flat_normal);
  for (const wall_draw& w : walls) {
    const atlas_image_entry* entry = &atlas->image(w.image);
    const vec2 a = view.turn(w.left), b = view.turn(w.right);
    // A face is seen only from outside its block.
    if (!w.flat() && !face_in_sight(view, a, b, w.bottom, w.top))
      continue;
    ImTextureID albedo = resolve_atlas_page_texture(r, *atlas, atlas_path, atlas_channel::Albedo, entry->page, s);
    if (!albedo)
      continue;
    ImTextureID normal = has_normal
        ? resolve_atlas_page_texture(r, *atlas, atlas_path, atlas_channel::Normal, entry->page, s)
        : ImTextureID{};
    if (!normal)
      normal = flat_normal;
    const color4 t = tint(w.cell, w.at);
    const float u0 = entry->uv.min.x, u1 = entry->uv.max.x;
    struct corner {
      vec2 ground;
      float height, u, v;
    };
    std::array<corner, 4> corners{{{a, w.top, u0, entry->uv.min.y}, {b, w.top, u1, entry->uv.min.y},
        {b, w.bottom, u1, entry->uv.max.y}, {a, w.bottom, u0, entry->uv.max.y}}};
    if (w.flat()) {
      const float u[4] = {u0, u1, u1, u0};
      const float v[4] = {entry->uv.min.y, entry->uv.min.y, entry->uv.max.y, entry->uv.max.y};
      for (int i = 0; i < 4; ++i)
        corners[i] = {view.turn(w.ground[i]), w.heights[i], u[i], v[i]};
    }
    // Along the diagonal every wall stands at an angle: the lighting pass is
    // told which way it faces (lighting.frag.glsl).
    const bool angled = is_diagonal(view.heading) && !w.flat();
    const float facing = !angled ? 1.0f : a.y > b.y ? kFacesRight : kFacesLeft;
    auto vertex_of = [&](const corner& c) {
      const vec2 p = draw.to_clip_raised(c.ground, {c.ground.x, c.ground.y - c.height});
      geometry_vertex v{};
      v.x = p.x;
      v.y = p.y;
      v.u = c.u;
      v.v = c.v;
      v.emissive = emissive;
      v.r = t.r;
      v.g = t.g;
      v.b = t.b;
      v.a = t.a;
      v.normal_x = 1.0f;
      v.w = draw.depth(c.ground.y);
      // A raised floor is lit as ground at its screen position (DESIGN 4.1).
      if (lit_upright && !w.flat()) {
        v.height = (draw.to_clip(c.ground).y - p.y) * facing_scale;
        v.upright = facing;
      }
      return v;
    };
    const geometry_vertex verts[4] = {
        vertex_of(corners[0]), vertex_of(corners[1]), vertex_of(corners[2]), vertex_of(corners[3])};
    const bool along_x = w.at.face == tile_face::south || w.at.face == tile_face::north;
    edges.enter({w.at.face, w.at.level * (w.flat() ? 1 : 0), w.flat() ? 0.0f : along_x ? w.left.y : w.left.x});
    append_geometry_quad(runs, geometry_batch_key{pipeline, {albedo, normal}, {}}, verts);
    const ao_mask mask = ao ? ao->mask(w.cell, w.at) : ao_mask{0};
    if (mask || edges.active()) {
      // The cell's share of the image, from its bottom left: a floor's image
      // is fitted to the cell, a wall's may reach past it.
      vec2 share{1.0f, 1.0f};
      if (!w.flat()) {
        const float width = std::abs(w.right.x - w.left.x) + std::abs(w.right.y - w.left.y);
        share = {(along_x ? cell_world.x : cell_world.y) / std::max(width, 1e-4f),
            cell_world.y / std::max(w.top - w.bottom, 1e-4f)};
      }
      const auto vertex_at = [&](vec2 at) {
        const float x = at.x * share.x, y = 1.0f - (1.0f - at.y) * share.y;
        const auto mix = [&](auto field) {
          return (corners[0].*field * (1.0f - x) + corners[1].*field * x) * (1.0f - y) +
              (corners[3].*field * (1.0f - x) + corners[2].*field * x) * y;
        };
        return vertex_of({mix(&corner::ground), mix(&corner::height), mix(&corner::u), mix(&corner::v)});
      };
      if (mask && share.x < 1.001f && share.y < 1.001f)
        append_ao_quads(runs, geometry_batch_key{pipeline, {albedo, normal}, {}}, map, mask, vertex_at);
      edges.add(vertex_at);
      if (w.ramp()) // each ramp is a plane of its own
        edges.flush();
    }
    // A raised floor hides the floor shadows behind it.
    if (shadow_rec && w.flat()) {
      shadow_receiver rec;
      rec.owner = owner;
      rec.receives = false;
      rec.albedo = albedo;
      rec.uv_min = {u0, entry->uv.min.y};
      rec.uv_max = {u1, entry->uv.max.y};
      rec.quad = true;
      rect bounds;
      for (int i = 0; i < 4; ++i) {
        const vec2 shown{corners[i].ground.x, corners[i].ground.y - corners[i].height};
        bounds.min = i ? vec2{std::min(bounds.min.x, shown.x), std::min(bounds.min.y, shown.y)} : shown;
        bounds.max = i ? vec2{std::max(bounds.max.x, shown.x), std::max(bounds.max.y, shown.y)} : shown;
        rec.quad_clip[i] = {verts[i].x, verts[i].y};
        rec.quad_w[i] = verts[i].w;
      }
      rec.local = bounds;
      shadow_rec->cells.push_back(rec);
      continue;
    }
    // A face-on wall hides the floor shadows behind it and receives its own,
    // as do an isometric view's. Side walls (perspective only) are not shadow
    // receivers.
    if (shadow_rec && (angled || std::abs(a.y - b.y) < 1e-3f)) {
      shadow_receiver rec;
      rec.owner = owner;
      rec.part = tile_shadow_part(w.cell) ^ (static_cast<uint64_t>(w.at.face) << 34) ^
          (static_cast<uint64_t>(static_cast<uint8_t>(w.at.level)) << 40);
      rec.world.tx = (a.x + b.x) * 0.5f;
      rec.world.ty = (a.y + b.y) * 0.5f;
      const float half = (b - a).length() * 0.5f;
      // A wall is no billboard: the floor behind it is erased where it is
      // drawn.
      rec.quad = true;
      for (int i = 0; i < 4; ++i) {
        rec.quad_clip[i] = {verts[i].x, verts[i].y};
        rec.quad_w[i] = verts[i].w;
      }
      if (angled) {
        rec.axis = (b - a) / (2.0f * half);
      }
      rec.local = rect{{-half, -w.top}, {half, -w.bottom}};
      rec.uv_min = {u0, entry->uv.min.y};
      rec.uv_max = {u1, entry->uv.max.y};
      rec.albedo = albedo;
      rec.receives = map.receives_shadows();
      shadow_rec->cells.push_back(rec);
    }
  }
}

// Mirrors lighting.frag.glsl's `gpu_light` struct field-for-field. Packed as
// four 16-byte (4-float) groups throughout so std140 uniform-block layout
// rules can't introduce implicit padding surprises -- verify against the
// actual shader compiler once buildable (see lighting.frag.glsl's note).
struct gpu_light_uniform {
  float pos_x, pos_y, pos_z, _pad0;
  float dir_x, dir_y, _pad1, _pad2; // _pad1 = sin(elevation) (Directional)
  float color_r, color_g, color_b, intensity;
  float range;
  int32_t light_type; // 0 = Point, 1 = Directional, 2 = Ambient
  /// Point spot cone: 1 + cos(half outer angle), 1 + cos(half inner angle).
  /// {0, 0} (also a zeroed struct) is a full circle. The cone's forward
  /// direction is dir_x/dir_y and the inner radius is _pad1.
  float cone_outer, cone_inner;
  /// Occlusion (spec/50_light_occlusion/DESIGN.md 3.4): `occ_row` is the
  /// map row + 1 (0, as in a zeroed struct, means the light is not occluded),
  /// then the strength, the source radius and the reach the row's distances
  /// are normalised by.
  float occ_row, occ_strength, occ_softness, occ_reach;
  /// Directional rows: the frame's origin and the unit travel direction.
  float occ_origin_x, occ_origin_y, occ_travel_x, occ_travel_y;
  /// Directional rows: the lateral extent covered.
  float occ_s_min, occ_s_max, _occ_pad0, _occ_pad1;
};
static_assert(sizeof(gpu_light_uniform) == 112, "keep gpu_light_uniform a whole number of 16-byte std140 groups");

struct gpu_lighting_uniforms {
  float camera_x, camera_y, camera_zoom, camera_perspective;
  float viewport_width, viewport_height;
  float debug_view; ///< 1: output the decoded normals ("Normal Buffer"); 2: lighting only (white albedo); 3: the shadow mask.
  float occlusion_bias; ///< Spec 50: world units a point on a solid's far edge may exceed its exit.
  int32_t light_count;
  int32_t occlusion_samples; ///< Row length of the occlusion map.
  int32_t occlusion_taps;    ///< Soft-edge filter taps (1, 5 or 13).
  int32_t _pad2b;
  float ground_squash; ///< `view_2d::ground_squash()` (spec/61_isometric_view).
  float _ground_pad[3];
  gpu_light_uniform lights[kMaxLights];
  gpu_sight_uniforms sight; ///< Spec 52: the third output.
};

// Populates whichever of gpu_shader_desc::bytecode (SPIR-V, sdl3_gpu_renderer)
// / glsl_desktop_source (sdl3_gl_renderer) each enabled GPU backend needs, so
// this one function serves every backend without render_viewport_deferred()
// itself needing to know which concrete backend is active.
gpu_pipeline_desc geometry_pipeline_desc() {
  gpu_pipeline_desc desc;
  desc.vertex_shader.stage = gpu_shader_desc::shader_stage::vertex;
  desc.fragment_shader.stage = gpu_shader_desc::shader_stage::fragment;
#ifdef GENIE_SDL3_GPU_ENABLED
  desc.vertex_shader.bytecode = geometry_vert_spv();
  desc.fragment_shader.bytecode = geometry_frag_spv();
#endif
#ifdef GENIE_SDL3_GL_ENABLED
  desc.vertex_shader.glsl_desktop_source = std::string(gl_gbuffer_shaders::kGeometryVertSrc);
  desc.fragment_shader.glsl_desktop_source = std::string(gl_gbuffer_shaders::kGeometryFragSrc);
#endif
  desc.fragment_shader.sampler_count = 2; // albedo, normal
  desc.vertex_layout = {
      {gpu_vertex_attr::format::float2, static_cast<uint32_t>(offsetof(geometry_vertex, x))},
      {gpu_vertex_attr::format::float3, static_cast<uint32_t>(offsetof(geometry_vertex, u))},
      {gpu_vertex_attr::format::float4, static_cast<uint32_t>(offsetof(geometry_vertex, r))},
      {gpu_vertex_attr::format::float2, static_cast<uint32_t>(offsetof(geometry_vertex, height))},
      {gpu_vertex_attr::format::float3, static_cast<uint32_t>(offsetof(geometry_vertex, normal_x))}, // + w
  };
  desc.vertex_stride = sizeof(geometry_vertex);
  desc.color_target_count = 3; // albedo, normal, facing (spec/28 3.2, spec/33 3.6)
  // Coverage blend on every target (spec/28 section 3.3): translucent texels
  // and particles blend over what is already drawn, since there is no
  // depth test.
  desc.blend_enabled = true;
  return desc;
}

// ── Sprite shader binding (spec/07_rendering/DESIGN.md's "Sprite shaders"
// section) ───────────────────────────────────────────────────────────────────
//
// Customizes only geometry_pipeline_desc()'s fragment stage/sampler count/
// uniform size, per the mesh's resolved shader_asset (if any) -- the vertex
// shader, vertex layout, and 2-color-target contract above stay fixed and
// shared by every sprite.

/// @brief Seconds since this process's first deferred-mode frame -- the
///        value bound to a `Time`-usage shader parameter. A plain
///        monotonic clock, not scene/simulation time (genie has no single
///        authoritative "scene clock" elsewhere to reuse instead).
float current_time_seconds() {
  if (g_offscreen && g_offscreen->view->fixed_inputs)
    return static_cast<float>(g_offscreen->view->fixed_inputs->time);
  using clock = std::chrono::steady_clock;
  static const clock::time_point start = clock::now();
  return std::chrono::duration<float>(clock::now() - start).count();
}

/// @brief std140 base alignment (bytes) for a 1-4 component scalar/vector:
///        float=4, vec2=8, vec3/vec4=16 (vec3 aligns like vec4 in std140,
///        with 4 bytes of trailing padding).
size_t std140_align(int32_t component_count) {
  switch (std::clamp(component_count, 1, 4)) {
    case 1:
      return 4;
    case 2:
      return 8;
    default:
      return 16;
  }
}

/// @brief std140 storage size (bytes, unpadded) for a 1-4 component
///        scalar/vector.
size_t std140_size(int32_t component_count) {
  return static_cast<size_t>(std::clamp(component_count, 1, 4)) * 4;
}

size_t align_up(size_t offset, size_t alignment) {
  return (offset + alignment - 1) / alignment * alignment;
}

/// @brief Total std140-packed byte size of @p shader's declared `"params"`
///        list -- shared by `surface_geometry_pipeline_desc()` (pipeline
///        creation, needs the size up front) and `pack_geometry_uniforms()`
///        (needs the identical layout when actually writing values), so the
///        two can never drift apart.
size_t geometry_uniform_buffer_size(shader_asset& shader) {
  size_t offset = 0;
  for (size_t i = 0; i < shader.param_count(); ++i) {
    shader_param_desc* desc = shader.param_at(i);
    if (!desc)
      continue;
    int32_t comp = desc->get_as<int32_t>("component_count"_key, 1);
    offset = align_up(offset, std140_align(comp));
    offset += std140_size(comp);
  }
  return align_up(offset, 16); // Whole-block size rounded to a 16-byte group, matching gpu_lighting_uniforms.
}

/// @brief `geometry_pipeline_desc()`, with its fragment stage swapped for
///        @p shader's SPIR-V and GLSL (if non-null). A complete `#version`
///        shader (spec/63_shader_thumbnails section 3.1) has no GLSL: its
///        GL fields keep the built-in values, see `runs_on()`.
///        `nullptr` (no shader assigned/resolved) returns the untouched
///        built-in pipeline -- zero behavior change from before this
///        feature existed.
gpu_pipeline_desc surface_geometry_pipeline_desc(shader_asset* shader) {
  gpu_pipeline_desc desc = geometry_pipeline_desc();
  if (!shader)
    return desc;
#ifdef GENIE_SDL3_GPU_ENABLED
  if (!shader->fragment_spv().empty()) {
    desc.fragment_shader.bytecode = shader->fragment_spv();
    // Older, complete shaders write albedo and normal only.
    if (shader->fragment_glsl().empty())
      desc.written_color_targets = 2;
  }
#endif
#ifdef GENIE_SDL3_GL_ENABLED
  if (std::string glsl = shader->fragment_glsl(); !glsl.empty()) {
    desc.fragment_shader.glsl_desktop_source = std::move(glsl);
    desc.fragment_shader.glsl_uniform_block = std::string(sprite_shader::kUniformBlock);
    std::vector<std::string> textures;
    for (size_t i = 0; i < shader->texture_count(); ++i) {
      shader_texture_desc* texture = shader->texture_at(i);
      textures.push_back(texture ? texture->get_as<std::string>("name"_key, "") : std::string{});
    }
    desc.fragment_shader.glsl_sampler_names = sprite_shader::sampler_names(textures);
  }
#endif
  // 2 fixed (albedo/normal, bindings 0-1) + this shader's own declared
  // additional textures (bindings 2+) -- see build_geometry_textures()/
  // shader_texture_desc's doc comment on why the fixed two are never
  // reordered or omitted.
  desc.fragment_shader.sampler_count = 2 + static_cast<uint32_t>(shader->texture_count());
  desc.fragment_shader.uniform_buffer_size = static_cast<uint32_t>(geometry_uniform_buffer_size(*shader));
  return desc;
}

/// @brief Whether @p shader has a form @p gpu can run.
bool runs_on(const shader_asset& shader, const deferred_capable_renderer& gpu) {
  return gpu.uses_glsl() ? !shader.fragment_glsl().empty() : !shader.fragment_spv().empty();
}

/// @brief Packs @p shader's declared `"params"` list into a std140-layout
///        byte buffer for `draw_gpu()`'s geometry-pass fragment uniform
///        data. `Custom`-usage slots read their current value from @p
///        surface's `"shader_params"`; every other usage is computed fresh
///        from current render state (camera/viewport/@p primary_light,
///        the first `LightComponent` the lighting pass itself collected --
///        `nullptr` if the scene has none). A sprite shader's authoring
///        source is expected to declare its uniform block members in the
///        same order/types as this list -- the same hand-kept-in-sync
///        std140 contract spec/07_rendering/DESIGN.md's "Shaders" section
///        already documents for the existing lighting uniform struct.
std::vector<uint8_t> pack_geometry_uniforms(shader_asset& shader, const dynamic& surface, float camera_x,
    float camera_y, float viewport_w, float viewport_h, const gpu_light_uniform* primary_light) {
  std::vector<uint8_t> buf(geometry_uniform_buffer_size(shader), 0);
  size_t offset = 0;
  for (size_t i = 0; i < shader.param_count(); ++i) {
    shader_param_desc* desc = shader.param_at(i);
    if (!desc)
      continue;
    int32_t comp = std::clamp(desc->get_as<int32_t>("component_count"_key, 1), 1, 4);
    size_t size = std140_size(comp);
    offset = align_up(offset, std140_align(comp));

    std::array<float, 4> value{0.0f, 0.0f, 0.0f, 0.0f};
    auto usage = static_cast<ShaderParamUsage>(desc->get_as<int32_t>("usage"_key, 0));
    switch (usage) {
      case ShaderParamUsage::Time:
        value[0] = current_time_seconds();
        break;
      case ShaderParamUsage::CameraPosition:
        value[0] = camera_x;
        value[1] = camera_y;
        break;
      case ShaderParamUsage::ViewportSize:
        value[0] = viewport_w;
        value[1] = viewport_h;
        break;
      case ShaderParamUsage::PrimaryLightPosition:
        if (primary_light) {
          value[0] = primary_light->pos_x;
          value[1] = primary_light->pos_y;
          value[2] = primary_light->pos_z;
        }
        break;
      case ShaderParamUsage::PrimaryLightColor:
        if (primary_light) {
          value[0] = primary_light->color_r;
          value[1] = primary_light->color_g;
          value[2] = primary_light->color_b;
        }
        break;
      case ShaderParamUsage::PrimaryLightIntensity:
        if (primary_light)
          value[0] = primary_light->intensity;
        break;
      case ShaderParamUsage::Custom:
      default: {
        std::string slot_name = desc->get_as<std::string>("name"_key, "");
        if (auto* params_obj = surface.findField<dynamic_ptr>("shader_params"_key); params_obj && *params_obj) {
          if (auto* pf = (*params_obj)->findField<std::vector<float>>(key_t{slot_name})) {
            for (int32_t c = 0; c < comp && static_cast<size_t>(c) < pf->size(); ++c)
              value[static_cast<size_t>(c)] = (*pf)[static_cast<size_t>(c)];
          }
        }
        break;
      }
    }
    std::memcpy(buf.data() + offset, value.data(), size);
    offset += size;
  }
  return buf;
}

/// @brief Builds the ordered `textures` vector `draw_gpu()`'s geometry-pass
///        call needs: @p albedo_tex/@p normal_tex first (bindings 0-1,
///        identical to the no-shader path, always -- see
///        `shader_texture_desc`'s doc comment on why this order is never
///        reshuffled), then one entry per @p shader's declared
///        `"textures"` list (bindings 2+), resolved from @p surface's
///        `"shader_textures"` (texture paths, loaded through @p am) and
///        falling back to
///        @p white_tex when unset or not loaded yet.
std::vector<ImTextureID> build_geometry_textures(wish::imgui_renderer& r, shader_asset& shader,
    const dynamic& surface, asset_manager& am, const wish::context& s, ImTextureID albedo_tex,
    ImTextureID normal_tex, ImTextureID white_tex) {
  std::vector<ImTextureID> textures{albedo_tex, normal_tex};
  textures.reserve(2 + shader.texture_count());
  for (size_t i = 0; i < shader.texture_count(); ++i) {
    shader_texture_desc* desc = shader.texture_at(i);
    std::string slot_name = desc ? desc->get_as<std::string>("name"_key, "") : "";

    ImTextureID tex{};
    if (auto* textures_obj = surface.findField<dynamic_ptr>("shader_textures"_key); textures_obj && *textures_obj) {
      if (auto* path = (*textures_obj)->findField<std::string>(key_t{slot_name}); path && !path->empty()) {
        try {
          if (auto loaded = std::dynamic_pointer_cast<texture_asset>(am.load(*path, "TextureAsset"_key)))
            tex = resolve_texture(r, *loaded, s);
        } catch (const std::runtime_error&) {
          // A path outside the sandbox binds white, like an unset slot.
        }
      }
    }
    if (!tex)
      tex = white_tex;
    textures.push_back(tex);
  }
  return textures;
}

gpu_pipeline_desc lighting_pipeline_desc(gpu_target_format format = gpu_target_format::RGBA8, int targets = 1) {
  gpu_pipeline_desc desc;
  desc.target_format = format;
  desc.vertex_shader.stage = gpu_shader_desc::shader_stage::vertex;
  desc.fragment_shader.stage = gpu_shader_desc::shader_stage::fragment;
#ifdef GENIE_SDL3_GPU_ENABLED
  desc.vertex_shader.bytecode = lighting_vert_spv();
  desc.fragment_shader.bytecode = lighting_frag_spv();
#endif
#ifdef GENIE_SDL3_GL_ENABLED
  desc.vertex_shader.glsl_desktop_source = std::string(gl_gbuffer_shaders::kLightingVertSrc);
  desc.fragment_shader.glsl_desktop_source = std::string(gl_gbuffer_shaders::kLightingFragSrc);
#endif
  desc.fragment_shader.sampler_count = 6; // albedo, normal, shadow mask, facing, occlusion map, ground window
  desc.fragment_shader.uniform_buffer_size = sizeof(gpu_lighting_uniforms);
  desc.vertex_layout = {
      {gpu_vertex_attr::format::float2, static_cast<uint32_t>(offsetof(fullscreen_vertex, x))},
      {gpu_vertex_attr::format::float2, static_cast<uint32_t>(offsetof(fullscreen_vertex, u))},
  };
  desc.vertex_stride = sizeof(fullscreen_vertex);
  desc.color_target_count = targets; // 2: + the illumination-only `light` output
  return desc;
}

/// @brief The post-processing aux pass (aux_pass.vert/frag.glsl): two blended
///        targets, motion/depth and mask (spec/34 DESIGN 3.5).
gpu_pipeline_desc aux_pipeline_desc() {
  gpu_pipeline_desc desc;
  desc.vertex_shader.stage = gpu_shader_desc::shader_stage::vertex;
  desc.fragment_shader.stage = gpu_shader_desc::shader_stage::fragment;
#ifdef GENIE_SDL3_GPU_ENABLED
  desc.vertex_shader.bytecode = aux_vert_spv();
  desc.fragment_shader.bytecode = aux_frag_spv();
#endif
#ifdef GENIE_SDL3_GL_ENABLED
  desc.vertex_shader.glsl_desktop_source = std::string(post_builtin_shaders::kAuxVertSrc);
  desc.fragment_shader.glsl_desktop_source = std::string(post_builtin_shaders::kAuxFragSrc);
#endif
  desc.fragment_shader.sampler_count = 1;
  desc.fragment_shader.glsl_sampler_names = {"albedo_tex"};
  desc.vertex_layout = {
      {gpu_vertex_attr::format::float2, static_cast<uint32_t>(offsetof(aux_vertex, x))},
      {gpu_vertex_attr::format::float3, static_cast<uint32_t>(offsetof(aux_vertex, u))},
      {gpu_vertex_attr::format::float3, static_cast<uint32_t>(offsetof(aux_vertex, vx))},
      {gpu_vertex_attr::format::float4, static_cast<uint32_t>(offsetof(aux_vertex, mr))},
  };
  desc.vertex_stride = sizeof(aux_vertex);
  desc.color_target_count = 2;
  desc.blend_enabled = true;
  return desc;
}

#endif // GENIE_SDL3_GPU_ENABLED || GENIE_SDL3_GL_ENABLED

/// @brief Runs `sync_changed_image_pivots()` (localized images, spec/44_game_ui
///        section 7.7, and pivots) on every loaded scene -- every frame,
///        in edit and play mode, after simulation and before any Viewport
///        culls (spec/27_sprite_sorting/DESIGN.md section 6.5).
void sync_scene_image_pivots(const context& gs) {
  if (!gs.scene_manager || !gs.asset_manager)
    return;
  size_t synced = 0;
  gs.scene_manager->for_each_scene([&](key_t, scene& sc) {
    synced += sync_changed_image_pivots(sc, *gs.asset_manager, gs.localization_manager.get());
  });
  perf::count(perf::counter_id::sprites_synced, static_cast<double>(synced));
}

} // namespace

namespace {

/// The counters owned by the managers rather than by drawing.
void publish_session_counters(const context& gs, scene* active) {
  perf::monitor& m = perf::monitor::instance();
  if (!m.enabled() || !m.in_frame())
    return;
  using perf::counter_id;
  if (gs.asset_manager)
    m.set(counter_id::assets_loading, static_cast<double>(gs.asset_manager->loading_count()));
  if (gs.coroutine_manager)
    m.set(counter_id::coroutines, static_cast<double>(gs.coroutine_manager->running_count()));
  if (gs.script_manager && gs.script_manager->runtime())
    m.set(counter_id::script_instances, static_cast<double>(gs.script_manager->runtime()->instance_count()));
  if (gs.audio_manager)
    m.set(counter_id::sounds_playing, static_cast<double>(gs.audio_manager->debug_live_source_count()));
  if (gs.video_manager)
    m.set(counter_id::videos_playing, static_cast<double>(gs.video_manager->debug_live_track_count()));
  if (gs.particle_manager)
    m.set(counter_id::particles_live, static_cast<double>(gs.particle_manager->live_particle_total()));
  if (gs.network_manager && gs.network_manager->active()) {
    m.set(counter_id::net_corrections_per_s, gs.network_manager->corrections_per_s());
    m.set(counter_id::net_input_buffer, static_cast<double>(gs.network_manager->buffered_commands()));
  }
  if (active && gs.physics_manager) {
    m.set(counter_id::physics_bodies, static_cast<double>(gs.physics_manager->debug_live_body_count(*active)));
    m.set(counter_id::physics_triggers, static_cast<double>(gs.physics_manager->debug_live_trigger_count(*active)));
    m.set(counter_id::physics_contacts, static_cast<double>(gs.physics_manager->live_contact_count(*active)));
    m.set(counter_id::physics_substeps, gs.physics_manager->last_step_count(*active));
  }
  if (gs.nav_manager)
    m.set(counter_id::nav_tasks_pending, static_cast<double>(gs.nav_manager->debug_pending_paths()));
  if (active) {
    double emitters = 0;
    active->for_each_component<particle_emitter_component>(
        "ParticleEmitterComponent"_key, [&](layer&, object&, particle_emitter_component&) { ++emitters; });
    m.set(counter_id::emitters, emitters);
  }
  m.set(counter_id::process_memory_bytes, static_cast<double>(perf::process_memory_bytes()));
}

} // namespace

void update_session(wish::imgui_renderer& r, const wish::context& s) {
  const auto& gs = static_cast<const context&>(s);
  auto& mgs = const_cast<context&>(gs); // only the atomics below are written

  // Editor play mode (spec/21_editor_ux/DESIGN.md section 11): while
  // paused or stopped nothing below advances except audio; Step runs one
  // ~1/60 s frame. A state change restarts the managers' frame clocks so
  // the time spent paused is never simulated in one jump.
  constexpr float kStepSeconds = 1.0f / 60.0f;
  float preroll = -1.0f; // < 0: no clock reset this frame
#ifndef GENIE_PLAYER_ONLY
  // Hierarchy clicks select on release, unless they became a drag.
  if (gs.editor_manager && ImGui::GetCurrentContext())
    gs.editor_manager->update_pointer(
        ImGui::IsMouseDown(ImGuiMouseButton_Left), ImGui::GetDragDropPayload() != nullptr);
  // Editing: whatever play mode switched to, the edited scene is the active
  // one again.
  if (gs.simulation_now() == context::simulation_state::stopped && gs.scene_manager && gs.editor_manager &&
      gs.editor_manager->ui_attached()) {
    if (gs.scene_loader)
      gs.scene_loader->cancel_all(); // Stop also abandons what play started
    if (gs.save_manager) {
      gs.save_manager->cancel_all();
      gs.save_manager->flush_writes(); // short; never leave a half-written slot
    }
    const key_t edited = gs.editor_manager->active_scene();
    if (edited.id != 0U && gs.scene_manager->find(edited) && gs.scene_manager->active() != edited)
      gs.scene_manager->set_active(edited);
  }
#endif // GENIE_PLAYER_ONLY
  // Asynchronous loads, in every simulation state: a finished one may ask
  // for a switch, applied just below (spec/35_async_loading section 5).
  if (gs.scene_loader) {
    const float budget = genie::config::get_as<float>("loading.budget_ms", 4.0f);
    GENIE_PERF_SCOPE(loading);
    if (gs.scene_loader->pump(dynamic_cast<deferred_capable_renderer*>(&r), budget))
      gs.dirty.store(std::max(gs.dirty.load(std::memory_order_relaxed), 2), std::memory_order_release);
  }
  // Saves capture and loads start here, at the frame boundary; restores
  // commit in the loader's pump above (spec/43_persistence section 4.1).
  if (gs.save_manager) {
    GENIE_PERF_SCOPE(loading);
    if (gs.save_manager->pump(gs.simulation_now() == context::simulation_state::running))
      gs.dirty.store(std::max(gs.dirty.load(std::memory_order_relaxed), 2), std::memory_order_release);
  }
  // String tables in a package mounted after startup (spec/44_game_ui
  // section 7.3).
  if (gs.localization_manager)
    gs.localization_manager->poll();
  // Settings changed since the last frame reach the engine here, on the
  // frame thread (spec/44_game_ui section 8.2).
  if (gs.settings_store)
    gs.settings_store->apply_pending();
  // Only the active scene is simulated (spec/35_async_loading section 4).
  const scene_ptr previous = gs.ticked_scene.lock();
  const bool had_scene = gs.has_ticked_scene;
  const scene_ptr active = mgs.begin_scene_frame();
  // A scene change, Play and Stop start the performance history over
  // (spec/38_performance_panel section 6).
  const bool stopped_now = gs.simulation_now() == context::simulation_state::stopped;
  if ((had_scene && previous != active) || (mgs.perf_was_stopped && *mgs.perf_was_stopped != stopped_now))
    perf::monitor::instance().clear();
#ifndef GENIE_PLAYER_ONLY
  // Play starts and Stop discards a fresh global tree, so a play session
  // never leaks game progress into the next or into the edited project
  // (spec/43_persistence section 8).
  if (gs.save_manager && gs.editor_manager && gs.editor_manager->ui_attached() && mgs.perf_was_stopped &&
      *mgs.perf_was_stopped != stopped_now)
    gs.save_manager->reset_globals_now();
  // Likewise what was seen (spec/52_visibility).
  if (gs.vision_manager && mgs.perf_was_stopped && *mgs.perf_was_stopped != stopped_now)
    gs.vision_manager->reset();
#endif // GENIE_PLAYER_ONLY
  mgs.perf_was_stopped = stopped_now;
  if (mgs.simulation_clock_reset.exchange(false, std::memory_order_acq_rel))
    preroll = 0.0f;
  bool simulate = gs.simulation_now() == context::simulation_state::running;
  // A running simulation (play mode, the GameShell) must redraw continuously,
  // not only on input: keep the session dirty so the render loop schedules
  // the next frame (at the server's max fps, config "render.fps"). 2, not 1:
  // the render loop decrements the counter right after this runs, so 1 would
  // reach 0 and no further frame would be scheduled.
  if (simulate)
    gs.dirty.store(std::max(gs.dirty.load(std::memory_order_relaxed), 2), std::memory_order_release);
  if (!simulate && mgs.pending_steps.load(std::memory_order_acquire) > 0) {
    mgs.pending_steps.fetch_sub(1, std::memory_order_acq_rel);
    simulate = true;
    preroll = kStepSeconds;
  }
  perf::monitor::instance().set_running(simulate);
  // Restart the frame clocks of the managers that tick after scripts (and,
  // with include_scripts, the script manager's): their next dt is preroll.
  auto reset_clocks = [&](float seconds, bool include_scripts) {
    if (gs.physics_manager)
      gs.physics_manager->reset_clock(seconds);
    if (gs.animation_manager)
      gs.animation_manager->reset_clock(seconds);
    if (gs.property_animation_manager)
      gs.property_animation_manager->reset_clock(seconds);
    if (gs.particle_manager)
      gs.particle_manager->reset_clock(seconds);
    if (gs.coroutine_manager)
      gs.coroutine_manager->reset_clock(seconds);
    if (gs.vision_manager)
      gs.vision_manager->reset_clock(seconds);
    if (gs.network_manager)
      gs.network_manager->reset_sim_clock(seconds);
    if (gs.script_manager && include_scripts)
      gs.script_manager->reset_clock(seconds);
    if (mgs.extensions)
      mgs.extensions->reset_clock(seconds);
  };
#if GENIE_ENABLE_SCRIPT_DEBUGGER
  // Time spent paused in the script debugger is not simulated
  // (spec/58_script_debugger/DESIGN.md section 4.2): a pause during the last
  // frame's late tick or coroutines restarts every clock with a zero step.
  if (preroll < 0.0f && gs.script_manager && gs.script_manager->take_debugger_pause())
    preroll = 0.0f;
#endif
  if (preroll >= 0.0f)
    reset_clocks(preroll, /*include_scripts=*/true);
  if (!simulate) {
    // Predicted simulations do not catch up on time spent paused.
    if (gs.network_manager)
      gs.network_manager->reset_sim_clock();
    // Stop ends the extensions' scene; Pause does not (spec/41 section 5.1).
    if (mgs.extensions && gs.simulation_now() == context::simulation_state::stopped)
      mgs.extensions->stop_scene(mgs);
    // A network session exists only while the simulation runs
    // (spec/39_networking/DESIGN.md section 10.5).
    if (gs.network_manager && gs.simulation_now() == context::simulation_state::stopped &&
        gs.network_manager->active())
      gs.network_manager->disconnect("play mode stopped");
    // Edit mode (spec/23_scripting/DESIGN.md section 8.1): scripts only run
    // in play mode; returning to edit mode destroys their instances
    // (on_disable/on_destroy), as Unity does on exiting play mode.
    if (gs.script_manager && gs.simulation_now() == context::simulation_state::stopped)
      gs.script_manager->clear();
#ifndef GENIE_PLAYER_ONLY
    // Leaving play mode forgets playback; the scene snapshot restores values.
    if (gs.animation_session)
      gs.animation_session->refresh(const_cast<context&>(gs));
#endif // GENIE_PLAYER_ONLY
    if (gs.property_animation_manager && gs.simulation_now() == context::simulation_state::stopped)
      gs.property_animation_manager->release_scene_state();
    // Edit mode draws everything: tracked objects are not evaluated.
    if (active && gs.vision_manager && gs.simulation_now() == context::simulation_state::stopped)
      gs.vision_manager->reset_targets(*active);
    if (active && gs.audio_manager) {
      GENIE_PERF_SCOPE(audio);
      gs.audio_manager->tick(*active);
    }
    // Animated spritees only draw once the animation manager has picked a frame:
    // a zero-time step shows each one's current frame without advancing it.
    if (active && gs.animation_manager) {
      GENIE_PERF_SCOPE(sprite_animation);
      gs.animation_manager->debug_step(*active, 0.0f);
    }
    sync_scene_image_pivots(gs);
#ifndef GENIE_PLAYER_ONLY
    if (gs.thumbnails) {
      GENIE_PERF_SCOPE(thumbnails);
      gs.thumbnails->pump(r, mgs); // the editor is in edit mode while browsing assets
    }
    if (gs.asset_preview)
      gs.asset_preview->collect(r);
    if (gs.media_preview)
      gs.media_preview->collect(r, mgs);
#endif // GENIE_PLAYER_ONLY
    publish_session_counters(gs, active.get());
    return;
  }

  // Input (spec/12_input/DESIGN.md): session-global (no scene&), ticked before
  // physics so a script reacting to input this frame (e.g.
  // set_linear_velocity() from an "on_player_jump" handler) still lands
  // before physics steps this same frame. Ticked exactly once per frame
  // here, unlike every scene-scoped manager below -- there is only ever one
  // input_manager per session, not one per scene.
  if (gs.input_manager) {
    GENIE_PERF_SCOPE(input);
    gs.input_manager->tick();
  }

  // Network receive (spec/39_networking/DESIGN.md section 13.1): after
  // input, before scripts, so scripts see this frame's remote state.
  if (gs.network_manager && gs.network_manager->active()) {
    GENIE_PERF_SCOPE(network);
    gs.network_manager->receive();
    gs.network_manager->update_display();
  }
  // Predicted simulations (spec/46_network_prediction) run here at a fixed
  // rate, offline too.
  if (gs.network_manager) {
    GENIE_PERF_SCOPE(network);
    gs.network_manager->simulate();
  }

  // Extensions (spec/41_project_extensions): after input and network receive,
  // before scripts and physics, so what they set is simulated this frame.
  if (mgs.extensions)
    mgs.extensions->tick(mgs, active);

  // Coroutines (spec/15_coroutines/DESIGN.md): ticked after input so a
  // coroutine reacting to this frame's resolved input
  // (input_manager::action_pressed()) sees current state, and before physics so
  // anything a coroutine sets this frame (e.g. a position via
  // pose_component::set_position()) is already in place for this same frame's
  // physics step -- same rationale as input_manager's own placement.
  // Scripts (spec/23_scripting/DESIGN.md section 8.2): after input so
  // on_tick sees this frame's actions, before coroutines (which also resume
  // script generators) and physics so whatever a script sets is simulated
  // this frame.
  if (gs.script_manager) {
    GENIE_PERF_SCOPE(scripts);
    gs.script_manager->tick();
#if GENIE_ENABLE_SCRIPT_DEBUGGER
    // Paused at a breakpoint inside on_tick: the managers below simulate a
    // normal step, not the paused time (spec/58_script_debugger 4.2).
    if (gs.script_manager->take_debugger_pause())
      reset_clocks(gs.script_manager->last_unscaled_dt(), /*include_scripts=*/false);
#endif
  }

  if (gs.coroutine_manager) {
    GENIE_PERF_SCOPE(coroutines);
    gs.coroutine_manager->tick();
  }

  // UI bindings (spec/44_game_ui section 8.2): after scripts, so a value a
  // script set this frame shows this frame.
  if (gs.ui_manager && active)
    gs.ui_manager->update_bindings(*active, ImGui::GetCurrentContext() ? ImGui::GetIO().DeltaTime : 0.0f);

  if (!gs.scene_manager)
    return;

  auto* video_gpu = dynamic_cast<deferred_capable_renderer*>(&r);

  // The active scene is ticked exactly once per frame here, regardless of
  // how many (if any) Viewport widgets currently display it -- render_viewport()
  // /render_viewport_deferred() (below) only draw
  // whatever state the scene is already in; they never advance simulation
  // themselves. A scene with zero Viewports is still simulated (unlike the
  // old per-Viewport-tick design), consistent with an ordinary game loop
  // decoupling simulation from rendering.
  if (active) {
    scene& sc = *active;
    // Property animation (spec/37_animation_system section 6): after scripts
    // and coroutines so a play() this frame shows this frame, before the
    // sprite animation (which it may switch), particles and physics.
    if (gs.property_animation_manager) {
      GENIE_PERF_SCOPE(property_animation);
      gs.property_animation_manager->tick(sc);
    }

    // Animation (spec/14_animation/DESIGN.md's "`animation_manager`" section):
    // ticked before physics/audio below -- an animated sprite's current
    // frame must already be current by the time render_viewport_deferred()
    // draws it later this frame.
    if (gs.animation_manager) {
      GENIE_PERF_SCOPE(sprite_animation);
      gs.animation_manager->tick(sc);
    }

    // Particles (spec/19_particles/DESIGN.md): same reasoning as animation
    // above.
    if (gs.particle_manager) {
      GENIE_PERF_SCOPE(particles);
      gs.particle_manager->tick(sc);
    }

    // Video (spec/16_video/DESIGN.md's "`video_asset` + `video_component`"
    // section): same reasoning as animation above. video only produces a
    // texture on a deferred_capable_renderer backend (sdl3_gpu/sdl3_gl) --
    // see resolve_video_image()'s doc comment -- so a null video_gpu here just
    // means take_orphaned_gpu_textures() below has nothing to hand off to;
    // tick() itself still runs regardless.
    if (gs.video_manager) {
      GENIE_PERF_SCOPE(video);
      gs.video_manager->tick(sc);
      if (video_gpu) {
        for (void* handle : gs.video_manager->take_orphaned_gpu_textures())
          video_gpu->destroy_dynamic_texture(handle);
      }
    }

    // Physics (spec/11_physics/DESIGN.md's "`physics_manager`" section):
    // stepped before audio so a body that moved this frame is already at its
    // post-step position by the time audio reads world_transform() for
    // spatialization.
    if (gs.physics_manager) {
      GENIE_PERF_SCOPE(physics);
      gs.physics_manager->tick(sc);
    }

    // Nav mesh dynamic obstacles (spec/17_navigation/DESIGN.md): ticked right
    // after physics so a physics-driven door/enemy has already moved this frame
    // before nav_manager evaluates which cells it currently blocks. Only syncs
    // the dynamic-obstacle overlay onto whatever grid bake() last produced --
    // never bakes/rebakes on its own.
    if (gs.nav_manager) {
      GENIE_PERF_SCOPE(navigation);
      gs.nav_manager->tick(sc);
    }

    // Audio (spec/10_audio/DESIGN.md's "`audio_manager`" section).
    if (gs.audio_manager) {
      GENIE_PERF_SCOPE(audio);
      gs.audio_manager->tick(sc);
    }

    // Sight (spec/52_visibility/DESIGN.md section 3.2): after everything that
    // moves objects, so late scripts read this frame's state.
    if (gs.vision_manager)
      gs.vision_manager->tick(sc);
  }

  // Scripts' late phase: on_late_tick, genie.send messages, script-published
  // channels, deferred destroy/load (spec/23_scripting/DESIGN.md section 8.2).
  if (gs.script_manager) {
    GENIE_PERF_SCOPE(scripts);
    gs.script_manager->late_tick();
  }

  // Network send: last, so everything this frame changed goes out now
  // (spec/39_networking/DESIGN.md section 13.1).
  if (gs.network_manager && gs.network_manager->active()) {
    GENIE_PERF_SCOPE(network);
    gs.network_manager->send();
  }

  sync_scene_image_pivots(gs);

#ifndef GENIE_PLAYER_ONLY
  // Asset-panel thumbnails: one offscreen render step per frame, after every
  // manager has ticked (spec/13_asset_toolchains/DESIGN.md "Thumbnails").
  if (gs.thumbnails) {
    GENIE_PERF_SCOPE(thumbnails);
    gs.thumbnails->pump(r, mgs);
  }
  if (gs.asset_preview)
    gs.asset_preview->collect(r);
  if (gs.media_preview)
    gs.media_preview->collect(r, mgs);
#endif // GENIE_PLAYER_ONLY
  publish_session_counters(gs, active.get());
}

/// @brief The Viewport's `"reference_size"` (the screen a game view stands
///        for, set by the player and the editor's Game panel), or zero.
static vec2 reference_size(const wish::ui_element& node) {
  // Only those two set it, so it is usually not there at all.
  return read_vec2_or(node.findField("reference_size"_key), {});
}

std::pair<int32_t, int32_t> resolve_viewport_size(const wish::ui_element& node) {
  int32_t width = node.get_as<int32_t>("width"_key, 0);
  int32_t height = node.get_as<int32_t>("height"_key, 0);
  if (width < 0 || height < 0) {
    // Fill mode (spec/06_viewport/DESIGN.md "Fields"): a negative axis takes
    // whatever content region is left in the enclosing window, so a docked
    // Scene panel's viewport follows the panel's size.
    ImVec2 avail = ImGui::GetContentRegionAvail();
    if (node.get_as<bool>("edge_to_edge"_key, false)) {
      // The player's view ignores the window's padding (the theme's 8 px
      // would leave a black frame around the game); only the border stays.
      const float border = ImGui::GetStyle().WindowBorderSize;
      ImGui::SetCursorPos(ImVec2(border, border));
      avail = ImVec2(ImGui::GetWindowWidth() - 2.0f * border, ImGui::GetWindowHeight() - 2.0f * border);
    }
    // "reference_size" keeps the view at the game's ratio: the rest is black,
    // so the camera never shows more than it frames.
    if (const vec2 ref = reference_size(node); width < 0 && height < 0 && ref.x > 0.0f && ref.y > 0.0f) {
      const ImVec2 min = ImGui::GetCursorScreenPos();
      ImGui::GetWindowDrawList()->AddRectFilled(
          min, ImVec2(min.x + avail.x, min.y + avail.y), IM_COL32(0, 0, 0, 255));
      const rect view = fit_aspect({avail.x, avail.y}, ref.x / ref.y);
      avail = ImVec2(view.max.x - view.min.x, view.max.y - view.min.y);
      // With no room nothing is drawn, and ImGui asserts on a cursor moved
      // without an item after it (a panel's first frames).
      if (avail.x >= 1.0f && avail.y >= 1.0f)
        ImGui::SetCursorScreenPos(ImVec2(min.x + view.min.x, min.y + view.min.y));
    }
    if (width < 0)
      width = std::max(0, static_cast<int32_t>(avail.x));
    if (height < 0)
      height = std::max(0, static_cast<int32_t>(avail.y));
  }
  // Published for server-side consumers that need the on-screen size (e.g.
  // the editor's Frame Selected), the same render-thread write-back wish's
  // own widgets use for user-driven state (render_tree_node()'s "open").
  auto& mut = const_cast<wish::ui_element&>(node);
  if (mut.get_as<int32_t>("__view_width"_key, -1) != width)
    mut["__view_width"_key] = width;
  if (mut.get_as<int32_t>("__view_height"_key, -1) != height)
    mut["__view_height"_key] = height;
  return {width, height};
}

bool render_scene_offscreen(wish::imgui_renderer& r, const wish::context& s, const std::string& scene_name, int size,
    const offscreen_view& view, std::vector<uint8_t>& rgba) {
  return render_scene_offscreen(r, s, scene_name, size, size, view, rgba);
}

bool render_scene_offscreen(wish::imgui_renderer& r, const wish::context& s, const std::string& scene_name, int width,
    int height, const offscreen_view& view, std::vector<uint8_t>& rgba) {
  rgba.clear();
  const auto& gs = static_cast<const context&>(s);
  if (width <= 0 || height <= 0 || !gs.scene_manager || !gs.scene_manager->find(key_t{scene_name}) ||
      !dynamic_cast<deferred_capable_renderer*>(&r))
    return false; // checked up front: the render path's own early-outs draw ImGui placeholders

  // A transient Viewport node carries the camera/size parameters the shared
  // render path reads; it is never added to any UI tree.
  wish::ui_element_ptr node = wish::ui_element_ptr::create("wish"_key, "Viewport"_key);
  (*node)["scene"_key] = scene_name;
  (*node)["width"_key] = static_cast<int32_t>(width);
  (*node)["height"_key] = static_cast<int32_t>(height);
  (*node)["game_view"_key] = view.use_scene_camera;
  (*node)["camera_position"_key] = std::vector<float>{view.center_x, view.side ? view.depth_row : view.center_y};
  if (view.side)
    (*node)["camera_height"_key] = -view.center_y;
  (*node)["camera_zoom"_key] = view.zoom;

  offscreen_capture capture{&rgba, false, view.side, view.skip_screen_space, view.heading, &view};
  if (view.report)
    *view.report = {};
  g_offscreen = &capture;
  try {
    render_viewport_deferred(r, *node, s);
  } catch (...) {
    g_offscreen = nullptr;
    throw;
  }
  g_offscreen = nullptr;
  if (!capture.done)
    rgba.clear();
  return capture.done;
}

ImTextureID atlas_albedo_page_texture(wish::imgui_renderer& r, atlas_asset& atlas,
    const std::string& atlas_relative_path, int32_t page_index, const wish::context& s) {
  return resolve_atlas_page_texture(r, atlas, atlas_relative_path, atlas_channel::Albedo, page_index, s);
}

#ifndef GENIE_PLAYER_ONLY
void render_tile_stamp_picker(wish::imgui_renderer& r, const wish::ui_element& node, const wish::context& s) {
  draw_stamp_picker(r, node, s);
}
#endif // GENIE_PLAYER_ONLY

void render_viewport(wish::imgui_renderer& r, const wish::ui_element& node, const wish::context& s) {
  // One pipeline (spec/28_unified_deferred_rendering/DESIGN.md): a legacy
  // "render_mode" field on the node is ignored.
  render_viewport_deferred(r, node, s);
}

#if defined(GENIE_SDL3_GPU_ENABLED) || defined(GENIE_SDL3_GL_ENABLED)

namespace {

/// @brief Plans @p cam's post-processing chain (spec/34_post_processing
///        DESIGN section 4 step 1): each slot's effect is requested from
///        @p am (asynchronously; unloaded effects are skipped this frame).
post::post_plan plan_camera_post(camera_component& cam, asset_manager& am, deferred_capable_renderer& gpu,
    int scene_w, int scene_h, int view_w, int view_h, bool internal_resolution, bool force_resolve,
    int32_t solo_slot = -1) {
  std::vector<post::resolved_slot> slots;
  int32_t count = cam.effect_count();
  if (solo_slot >= 0) // the editor's "solo up to here" debug view
    count = std::min(count, solo_slot + 1);
  slots.reserve(static_cast<size_t>(count));
  for (int32_t i = 0; i < count; ++i) {
    post::resolved_slot slot;
    slot.state = cam.effect_state(i, nullptr);
    if (slot.state.enabled && !slot.state.effect.empty()) {
      asset_ptr a = am.load(slot.state.effect, "PostEffectAsset"_key);
      if (auto* fx = dynamic_cast<post_effect_asset*>(a.get()))
        slot.definition = fx->resolved_definition(am);
      if (slot.definition)
        slot.state = cam.effect_state(i, slot.definition.get());
    }
    slots.push_back(std::move(slot));
  }
  post::plan_settings settings;
  settings.scene_width = scene_w;
  settings.scene_height = scene_h;
  settings.viewport_width = view_w;
  settings.viewport_height = view_h;
  settings.hdr_requested = cam.hdr();
  settings.hdr_supported = gpu.supports_target_format(gpu_target_format::RGBA16F);
  settings.internal_resolution = internal_resolution;
  settings.force_resolve = force_resolve;
  settings.tone = cam.tone_mapper();
  post::post_plan plan = post::plan_post_chain(slots, settings);
  // Each distinct warning once (a slot waiting for its asset is normal for a
  // few frames, so only warnings about loaded effects are logged).
  static std::set<std::string> logged;
  for (const std::string& warning : plan.warnings) {
    if (warning.find("not loaded") == std::string::npos && logged.insert(warning).second)
      log_warning(kLogRendering, "post-processing: " + warning);
  }
  if (plan.hdr_fallback && logged.insert("hdr-fallback").second)
    log_warning(kLogRendering, "post-processing: RGBA16F targets unsupported; HDR falls back to RGBA8");
  return plan;
}

} // namespace

/// @brief The layer-space bounds of a mesh or text cell of @p obj (masked
///        UI culling); `std::nullopt` for other cells.
static std::optional<rect> ui_cell_bounds(object& obj, const mesh_cell_ref& cell) {
  rect local;
  if (cell.cell_index == kTextCell) {
    auto* text = dynamic_cast<text_component*>(obj.find_component("TextComponent"_key));
    if (!text)
      return std::nullopt;
    local = text->local_rect();
  } else if (cell.cell_index < kTilemapWallCell) {
    auto* mesh = dynamic_cast<sprite_component*>(obj.find_component("SpriteComponent"_key));
    if (!mesh)
      return std::nullopt;
    local = mesh->local_cell_rect(cell.cell_index);
  } else {
    return std::nullopt;
  }
  const transform2d world = obj.draw_transform();
  const vec2 corners[4] = {world.apply(local.min), world.apply({local.max.x, local.min.y}), world.apply(local.max),
      world.apply({local.min.x, local.max.y})};
  rect out{corners[0], corners[0]};
  for (const vec2& c : corners) {
    out.min = {std::min(out.min.x, c.x), std::min(out.min.y, c.y)};
    out.max = {std::max(out.max.x, c.x), std::max(out.max.y, c.y)};
  }
  return out;
}

/// @brief @p world_box (layer space) as a clip-space box under @p view.
static rect clip_space_box(const view_2d& view, const rect& world_box) {
  const vec2 a = view.to_clip(world_box.min);
  rect out{a, a};
  // All four corners: an isometric view turns the box into a diamond.
  for (const vec2 corner : {vec2{world_box.max.x, world_box.min.y}, world_box.max, vec2{world_box.min.x, world_box.max.y}}) {
    const vec2 p = view.to_clip(corner);
    out.min = {std::min(out.min.x, p.x), std::min(out.min.y, p.y)};
    out.max = {std::max(out.max.x, p.x), std::max(out.max.y, p.y)};
  }
  return out;
}

void render_viewport_deferred(wish::imgui_renderer& r, const wish::ui_element& node, const wish::context& s) {
  auto [width, height] = resolve_viewport_size(node);

  auto reserve = [&] {
    if (width > 0 && height > 0)
      ImGui::Dummy(ImVec2(float(width), float(height)));
  };

  auto scene_name = node.get_as<std::string>("scene"_key, "");
  const auto& gs = static_cast<const context&>(s);

  if (width <= 0 || height <= 0 || scene_name.empty() || !gs.scene_manager) {
    reserve();
    return;
  }

  // "*" is whatever scene is active (spec/35_async_loading section 4).
  const key_t scene_key = scene_name == "*" ? gs.scene_manager->active() : key_t{scene_name};
  scene_ptr sc = gs.scene_manager->find(scene_key);
  if (!sc) {
    reserve();
    return;
  }

  auto* gpu = dynamic_cast<deferred_capable_renderer*>(&r);
  if (!gpu) {
    reserve();
    return;
  }

  vec2 camera_pos = as_vector<vec2>(node["camera_position"_key]);
  float camera_x = camera_pos.x;
  float camera_y = camera_pos.y;
  float camera_zoom = node.get_as<float>("camera_zoom"_key, 1.0f);
  if (camera_zoom <= 0.0f)
    camera_zoom = 1.0f;

  const bool game_view = node.get_as<bool>("game_view"_key, false);
#ifdef GENIE_PLAYER_ONLY
  constexpr int32_t scene_view = 0;
#else
  // Which of the editor's Scene views this is; the Game view and offscreen
  // renders use the first one's debug view.
  const int32_t scene_view =
      game_view || g_offscreen ? 0 : std::clamp(node.get_as<int32_t>("view"_key, 0), 0, kMaxSceneViews - 1);
#endif
  game_camera game_cam;
  // Render size: the Viewport's, or the active camera's internal resolution
  // (spec/34_post_processing/DESIGN.md section 3.7).
  int rw = width;
  int rh = height;
  post::post_plan post_plan;
#ifdef GENIE_PLAYER_ONLY
  constexpr int32_t solo_slot = -1;
#else
  // A debug aid for the views on screen, not for thumbnails and previews.
  const int32_t solo_slot = gs.editor_manager && !g_offscreen ? gs.editor_manager->post_solo_slot() : -1;
#endif
  if (game_view) {
    game_cam = resolve_game_camera(*sc, float(width), float(height), reference_size(node));
    if (game_cam.found && game_cam.component) {
      const vec2 internal = game_cam.component->internal_resolution();
      const bool has_internal = internal.x >= 1.0f && internal.y >= 1.0f;
      if (has_internal) {
        rw = static_cast<int>(internal.x);
        rh = static_cast<int>(internal.y);
        game_cam = resolve_game_camera(*sc, float(rw), float(rh));
      }
      // A tinted camera with a layer drawn after post-processing runs a
      // resolve-only chain so that layer is never tinted (DESIGN 3.9).
      bool has_overlay_layer = false;
      sc->for_each_layer_ordered([&](key_t, layer& l) {
        if (l.visible() && l.after_post_processing())
          has_overlay_layer = true;
      });
      const ImVec4 t = game_cam.tint;
      const bool tinted = t.x != 1.0f || t.y != 1.0f || t.z != 1.0f;
      if (gs.asset_manager && game_cam.component)
        post_plan = plan_camera_post(*game_cam.component, *gs.asset_manager, *gpu, rw, rh, width, height, has_internal,
            has_overlay_layer && tinted, solo_slot);
    }
    if (game_cam.found) {
      camera_x = game_cam.position.x;
      camera_y = game_cam.position.y;
      camera_zoom = game_cam.zoom;
    }
#ifndef GENIE_PLAYER_ONLY
  } else if (gs.editor_manager && gs.editor_manager->post_preview() &&
             gs.editor_manager->current_debug_view(scene_view) == viewport_debug_view::normal) {
    // Scene view preview (DESIGN 5.6): the active camera's chain over the
    // editor's own view, at the Viewport's size (no internal resolution).
    game_camera preview = resolve_game_camera(*sc, float(width), float(height));
    if (preview.found && preview.component && gs.asset_manager) {
      post_plan = plan_camera_post(*preview.component, *gs.asset_manager, *gpu, width, height, width, height, false,
          false, solo_slot);
      game_cam.component = preview.component;
      game_cam.object_id = preview.object_id;
      game_cam.exposure = preview.exposure;
      game_cam.filter_gamma = preview.filter_gamma;
      game_cam.tint = preview.tint;
      game_cam.clears = preview.clears;
      game_cam.background = preview.background;
    }
#endif // GENIE_PLAYER_ONLY
  }
  if (!post_plan.runs) {
    rw = width;
    rh = height;
  }
  // The chain state of this (Viewport, camera) pair. A Viewport node lives as
  // long as its window, so its address keys it; render_scene_offscreen()
  // builds a transient node per call, so an offscreen render is keyed by
  // scene and size instead.
  const uint64_t custom_key = g_offscreen ? g_offscreen->view->state_key : 0;
  const uint64_t node_key = g_offscreen
      ? static_cast<uint64_t>(std::hash<std::string>{}(scene_name)) * 31u + static_cast<uint64_t>(width)
      : static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&node));
  const uint64_t post_state_key = custom_key ? custom_key : (node_key * 1099511628211ull) ^ game_cam.object_id;
  const uint64_t post_generation = game_cam.component ? game_cam.component->history_generation() : 0;

  // Game UI layout (spec/44_game_ui section 5): Screen canvases follow the
  // game camera's view; the scene view reuses the last game view (else its
  // own), so editing shows the UI as the game lays it out. Offscreen renders
  // (thumbnails, render textures) reuse the last layout: laying the same
  // scene out for two views a frame would move its UI back and forth.
  if (gs.ui_manager) {
    ui_viewport ui_view{{float(rw), float(rh)}, camera_zoom, {camera_x, camera_y}, {}};
    if (game_view && !g_offscreen) {
      // The player's video settings and the display's modes (section 8.2).
      if (gs.video_settings) {
        if (auto request = gs.video_settings->take(); request && gs.owns_window)
          gpu->apply_video_request(*request);
        if (!gs.video_settings->has_display_modes())
          gs.video_settings->set_display_modes(gpu->display_modes());
      }
      // The window's safe area, as insets of this view in render pixels.
      if (gs.owns_window && width > 0 && height > 0)
        if (const auto safe = gpu->window_safe_area()) {
          const ImVec2 origin = ImGui::GetCursorScreenPos();
          const float sx = float(rw) / float(width), sy = float(rh) / float(height);
          const float sa_x = float((*safe)[0]), sa_y = float((*safe)[1]);
          const float sa_r = sa_x + float((*safe)[2]), sa_b = sa_y + float((*safe)[3]);
          ui_view.safe_insets = {std::max(0.0f, sa_x - origin.x) * sx, std::max(0.0f, sa_y - origin.y) * sy,
              std::max(0.0f, origin.x + float(width) - sa_r) * sx, std::max(0.0f, origin.y + float(height) - sa_b) * sy};
        }
    }
    const std::optional<ui_viewport> last = gs.ui_manager->last_viewport(*sc);
    if (!game_view && last)
      ui_view = *last;
    if (!g_offscreen || !last) {
      asset_manager* am = gs.asset_manager.get();
      const localization_manager* l10n = gs.localization_manager.get();
      const float measure_zoom = ui_view.zoom;
      ui_text_measurer measure;
      ui_string_measurer measure_string;
      if (am) {
        measure = [&, am, l10n, measure_zoom](text_component& text, float wrap) {
          return measure_ui_text(*gpu, s, *am, l10n, text, wrap, measure_zoom);
        };
        measure_string = [&, am, l10n, measure_zoom](text_component& text, const std::string& str) {
          return measure_ui_string(*gpu, s, *am, l10n, text, str, measure_zoom);
        };
      }
      gs.ui_manager->layout(*sc, ui_view, measure, measure_string);
    }
  }

  // Three G-buffer targets (albedo, normal, facing), no depth attachment
  // (spec/28_unified_deferred_rendering/DESIGN.md section 3.2).
  // The window composite samples its targets at the end of the frame, so
  // Scene views of one size each need their own.
  constexpr int kSceneViewSlots = 16; // clear of the slots passes use themselves
  const int view_slot = g_offscreen ? g_offscreen->view->slot : scene_view * kSceneViewSlots;
  gpu_pass_desc gbuffer_desc{rw, rh, /*color_count=*/3};
  gbuffer_desc.slot = view_slot;
  gpu_target_group gbuffer = gpu->begin_gpu_pass(gbuffer_desc);

  // Offscreen renders (thumbnails, previews) are not the game's frames.
  if (gs.event_manager && !g_offscreen)
    gs.event_manager->dispatch({"scene_will_render"_key});

  // The viewport's base view (reference plane); each layer draws with its
  // own layer_view() of it (spec/25_camera_parallax/DESIGN.md section 5).
  // A Game view is tilted by its camera's perspective (spec/49 3.2); the Scene
  // view by its 3D mode (spec/55_side_view).
  float perspective = game_view && game_cam.found ? game_cam.perspective : 0.0f;
  float lean = game_view && game_cam.found ? game_cam.lean : 0.0f;
  view_heading heading = game_view && game_cam.found ? game_cam.heading : view_heading::north;
#ifndef GENIE_PLAYER_ONLY
  // The Scene view looks where the editor was told to (spec/53_view_directions).
  if (!game_view && !g_offscreen && gs.editor_manager)
    heading = gs.editor_manager->view_direction(scene_view);
#endif
  // The pitch and the camera's height (spec/55_side_view): the game camera's,
  // or in the Scene view the editor's pitch and the Viewport's height.
  view_pitch pitch = view_pitch::top;
  float horizon = 0.0f, camera_height = 0.0f;
  if (game_view && game_cam.found) {
    pitch = game_cam.pitch;
    horizon = game_cam.horizon;
    camera_height = game_cam.height;
  }
  if (g_offscreen && !game_view) {
    heading = g_offscreen->heading;
    if (is_diagonal(heading))
      pitch = view_pitch::isometric;
  }
  if (g_offscreen && g_offscreen->side) {
    pitch = view_pitch::side;
    camera_height = node.get_as<float>("camera_height"_key, 0.0f);
  }
#ifndef GENIE_PLAYER_ONLY
  if (!game_view && !g_offscreen && gs.editor_manager) {
    pitch = gs.editor_manager->scene_view_pitch(scene_view);
    if (pitch == view_pitch::side)
      camera_height = node.get_as<float>("camera_height"_key, 0.0f);
  }
  if (!game_view && !g_offscreen && gs.editor_manager && gs.editor_manager->view_perspective(scene_view)) {
    // The scene camera's own look, when it has one.
    const game_camera scene_cam = resolve_game_camera(*sc, float(width), float(height));
    const bool tilted = scene_cam.found && scene_cam.perspective > 0.0f;
    perspective = tilted ? scene_cam.perspective : kScenePerspective;
    lean = scene_cam.found ? scene_cam.lean : 0.0f;
    horizon = scene_cam.found ? scene_cam.horizon : 2.0f * sc->cell_size();
  }
#endif
  heading = heading_for(heading, pitch);
  view_2d base_view{{camera_x, camera_y}, camera_zoom, {float(rw), float(rh)}, {}, perspective, lean, heading};
  base_view.pitch = pitch;
  base_view.horizon = horizon;
  base_view.lift = -camera_height;
  base_view.level_height = sc->cell_size();
  // From the side, depth rows in front of the focused one are hidden: the
  // game camera's row ("level_cull"), or in the Scene view, when asked, the
  // row being edited.
  if (pitch == view_pitch::side && base_view.level_height > 0.0f) {
    const float lh = base_view.level_height;
    if (game_view && game_cam.found && game_cam.cull_nearer)
      base_view.near_row = (std::floor(base_view.turn_vector(base_view.camera).y / lh) + 1.0f) * lh;
#ifndef GENIE_PLAYER_ONLY
    else if (!game_view && !g_offscreen && gs.editor_manager && gs.editor_manager->hide_nearer_slices(scene_view))
      base_view.near_row = facing_row(view_2d{{}, 1.0f, {}, {}, 0.0f, 1.0f, heading}, {}, {lh, lh},
          gs.editor_manager->tile_slice(slice_axis(pitch, heading)));
#endif
  }
  // How far above its layer's floor an object is drawn, per level.
  const float level_height = sc->cell_size();

  // Performance monitor (spec/38_performance_panel): offscreen thumbnail
  // renders are not part of the scene's numbers.
  perf::monitor& monitor = perf::monitor::instance();
  const bool measured = !g_offscreen && monitor.enabled() && monitor.in_frame();
  struct view_guard {
    bool active;
    ~view_guard() {
      if (active) {
        g_stats = nullptr;
        perf::monitor::instance().end_view();
      }
    }
  } view_scope{measured};
  draw_stats stats;
  if (measured) {
    monitor.begin_view(game_view ? perf::kGameViewKey : perf::kSceneViewKey);
    g_stats = &stats;
  }
  std::optional<perf::scope> stage;
  auto enter = [&](perf::system_id id) {
    stage.reset();
    if (!g_offscreen)
      stage.emplace(id);
  };
  auto count = [&](perf::counter_id id, double value) {
    if (measured)
      monitor.add(id, value);
  };
  auto count_pass = [&](double draws) {
    count(perf::counter_id::render_passes, 1);
    count(perf::counter_id::draw_calls, draws);
  };
  enter(perf::system_id::geometry_build);
  // The same view at the Viewport's on-screen size (overlays, picking).
  view_2d display_view{
      {camera_x, camera_y}, camera_zoom * float(height) / float(rh), {float(width), float(height)}, {}, perspective, lean,
      heading};
  display_view.pitch = pitch;
  display_view.horizon = horizon;
  display_view.lift = -camera_height;
  display_view.level_height = base_view.level_height;
  display_view.near_row = base_view.near_row;

  // World -> screen pixels (view_2d::to_screen()) -> clip space (NDC in [-1,1]), screen Y mapped straight
  // through: NDC y = -1 is the screen's top row. Each backend's vertex
  // shaders turn that into "render-target row v=0 is the screen's top" --
  // the orientation the lighting pass's UV -> world reconstruction and the
  // final composite's UVs assume. Desktop GL/WebGL2 (Y-up NDC, bottom-left
  // texture origin) need no flip; SDL_GPU (Y-up NDC, top-left texture origin)
  // negates Y in src/imgui/shaders/*.vert.glsl. See spec/07_rendering/
  // DESIGN.md's "Clip-space orientation".
  // view_2d::to_clip() implements this mapping.

  // Lights are collected before the geometry pass (moved earlier than the
  // lighting pass that actually consumes gpu_lighting_uniforms) so a
  // Custom-usage-adjacent PrimaryLight* shader parameter
  // (spec/07_rendering/DESIGN.md's "Sprite shaders" section) can read the
  // scene's first light while building each sprite's per-object uniform
  // buffer below -- the same walk also still feeds the lighting pass's own
  // uniforms unchanged, just done once instead of twice.
  gpu_lighting_uniforms uniforms{};
  uniforms.camera_x = camera_x;
  uniforms.camera_y = camera_y;
  uniforms.camera_zoom = camera_zoom;
  uniforms.camera_perspective = pitch == view_pitch::side ? 0.0f : base_view.perspective;
  uniforms.ground_squash = base_view.ground_squash();
  uniforms.viewport_width = float(rw);
  uniforms.viewport_height = float(rh);
  uniforms.light_count = 0;
#ifdef GENIE_PLAYER_ONLY
  constexpr viewport_debug_view debug_view = viewport_debug_view::normal;
#else
  // The player's Debug panel opts the Game view in (game_debug_tools()).
  const bool debug_tools = gs.editor_manager && (!game_view || gs.editor_manager->game_debug_tools());
  const viewport_debug_view debug_view =
      debug_tools ? gs.editor_manager->current_debug_view(scene_view) : viewport_debug_view::normal;
#endif // GENIE_PLAYER_ONLY
  uniforms.debug_view = debug_view == viewport_debug_view::normal_buffer ? 1.0f
                        : debug_view == viewport_debug_view::lighting    ? 2.0f
                        : debug_view == viewport_debug_view::shadow_buffer ? 3.0f
                        : debug_view == viewport_debug_view::occlusion_map ? 4.0f
                        : debug_view == viewport_debug_view::sight         ? 5.0f
                                                                         : 0.0f;

  const shadow_quality shadow_quality_setting =
      parse_shadow_quality(genie::config::get_as<std::string>("render.shadow_quality", "soft"));
  struct shadow_candidate {
    int uniform_index = 0;
    bool directional = false;
    float score = 0, height = 0, elevation = 0, max_length = 0, range = 0, strength = 1, softness = 0;
    uint64_t id = 0;
    vec2 world_pos{}, travel{};
  };
  std::vector<shadow_candidate> shadow_candidates;

  // Lights blocked by occluders (spec/50_light_occlusion/DESIGN.md): each
  // gets a row of the occlusion map once the walk below has found them.
  const occlusion_quality occlusion_quality_setting =
      parse_occlusion_quality(genie::config::get_as<std::string>("render.occlusion_quality", "soft"));
  struct occlusion_candidate {
    int uniform_index = 0;
    float strength = 1, softness = 0;
  };
  std::vector<occlusion_candidate> occlusion_candidates;
  std::vector<occlusion_light> occlusion_lights;
  const int occlusion_samples = std::clamp(genie::config::get_as<int32_t>("render.occlusion_resolution", 1024), 64, 4096);
  const float occlusion_bias = std::max(genie::config::get_as<float>("render.occlusion_bias", 1.0f), 0.0f);
  const size_t occlusion_max_edges =
      static_cast<size_t>(std::max(genie::config::get_as<int32_t>("render.occlusion_max_edges", 4096), 16));

  // Lights are projected into the reference plane with their own layer's
  // view (position and range), so the lighting shader's UV -> world
  // reconstruction from the base camera stays unchanged
  // (spec/25_camera_parallax/DESIGN.md section 6.6).
  // The lights to use (spec/66 LGT-1): every visible one while they fit;
  // above that the ones out of view give way first, then the weakest.
  struct lit {
    layer* light_layer;
    object* obj;
    light_component* light;
    light_rank rank;
    bool in_view;
    bool ambient;
  };
  std::vector<lit> found;
  sc->for_each_component<light_component>(
      "LightComponent"_key, [&](layer& light_layer, object& obj, light_component& light) {
        if (!visible_in_tree(obj))
          return;
        const auto type = light.light_type().id;
        lit entry{&light_layer, &obj, &light, {}, true, type == "Ambient"_key.id};
        entry.rank.directional = type == "Directional"_key.id;
        entry.rank.id = obj.id().id;
        entry.rank.chosen_before = light.chosen();
        float area = 0.0f;
        if (!entry.rank.directional && !entry.ambient) {
          // A Point light is in view when its range circle reaches the view.
          const vec2 at = light_layer.layer_to_view(light.placement(obj.draw_transform()).floor, base_view.camera);
          const float reach = light.range() * light_layer.parallax_scale();
          const rect seen = base_view.visible_rect();
          const float w = std::min(at.x + reach, seen.max.x) - std::max(at.x - reach, seen.min.x);
          float h = std::min(at.y + reach, seen.max.y) - std::max(at.y - reach, seen.min.y);
          // From the side a light's height, not its floor point, is screen up.
          if (pitch == view_pitch::side)
            h = std::max(h, 1.0f);
          entry.in_view = w >= 0.0f && h >= 0.0f;
          area = std::max(w, 0.0f) * std::max(h, 0.0f);
        }
        const color3 c = light.color();
        entry.rank.score = light.intensity() * (c.r * 0.2126f + c.g * 0.7152f + c.b * 0.0722f) * area;
        found.push_back(entry);
      });
  if (measured) {
    count(perf::counter_id::lights_total, static_cast<double>(found.size()));
    count(
        perf::counter_id::lights_in_view,
        static_cast<double>(std::count_if(found.begin(), found.end(), [](const lit& l) { return l.in_view; })));
  }

  color3 ambient_sum{0.0f, 0.0f, 0.0f};
  bool merged_ambient = false;
  if (found.size() > static_cast<size_t>(kMaxLights)) {
    std::erase_if(found, [](const lit& l) { return !l.in_view; });
    if (found.size() > static_cast<size_t>(kMaxLights)) {
      // Ambient lights only add up: one slot holds them all.
      for (const lit& l : found) {
        if (!l.ambient)
          continue;
        const color3 c = l.light->color();
        ambient_sum.r += c.r * l.light->intensity();
        ambient_sum.g += c.g * l.light->intensity();
        ambient_sum.b += c.b * l.light->intensity();
        merged_ambient = true;
      }
      if (merged_ambient)
        std::erase_if(found, [](const lit& l) { return l.ambient; });
      std::vector<light_rank> ranks;
      ranks.reserve(found.size());
      for (const lit& l : found)
        ranks.push_back(l.rank);
      const std::vector<size_t> chosen = select_lights(ranks, kMaxLights - (merged_ambient ? 1 : 0));
      std::vector<lit> kept;
      kept.reserve(chosen.size());
      for (const lit& l : found)
        l.light->set_chosen(false);
      for (const size_t i : chosen)
        kept.push_back(found[i]);
      if (measured)
        count(perf::counter_id::lights_dropped, static_cast<double>(found.size() - kept.size()));
      found = std::move(kept);
    }
  }
  if (merged_ambient) {
    gpu_light_uniform& u = uniforms.lights[uniforms.light_count++];
    u = {};
    u.color_r = ambient_sum.r;
    u.color_g = ambient_sum.g;
    u.color_b = ambient_sum.b;
    u.intensity = 1.0f;
    u.light_type = 2;
    u._pad0 = -1.0f; // shadow channel: none
  }

  for (const lit& entry : found) {
    layer& light_layer = *entry.light_layer;
    object& obj = *entry.obj;
    light_component& light = *entry.light;
    light.set_chosen(true);

    transform2d world = obj.draw_transform();
    // A Point light is placed by the floor point it stands on and its height
    // above it (spec/33 section 3.7).
    const light_placement place = light.placement(world);
    // The lighting pass works in view space (spec/53_view_directions 3.1):
    // positions, directions and occluders are turned here.
    vec2 light_pos = base_view.turn(light_layer.layer_to_view(place.floor, base_view.camera));
    // The height is measured on screen, so it scales like its layer.
    float light_height = place.height * light_layer.parallax_scale();
    // A side view lights the view plane: screen up is height, so the light
    // stands where its height puts it (spec/55_side_view 3.6).
    if (pitch == view_pitch::side) {
      light_pos.y = camera_y - (height_of(obj) + light_height - camera_height);
      light_height = level_height;
    }

    auto light_type = light.light_type();
    bool directional = light_type.id == "Directional"_key.id;
    bool ambient = light_type.id == "Ambient"_key.id;
    vec2 dir{0.0f, -1.0f};
    vec2 travel_dir{0.0f, -1.0f};
    float dir_z = 0.0f;
    if (directional) {
      // "elevation" tilts the light toward the viewer side (+depth), so it
      // also lights flat, normal-less surfaces: xy scaled by cos, z = sin.
      dir = base_view.turn_vector(world.apply_vector({0.0f, -1.0f}));
      float len = std::sqrt(dir.x * dir.x + dir.y * dir.y);
      if (len > 1e-6f)
        dir = {dir.x / len, dir.y / len};
      travel_dir = dir;
      float elevation = light.elevation_radians();
      dir = {dir.x * std::cos(elevation), dir.y * std::cos(elevation)};
      dir_z = std::sin(elevation);
    }

    gpu_light_uniform& u = uniforms.lights[uniforms.light_count];
    u.pos_x = light_pos.x;
    u.pos_y = light_pos.y;
    u.pos_z = light_height;
    u.dir_x = dir.x;
    u.dir_y = dir.y;
    u._pad1 = dir_z;
    color3 light_color = light.color();
    u.color_r = light_color.r;
    u.color_g = light_color.g;
    u.color_b = light_color.b;
    u.intensity = light.intensity();
    u.range = light.range() * light_layer.parallax_scale();
    u.light_type = ambient ? 2 : (directional ? 1 : 0);
    u.cone_outer = u.cone_inner = 0.0f;
    if (!directional && !ambient) {
      // Point light: inner radius (full brightness) and the spot cone, whose
      // forward direction is the object's local up (spec/33 section 3.7).
      u._pad1 = light.inner_range() * light_layer.parallax_scale();
      if (light.is_spot()) {
        vec2 forward = base_view.turn_vector(world.apply_vector({0.0f, -1.0f}));
        const float len = std::sqrt(forward.x * forward.x + forward.y * forward.y);
        u.dir_x = len > 1e-6f ? forward.x / len : 0.0f;
        u.dir_y = len > 1e-6f ? forward.y / len : -1.0f;
        constexpr float kHalfRadians = 0.5f * 0.017453292519943295f;
        u.cone_outer = 1.0f + std::cos(light.outer_angle() * kHalfRadians);
        u.cone_inner = 1.0f + std::cos(light.inner_angle() * kHalfRadians);
      }
    }
    u._pad0 = -1.0f; // shadow channel: none (spec/33_2d_shadows/DESIGN.md 3.4)
    u._pad2 = 0.0f;  // shadow strength
    u.occ_row = 0.0f; // not occluded
    if (occlusion_quality_setting != occlusion_quality::Off && !ambient && light.occludes()) {
      occlusion_light ol;
      ol.directional = directional;
      ol.mask = light.occlusion_mask();
      const vec2 camera = base_view.camera;
      rect bounds_layer;
      if (directional) {
        ol.travel = travel_dir;
        ol.max_distance = light.occlusion_max_distance();
        const rect seen = base_view.visible_rect();
        ol.view = base_view.turn_rect(seen);
        const vec2 a = light_layer.view_to_layer(seen.min, camera);
        const vec2 b = light_layer.view_to_layer(seen.max, camera);
        const float pad = ol.max_distance + 1.0f;
        bounds_layer = rect{{std::min(a.x, b.x) - pad, std::min(a.y, b.y) - pad},
            {std::max(a.x, b.x) + pad, std::max(a.y, b.y) + pad}};
      } else {
        ol.position = light_pos;
        ol.range = u.range;
        const float r = std::max(light.range(), 1.0f);
        bounds_layer = rect{{place.floor.x - r, place.floor.y - r}, {place.floor.x + r, place.floor.y + r}};
      }
      if (pitch == view_pitch::side) {
        // The view plane: the faces of the light's own depth row, so light
        // never leaks between rows (spec/55_side_view 3.6).
        if (base_view.heading == view_heading::north) {
          const float r = directional ? ol.max_distance + base_view.visible_rect().max.x - camera.x
                                      : std::max(light.range(), 1.0f);
          const vec2 at = directional ? camera : light_pos;
          gather_slice_occluder_edges(light_layer,
              grid_index(obj.world_transform().ty, level_height), level_height,
              {0.0f, camera_y + camera_height}, rect{{at.x - r, at.y - r}, {at.x + r, at.y + r}}, ol.edges);
        }
      } else {
        gather_occluder_edges(light_layer, bounds_layer, ol.edges);
        for (occlusion::edge& e : ol.edges) {
          e.a = base_view.turn(light_layer.layer_to_view(e.a, camera));
          e.b = base_view.turn(light_layer.layer_to_view(e.b, camera));
        }
      }
      occlusion_candidates.push_back({uniforms.light_count, std::clamp(light.occlusion_strength(), 0.0f, 1.0f),
          std::max(light.occlusion_softness(), 0.0f) * light_layer.parallax_scale()});
      occlusion_lights.push_back(std::move(ol));
    }
    // From the side, shadows are cast within the focused depth row only.
    const bool row_casts = pitch != view_pitch::side ||
        in_focus_row(base_view, place.floor, level_height);
    if (shadow_quality_setting != shadow_quality::Off && !ambient && light.casts_shadows() && row_casts) {
      shadow_candidate cand;
      cand.uniform_index = uniforms.light_count;
      cand.directional = directional;
      cand.score = light.intensity() * (light_color.r * 0.2126f + light_color.g * 0.7152f + light_color.b * 0.0722f);
      cand.id = obj.id().id;
      cand.world_pos = pitch == view_pitch::side
          ? vec2{light_pos.x, camera_y - (height_of(obj) - camera_height)}
          : base_view.turn(place.floor);
      cand.height = place.height;
      cand.travel = travel_dir;
      cand.elevation = light.elevation_radians();
      cand.max_length = light.shadow_max_length();
      cand.range = directional ? 0.0f : (light.shadow_range() > 0.0f ? light.shadow_range() : light.range());
      cand.strength = std::clamp(light.shadow_strength(), 0.0f, 1.0f);
      cand.softness = std::max(light.shadow_softness(), 0.0f);
      shadow_candidates.push_back(cand);
    }
    ++uniforms.light_count;
  }

  // Pick the (at most kMaxShadowLights) lights that cast shadows this frame:
  // Directional first, then by brightness, ties by object id
  // (spec/33_2d_shadows/DESIGN.md section 3.4).
  std::vector<shadow_light> shadow_lights;
  std::stable_sort(shadow_candidates.begin(), shadow_candidates.end(),
      [](const shadow_candidate& l, const shadow_candidate& r) {
        if (l.directional != r.directional)
          return l.directional;
        if (l.score != r.score)
          return l.score > r.score;
        return l.id < r.id;
      });
  for (size_t i = 0; i < shadow_candidates.size() && i < static_cast<size_t>(kMaxShadowLights); ++i) {
    const shadow_candidate& c = shadow_candidates[i];
    shadow_light sl;
    sl.channel = static_cast<int>(i);
    sl.softness_world = c.softness;
    sl.desc.directional = c.directional;
    sl.desc.position = c.world_pos;
    sl.desc.height = c.height;
    sl.desc.travel = c.travel;
    sl.desc.elevation = c.elevation;
    sl.desc.max_length = c.max_length;
    sl.desc.range = c.range;
    shadow_lights.push_back(sl);
    uniforms.lights[c.uniform_index]._pad0 = static_cast<float>(i);
    uniforms.lights[c.uniform_index]._pad2 = c.strength;
  }
  if (shadow_candidates.size() > static_cast<size_t>(kMaxShadowLights)) {
    static bool warned = false;
    if (!warned) {
      warned = true;
      log_warning(kLogRendering,
          "more than 4 lights have \"Cast Shadows\" on; only the 4 brightest cast shadows");
    }
  }
  // The sight buffer (spec/52_visibility 3.6): only when an effect or the
  // debug view reads it. Its viewers' rows follow the lights' in the map.
  const bool sight_wanted = (post_plan.runs && post_plan.needs_sight) || debug_view == viewport_debug_view::sight;
  const uint32_t sight_mask = !game_view                ? 0xFFFFFFFFu
                              : game_cam.component      ? game_cam.component->sight_mask()
                                                        : 1u;
  sight_rows viewer_rows;
  if (sight_wanted) {
    uniforms.sight.enabled = 1;
    uniforms.sight.taps =
        occlusion_quality_setting == occlusion_quality::Off ? 1 : occlusion_taps(occlusion_quality_setting);
    viewer_rows =
        gather_sight_viewers(*sc, gs.asset_manager.get(), base_view, sight_mask, occlusion_lights, uniforms.sight);
  }

  // Build or reuse the occlusion rows and tell each light where its row is.
  ImTextureID occlusion_tex{};
  if (!occlusion_lights.empty()) {
    occlusion_result occ = build_occlusion_rows(
        *gpu, post_state_key, occlusion_lights, occlusion_samples, occlusion_bias, occlusion_max_edges);
    occlusion_tex = occ.texture;
    uniforms.occlusion_samples = occlusion_samples;
    uniforms.occlusion_bias = occlusion_bias;
    uniforms.occlusion_taps = occlusion_taps(occlusion_quality_setting);
    for (size_t i = 0; i < occlusion_candidates.size(); ++i) {
      const occlusion_row& row = occ.rows[i];
      if (row.row < 0 || !occlusion_tex)
        continue; // no row, or the map texture is not ready yet: the light is unblocked
      gpu_light_uniform& u = uniforms.lights[occlusion_candidates[i].uniform_index];
      u.occ_row = static_cast<float>(row.row + 1);
      u.occ_strength = occlusion_candidates[i].strength;
      u.occ_softness = occlusion_candidates[i].softness;
      u.occ_reach = row.reach;
      if (occlusion_lights[i].directional) {
        u.occ_origin_x = row.frame.origin.x;
        u.occ_origin_y = row.frame.origin.y;
        u.occ_travel_x = row.frame.travel.x;
        u.occ_travel_y = row.frame.travel.y;
        u.occ_s_min = row.frame.s_min;
        u.occ_s_max = row.frame.s_max;
      }
    }
    apply_sight_rows(viewer_rows, occlusion_lights, occ, uniforms.sight);
  }
  ImTextureID sight_window_tex{};
  if (sight_wanted)
    sight_window_tex = update_sight_window(
        *gpu, post_state_key, *sc, gs.asset_manager.get(), base_view, sight_mask, uniforms.sight);
  const bool shadows_active = !shadow_lights.empty();
  count(perf::counter_id::shadow_lights, static_cast<double>(shadow_lights.size()));
  count(perf::counter_id::shadow_lights_dropped,
      static_cast<double>(shadow_candidates.size() - shadow_lights.size()));
  // Offscreen thumbnails: a scene with no lights would render black, so give it
  // a white ambient light.
  if (g_offscreen && uniforms.light_count == 0) {
    gpu_light_uniform& u = uniforms.lights[0];
    u = gpu_light_uniform{};
    u.color_r = u.color_g = u.color_b = 1.0f;
    u.intensity = 1.0f;
    u.light_type = 2; // ambient
    u._pad0 = -1.0f;  // no shadow channel
    uniforms.light_count = 1;
  }
  const gpu_light_uniform* primary_light = uniforms.light_count > 0 ? &uniforms.lights[0] : nullptr;

  gpu_pipeline_id default_geom_pipeline = gpu->create_gpu_pipeline(geometry_pipeline_desc());
  ImTextureID flat_normal = gpu->create_solid_texture(128, 128, 255, 255);
  ImTextureID white_tex = gpu->create_solid_texture(255, 255, 255, 255);

  // The frame's geometry in draw order (layers back to front, each in
  // sort_cells() order) as runs of consecutive same-state quads
  // (spec/28_unified_deferred_rendering/DESIGN.md section 3.1), flushed to
  // draw_gpu() in order after the walk below.
  std::vector<geometry_run> runs;

  // Aux data for the chain's motion/depth/mask inputs (spec/34 DESIGN 3.5).
  aux_recorder aux;
  post_motion_history* aux_hist = nullptr;
  std::unordered_map<uint64_t, transform2d> aux_transforms_now;
  view_2d aux_base_prev = base_view;
  vec2 aux_range{0.5f, 4.0f};
  if (post_plan.runs && post_plan.needs_aux) {
    aux.track_motion = post_plan.needs_motion;
    aux_hist = &post_motion_history_of(*gpu, post_state_key);
    if (aux_hist->generation != post_generation) {
      *aux_hist = post_motion_history{};
      aux_hist->generation = post_generation;
    }
    aux.has_prev = aux_hist->has_prev;
    if (aux_hist->has_prev)
      aux_base_prev = aux_hist->base_prev;
    if (game_cam.component)
      aux_range = game_cam.component->distance_range();
    g_aux = &aux;
  }
  struct aux_guard {
    ~aux_guard() { g_aux = nullptr; }
  } aux_guard_instance;


  asset_manager* am = gs.asset_manager.get();
  const bool sprite_backlight = genie::config::get_as<bool>("render.sprite_backlight", true);
  const bool ambient_occlusion = genie::config::get_as<bool>("render.ambient_occlusion", true);

  // Layers drawn after post-processing (DESIGN 3.9) go to their own runs,
  // drawn into their own G-buffer after the main lighting pass; with no
  // chain they draw in place like any layer.
  std::vector<geometry_run>& main_runs = runs;
  std::vector<geometry_run> overlay_runs;
  const bool split_overlay = post_plan.runs;

  // Animation/particle/video are ticked once per frame per loaded scene by
  // update_session() (see that function's doc comment), not here.

  // What an object's mesh draws (spec/42_sprite_surface/DESIGN.md section
  // 4): the image comes from the video, else the mesh's current image (an
  // animation frame or its own "image"); tint, emissive and shader come from the mesh. A
  // video keeps the built-in shader. Shared by the draw loop and the shadow
  // caster collection.
  struct visual {
    const dynamic* surface = nullptr; // owner of "shader_params"/"shader_textures"
    shader_asset* shader = nullptr;
    std::optional<resolved_surface_image> image;
    color4 tint{1.0f, 1.0f, 1.0f, 1.0f};
    float emissive = 0.0f;
    shown_sprite_image shown; // what this view shows; empty for a video
    bool ok = false;
  };
  auto resolve_surface = [&](object& obj, sprite_component& mesh, const view_2d& view) -> visual {
    visual out;
    if (!am)
      return out;
    out.tint = mesh.color();
    out.emissive = mesh.emissive();
    auto* video_comp = dynamic_cast<video_component*>(obj.find_component("VideoComponent"_key));
    if (video_comp && gs.video_manager) {
      out.image = resolve_video_image(gpu, *gs.video_manager, obj.id());
    } else {
      out.shown = shown_image(obj, mesh, am, &view);
      if (!out.shown.atlas)
        return out;
      if (out.shown)
        out.image = resolve_atlas_image(r, *out.shown.atlas, *out.shown.atlas_path, *out.shown.entry, s);
      out.surface = &mesh;
      out.shader = mesh.resolved_shader(*am);
    }
    out.emissive = std::clamp(out.emissive, 0.0f, 1.0f);
    out.ok = out.image.has_value();
    return out;
  };

  // The cell's uv rect inside its image: grid cells subdivide the image
  // proportionally to their (col, row).
  auto cell_uv_rect = [](const sprite_component& m, int cell_index, const rect& uv) {
    int32_t cols = std::max<int32_t>(m.grid_cols(), 1);
    int32_t rows = std::max<int32_t>(m.grid_rows(), 1);
    int col = cell_index % cols;
    int row = cell_index / cols;
    float uv_w = uv.max.x - uv.min.x;
    float uv_h = uv.max.y - uv.min.y;
    return rect{{uv.min.x + uv_w * float(col) / float(cols), uv.min.y + uv_h * float(row) / float(rows)},
        {uv.min.x + uv_w * float(col + 1) / float(cols), uv.min.y + uv_h * float(row + 1) / float(rows)}};
  };

  // Shadow records (spec/33_2d_shadows/DESIGN.md section 3.3), one entry per
  // visible layer, only filled when some light casts shadows.
  std::vector<shadow_layer> shadow_layers;
  float shadow_reach = 0.0f;
  for (const shadow_light& l : shadow_lights)
    shadow_reach = std::max(shadow_reach, l.desc.max_length);

  std::vector<perf::layer_stats> layer_counts;
  auto layer_label = [](key_t key) {
    return bison::lookup_registered_key_name(key.id).value_or(std::to_string(key.id));
  };
  struct focus_scope {
    std::optional<tile_focus> focus;
    void show() { g_tile_focus = focus ? &*focus : nullptr; }
    ~focus_scope() { g_tile_focus = nullptr; }
  } focus_guard;
  struct edges_scope {
    tile_edge_overlay edges;
    ~edges_scope() { g_tile_edges = nullptr; }
  } edges_guard;
#ifndef GENIE_PLAYER_ONLY
  if (!game_view && !g_offscreen && gs.editor_manager) {
    focus_guard.focus = make_tile_focus(const_cast<context&>(gs), base_view);
    if (gs.editor_manager->show_tile_edges())
      if (const auto target = selected_tilemap(const_cast<context&>(gs))) {
        edges_guard.edges = {target->map, white_tex};
        g_tile_edges = &edges_guard.edges;
      }
  }
#endif
  focus_guard.show();
  sc->for_each_layer_ordered([&](key_t layer_name, layer& lyr) {
    if (!lyr.visible() || !am || (g_offscreen && g_offscreen->skip_screen_space && lyr.screen_space())) {
      if (measured) {
        const size_t total = lyr.object_count();
        count(perf::counter_id::objects_total, static_cast<double>(total));
        layer_counts.push_back({layer_label(layer_name), static_cast<int32_t>(total), 0});
      }
      return;
    }
    const bool overlay_layer = split_overlay && lyr.after_post_processing();
    std::vector<geometry_run>& runs = overlay_layer ? overlay_runs : main_runs;
    // Overlay layers are not in the aux targets (DESIGN 3.9).
    struct aux_suspend {
      aux_recorder* saved;
      bool active;
      ~aux_suspend() {
        if (active)
          g_aux = saved;
      }
    } suspend{g_aux, overlay_layer};
    if (overlay_layer)
      g_aux = nullptr;

    const view_2d lv = layer_view(base_view, lyr);
    // Tilemap geometry first: both the shadow casters and the draw list
    // query the layer.
    sync_tilemap_geometry(lyr, *am);
    const double tile_time = current_time_seconds();
    // Every wall face of a map the shadow pass built, and the chunks it
    // covered: the draw below filters it rather than building it again.
    struct built_walls {
      std::vector<tile_coord> chunks; // sorted by (x, y)
      std::vector<wall_draw> walls;
    };
    std::unordered_map<const tilemap_component*, built_walls> shadow_walls;
    shadow_layer* shadow_rec = nullptr;
    // Layers drawn after post-processing are outside the shadow mask.
    if (shadows_active && !overlay_layer) {
      std::optional<perf::scope> casters_scope;
      if (!g_offscreen)
        casters_scope.emplace(perf::system_id::shadows);
      shadow_layers.emplace_back();
      shadow_rec = &shadow_layers.back();
      // Shadow records are in view space, drawn through the north view; from
      // the side that is the vertical plane, drawn flat (spec/55_side_view).
      shadow_rec->view = lv.facing_north();
      if (lv.pitch == view_pitch::side)
        shadow_rec->view = view_2d{lv.camera, lv.zoom, lv.size, lv.origin};
      // Casters just outside the viewport still throw shadows into it.
      rect reach = lv.visible_rect();
      reach.min = reach.min - vec2{shadow_reach, shadow_reach};
      reach.max = reach.max + vec2{shadow_reach, shadow_reach};
      // Upright tilemaps cast one card per tile (spec/33 section 5.3).
      std::unordered_map<object*, std::vector<tile_coord>> caster_chunks;
      reach = lyr.cull_rect(lv, reach);
      for (const mesh_cell_ref& c : lyr.query(reach)) {
        if (c.cell_index == kTilemapChunkCell) {
          caster_chunks[c.obj].push_back({c.tile_x, c.tile_y});
          continue;
        }
        if (c.cell_index >= kTilemapTileCell)
          continue;
        auto* cm = dynamic_cast<sprite_component*>(c.obj->find_component("SpriteComponent"_key));
        if (!cm || !cm->casts_shadows() || cm->flat_on_ground() || !visible_in_tree(*c.obj) ||
            (game_view && sight_alpha(*c.obj) <= 0.0f))
          continue;
        if (lv.pitch == view_pitch::side &&
            !in_focus_row(lv, c.obj->draw_transform().apply(object_floor_offset(*c.obj)), level_height))
          continue;
        visual cv = resolve_surface(*c.obj, *cm, lv);
        if (!cv.ok)
          continue;
        const rect cuv = cell_uv_rect(*cm, c.cell_index, cv.image->uv);
        ImTextureID calbedo = cv.image->albedo;
        shadow_caster caster;
        const transform2d cworld = lv.pitch == view_pitch::side
            ? shadow_plane_transform(lv, *c.obj, lv.lift + placed_height(*c.obj))
            : lv.view_transform(c.obj->draw_transform(), true, object_floor_offset(*c.obj));
        if (make_shadow_caster(*cm, c.cell_index, cworld, c.obj, cuv.min, cuv.max, calbedo, caster,
                object_floor_offset(*c.obj), cv.shown))
          shadow_rec->casters.push_back(caster);
      }
      for (auto& [obj, chunks] : caster_chunks) {
        auto* map = dynamic_cast<tilemap_component*>(obj->find_component("TilemapComponent"_key));
        // A map's floor is flat; only its wall faces cast. From the
        // side its faces are the ground the game stands on, not casters.
        if (lv.pitch == view_pitch::side || !map || !map->casts_shadows() || (map->flat_on_ground() && !map->has_structure()) || !visible_in_tree(*obj) ||
            (game_view && sight_alpha(*obj) <= 0.0f))
          continue;
        auto* atlas = map->cached_atlas();
        auto* ts = map->cached_tileset();
        if (!atlas || !ts)
          continue;
        const std::string& atlas_path = ts->definition().atlas;
        const transform2d map_world = map->draw_transform();
        const vec2 pivot = object_floor_offset(*obj);
        if (map->has_structure()) {
          // One card per face; a stack's cards join into one tall shadow.
          built_walls& built = shadow_walls[map];
          built.chunks = chunks;
          std::sort(built.chunks.begin(), built.chunks.end(),
              [](tile_coord a, tile_coord b) { return a.x != b.x ? a.x < b.x : a.y < b.y; });
          built.walls = visible_walls(*map, chunks, tile_time);
          for (const wall_draw& wall : built.walls) {
            if (wall.flat())
              continue;
            const atlas_image_entry* entry = &atlas->image(wall.image);
            ImTextureID calbedo =
                resolve_atlas_page_texture(r, *atlas, atlas_path, atlas_channel::Albedo, entry->page, s);
            if (!calbedo)
              continue;
            const uint64_t part = tile_shadow_part(wall.cell) ^ (static_cast<uint64_t>(wall.at.face) << 34) ^
                (static_cast<uint64_t>(static_cast<uint8_t>(wall.at.level)) << 40);
            shadow_caster caster;
            if (make_wall_shadow_caster(lv.turn(wall.left), lv.turn(wall.right), wall.bottom, wall.top, obj, part,
                    entry->uv.min.x, entry->uv.max.x, entry->uv.max.y, entry->uv.min.y, calbedo,
                    caster))
              shadow_rec->casters.push_back(caster);
          }
          continue;
        }
        for (const tile_draw& tile : visible_tiles(*map, chunks, reach, tile_time, lv.heading)) {
          const transform2d tile_world = lv.heading == view_heading::north
              ? map_world
              : lv.view_transform(map_world, true, tile_floor_point(*map, tile.cell, lv.heading) + pivot);
          const atlas_image_entry* entry = &atlas->image(tile.image);
          ImTextureID calbedo =
              resolve_atlas_page_texture(r, *atlas, atlas_path, atlas_channel::Albedo, entry->page, s);
          if (!calbedo)
            continue;
          shadow_caster caster;
          if (make_tile_shadow_caster(
                  *map, tile.cell, tile.local, tile_world, obj, entry->uv.min, entry->uv.max, calbedo, caster))
            shadow_rec->casters.push_back(caster);
        }
      }
    }
    auto to_clip = [&](vec2 world) { return to_im(lv.facing_north().to_clip(world)); };
    if (g_aux) {
      aux.lv = lv;
      aux.lv_prev = layer_view(aux_base_prev, lyr);
      const float distance = lyr.screen_space() ? 1.0f : lyr.camera_distance();
      const float span = std::max(aux_range.y - aux_range.x, 1e-4f);
      aux.depth = std::clamp((distance - aux_range.x) / span, 0.0f, 1.0f);
    }

    // Every layer draws in sort_cells() order, the only thing that decides
    // overlap; emitters join as kEmitterCell cells so their particles are
    // drawn (and lit) as geometry at their object's place
    // (spec/28_unified_deferred_rendering/DESIGN.md section 3.6).
    std::optional<perf::scope> cull_scope;
    if (!g_offscreen)
      cull_scope.emplace(perf::system_id::cull_sort);
    // In a turned view billboards reach outside their culling cells in a
    // world direction the cells do not cover: query with a margin.
    rect view_rect = lv.visible_rect();
    if (lv.heading != view_heading::north) {
      const float margin = kTurnedCullMargin / lv.ground_squash();
      view_rect.min = view_rect.min - vec2{margin, margin};
      view_rect.max = view_rect.max + vec2{margin, margin};
    }
    const rect seen_rect = view_rect;
    view_rect = lyr.cull_rect(lv, view_rect);
    std::vector<mesh_cell_ref> cells = lyr.query(view_rect);
    tilemap_visibility tile_vis;
    expand_tilemap_cells(lyr, cells, view_rect, tile_vis, face_view_of(lv));
    if (gs.particle_manager)
      add_emitter_cells(lyr, cells);
    add_text_cells(lyr, lv, seen_rect, cells);
    // A side view under perspective sorts floors by the eye's height.
    std::optional<float> side_eye;
    if (lv.pitch == view_pitch::side && level_height > 0.0f)
      side_eye = (lv.horizon - lv.lift) / level_height;
    sort_cells(lyr, cells, lv.heading, lv.camera, side_eye);
    cull_scope.reset();
    if (measured) {
      std::unordered_set<const object*> seen;
      for (const mesh_cell_ref& c : cells)
        seen.insert(c.obj);
      // Drawable: objects the culling index holds, plus those whose geometry
      // is built per frame.
      size_t drawable = lyr.mesh_object_count();
      for (const char* kind : {"TextComponent", "ParticleEmitterComponent", "TilemapComponent"})
        lyr.for_each_component<component>(bison::key_t{kind}, [&](object&, component&) { ++drawable; });
      const size_t total = lyr.object_count();
      drawable = std::min(std::max(drawable, seen.size()), total);
      count(perf::counter_id::objects_total, static_cast<double>(total));
      count(perf::counter_id::objects_drawable, static_cast<double>(drawable));
      count(perf::counter_id::objects_visible, static_cast<double>(seen.size()));
      count(perf::counter_id::cells_drawn, static_cast<double>(cells.size()));
      layer_counts.push_back(
          {layer_label(layer_name), static_cast<int32_t>(total), static_cast<int32_t>(seen.size())});
    }
    const view_2d layer_lv = lv;
    for (size_t ci = 0; ci < cells.size(); ++ci) {
      const mesh_cell_ref& cell = cells[ci];
      object* obj = cell.obj;
      // This object's view: raised by its height.
      view_2d lv = layer_lv;
      if (lv.level_height > 0.0f)
        lv.lift += placed_height(*obj);
      // Objects in a hidden row (tilemaps cull face by face).
      if (lv.near_row && !obj->find_component("TilemapComponent"_key) &&
          lv.in_front(obj->draw_transform().apply(object_floor_offset(*obj))))
        continue;
      auto to_clip = [&](vec2 world) { return to_im(lv.facing_north().to_clip(world)); };
      // Objects unseen by their viewers fade out in the game's own view.
      const float seen_alpha = game_view ? sight_alpha(*obj) : 1.0f;
      if (seen_alpha <= 0.0f)
        continue;
      struct sight_scope {
        explicit sight_scope(float a) { g_sight_alpha = a; }
        ~sight_scope() { g_sight_alpha = 1.0f; }
      } sight_guard{seen_alpha};
      // UI masks (spec/44_game_ui section 9.3): a cell under a mask draws
      // with its clip as a scissor; one wholly outside it is culled.
      std::optional<rect> cell_clip;
      if (const rect* world_clip = gs.ui_manager ? gs.ui_manager->clip_of(*sc, *obj) : nullptr) {
        if (!(world_clip->min.x < world_clip->max.x && world_clip->min.y < world_clip->max.y))
          continue;
        if (auto bounds = ui_cell_bounds(*obj, cell); bounds && !bounds->intersects(*world_clip))
          continue;
        cell_clip = clip_space_box(lv, *world_clip);
      }
      struct clip_scope {
        explicit clip_scope(const std::optional<rect>& c) { g_clip = c ? &c : nullptr; }
        ~clip_scope() { g_clip = nullptr; }
      } clip_guard{cell_clip};
      if (g_aux) {
        // The object's motion since last frame and its mask channels.
        const transform2d now = obj->draw_transform();
        const uint64_t id = static_cast<uint64_t>(obj->id());
        auto prev = aux_hist->transforms.find(id);
        aux.object_moved = prev != aux_hist->transforms.end();
        if (aux.object_moved)
          aux.now_to_prev = transform2d::compose(prev->second, inverse_of(now));
        aux_transforms_now[id] = now;
        aux.mask = color3{0.0f, 0.0f, 0.0f};
        const char* mask_owner = cell.cell_index == kEmitterCell ? "ParticleEmitterComponent" : "SpriteComponent";
        if (component* owner = obj->find_component(bison::key_t{mask_owner})) {
          if (auto* f = owner->findField("post_mask"_key))
            aux.mask = static_cast<color3>(color3_field_view(const_cast<field&>(*f)));
        }
        if (cell.cell_index == kTilemapCell || cell.cell_index == kTilemapTileCell ||
            cell.cell_index == kTilemapWallCell)
          aux.mask = color3{0.0f, 0.0f, 0.0f};
      }
      if (cell.cell_index == kTilemapCell || cell.cell_index == kTilemapTileCell) {
        if (auto* map = dynamic_cast<tilemap_component*>(obj->find_component("TilemapComponent"_key))) {
          std::vector<tile_draw> tiles;
          if (cell.cell_index == kTilemapCell) {
            tiles = visible_tiles(*map, tile_vis[obj], view_rect, tile_time, face_view_of(lv));
          } else {
            // The tiles of one map sorted next to each other draw in one
            // call: a floor of a YSort layer is a run of thousands.
            std::vector<tile_coord> run{{cell.tile_x, cell.tile_y}};
            while (ci + 1 < cells.size() && cells[ci + 1].obj == obj && cells[ci + 1].cell_index == kTilemapTileCell) {
              ++ci;
              run.push_back({cells[ci].tile_x, cells[ci].tile_y});
            }
            tiles = tiles_at(*map, run, tile_time, lv.heading);
          }
          count(perf::counter_id::tiles_drawn, static_cast<double>(tiles.size()));
          const float facing_scale = sprite_backlight ? 0.5f * float(rh) / camera_zoom : 0.0f;
          auto append_floor = [&] {
            append_tile_quads(r, *map, tiles, s, lv, default_geom_pipeline, flat_normal, runs, shadow_rec, facing_scale,
                ambient_occlusion);
          };
          if (cell.cell_index != kTilemapCell || !map->has_structure()) {
            append_floor();
          } else {
            // A map with one sort entry draws its walls over its floor, and
            // what is under the floor before it.
            const std::vector<tile_coord>& seen = tile_vis[obj];
            const auto built = shadow_walls.find(map);
            const auto by_xy = [](tile_coord a, tile_coord b) { return a.x != b.x ? a.x < b.x : a.y < b.y; };
            const bool covered = built != shadow_walls.end() &&
                std::all_of(seen.begin(), seen.end(), [&](tile_coord c) {
                  return std::binary_search(built->second.chunks.begin(), built->second.chunks.end(), c, by_xy);
                });
            std::vector<wall_draw> walls = covered ? filter_walls(built->second.walls, seen, face_view_of(lv))
                                                   : visible_walls(*map, seen, tile_time, face_view_of(lv));
            const size_t under = order_walls(*map, walls, lv.heading, lv.camera, side_eye);
            count(perf::counter_id::tiles_drawn, static_cast<double>(walls.size()));
            const auto split = walls.begin() + static_cast<std::ptrdiff_t>(under);
            auto append_walls = [&](const std::vector<wall_draw>& faces) {
              append_wall_quads(r, *map, faces, s, lv, default_geom_pipeline, flat_normal, runs, facing_scale,
                  shadow_rec, obj, ambient_occlusion);
            };
            if (under > 0)
              append_walls({walls.begin(), split});
            append_floor();
            append_walls(under > 0 ? std::vector<wall_draw>{split, walls.end()} : walls);
          }
        }
        continue;
      }
      if (cell.cell_index == kTilemapWallCell) {
        if (auto* map = dynamic_cast<tilemap_component*>(obj->find_component("TilemapComponent"_key))) {
          // As tiles: a run of the map's faces draws in one call.
          std::vector<wall_ref> run{{{cell.tile_x, cell.tile_y}, {static_cast<tile_face>(cell.face), cell.level}}};
          while (ci + 1 < cells.size() && cells[ci + 1].obj == obj && cells[ci + 1].cell_index == kTilemapWallCell) {
            ++ci;
            const mesh_cell_ref& next = cells[ci];
            run.push_back({{next.tile_x, next.tile_y}, {static_cast<tile_face>(next.face), next.level}});
          }
          const std::vector<wall_draw> walls = walls_at(*map, run, tile_time);
          count(perf::counter_id::tiles_drawn, static_cast<double>(walls.size()));
          append_wall_quads(r, *map, walls, s, lv, default_geom_pipeline, flat_normal, runs,
              sprite_backlight ? 0.5f * float(rh) / camera_zoom : 0.0f, shadow_rec, obj, ambient_occlusion);
        }
        continue;
      }
      if (cell.cell_index == kTextCell) {
        if (auto* text = dynamic_cast<text_component*>(obj->find_component("TextComponent"_key))) {
          const size_t before = stats.quads;
          append_text_quads(*gpu, s, *am, gs.localization_manager.get(), *obj, *text, lv, runs);
          count(perf::counter_id::text_glyphs, static_cast<double>(stats.quads - before));
        }
        continue;
      }
      if (cell.cell_index == kEmitterCell) {
        if (auto* emitter = dynamic_cast<particle_emitter_component*>(
                obj->find_component("ParticleEmitterComponent"_key))) {
          const size_t before = stats.quads;
          append_emitter_particle_quads(
              r, *obj, *emitter, *am, s, *gs.particle_manager, lv, default_geom_pipeline, flat_normal, runs,
              sc->vertical_physics());
          count(perf::counter_id::particles_drawn, static_cast<double>(stats.quads - before));
        }
        continue;
      }
      auto* mesh = dynamic_cast<sprite_component*>(obj->find_component("SpriteComponent"_key));
      if (!mesh)
        continue;

      // The image source and the mesh's surface (see resolve_surface() above).
      visual vis = resolve_surface(*obj, *mesh, lv);
      if (!vis.ok)
        continue;
      std::optional<resolved_surface_image>& image = vis.image;
      const color4 tint = vis.tint;

      // Fixed albedo/normal resolution -- identical whether or not a shader
      // is assigned (spec/07_rendering/DESIGN.md's "Sprite shaders"
      // section): these two always occupy sampler bindings 0-1, never
      // reordered or dropped by a sprite shader's own declared textures. An
      // image without a normal page gets the shared flat-normal placeholder.
      ImTextureID albedo_tex = image->albedo;
      ImTextureID normal_tex = image->normal ? image->normal : flat_normal;

      // Sprite shader (spec/07_rendering/DESIGN.md's "Sprite shaders"
      // section): a resolved shader_asset swaps the geometry pass's fragment
      // stage and appends its declared textures/params to the draw_gpu() call
      // below; no shader (the common case, and every video) falls straight
      // back to the fixed 2-texture pipeline.
      shader_asset* shader = vis.shader;

      gpu_pipeline_id pipeline = default_geom_pipeline;
      std::vector<ImTextureID> textures{albedo_tex, normal_tex};
      std::vector<uint8_t> uniform_bytes;
      if (shader && vis.surface) {
        // A shader that fails, or has no form for this backend, leaves the
        // sprite to the built-in one.
        gpu_pipeline_id custom = nullptr;
        std::string shader_error;
        if (runs_on(*shader, *gpu)) {
          custom = try_create_pipeline(*gpu, surface_geometry_pipeline_desc(shader),
              "sprite shader \"" + shader->get_as<std::string>("path"_key, "") + "\" is drawn as the built-in one",
              &shader_error);
        }
        if (custom) {
          pipeline = custom;
          textures = build_geometry_textures(r, *shader, *vis.surface, *am, s, albedo_tex, normal_tex, white_tex);
          uniform_bytes =
              pack_geometry_uniforms(*shader, *vis.surface, camera_x, camera_y, float(rw), float(rh), primary_light);
        }
        if (g_offscreen && g_offscreen->view->report) {
          offscreen_report& report = *g_offscreen->view->report;
          ++(custom ? report.shader_draws : report.shader_fallbacks);
          if (!custom)
            report.error = shader_error;
        }
      }

      // The piece's corners and image UVs (sprite_component::cell_piece(): a
      // grid cell, or a sliced/tiled/filled piece, spec/44_game_ui 9.1),
      // its UVs lerped within the atlas image's own UV sub-rect.
      const mesh_piece piece = vis.shown.place(mesh->cell_piece(cell.cell_index));
      const view_2d draw = lv.facing_north();
      transform2d world =
          lv.view_transform(obj->draw_transform(), !mesh->flat_on_ground(), object_floor_offset(*obj));
      ImVec2 c1 = to_clip(world.apply(piece.p[0]));
      ImVec2 c2 = to_clip(world.apply(piece.p[1]));
      ImVec2 c3 = to_clip(world.apply(piece.p[2]));
      ImVec2 c4 = to_clip(world.apply(piece.p[3]));
      float uv_w = image->uv.max.x - image->uv.min.x;
      float uv_h = image->uv.max.y - image->uv.min.y;
      auto atlas_uv = [&](vec2 t) { return vec2{image->uv.min.x + uv_w * t.x, image->uv.min.y + uv_h * t.y}; };
      const vec2 t1 = atlas_uv(piece.uv[0]);
      const vec2 t2 = atlas_uv(piece.uv[1]);
      const vec2 t3 = atlas_uv(piece.uv[2]);
      const vec2 t4 = atlas_uv(piece.uv[3]);
      float u0 = std::min({t1.x, t2.x, t3.x, t4.x});
      float v0 = std::min({t1.y, t2.y, t3.y, t4.y});
      float u1 = std::max({t1.x, t2.x, t3.x, t4.x});
      float v1 = std::max({t1.y, t2.y, t3.y, t4.y});

      // "emissive" (spec/26_genie_app_and_demos G3), from the surface.
      const float emissive = vis.emissive;
      const float normal_x = vis.shown.mirrored ? -1.0f : 1.0f;
      const std::optional<float> judged_x = own_occluder_center(*obj, vis.shown.set ? vis.shown.size.x : mesh->width(), lv);

      if (lv.needs_upright()) {
        const vec2 corners[4] = {world.apply(piece.p[0]), world.apply(piece.p[1]), world.apply(piece.p[2]),
            world.apply(piece.p[3])};
        const vec2 uvs[4] = {t1, t2, t3, t4};
        geometry_vertex tmpl{};
        tmpl.emissive = emissive;
        tmpl.r = tint.r;
        tmpl.g = tint.g;
        tmpl.b = tint.b;
        tmpl.a = tint.a;
        tmpl.normal_x = normal_x;
        if (mesh->flat_on_ground())
          turn_normals(tmpl, lv.heading);
        append_perspective_quad(runs, geometry_batch_key{pipeline, std::move(textures), std::move(uniform_bytes)}, draw,
            !mesh->flat_on_ground(), sprite_backlight && mesh->receives_shadows(),
            world.apply(object_floor_offset(*obj)), corners, uvs, tmpl, judged_x);
        if (shadow_rec && lv.pitch != view_pitch::side)
          shadow_rec->cells.push_back(make_shadow_receiver(*mesh, cell.cell_index, world, obj, vec2{u0, v0},
              vec2{u1, v1}, albedo_tex, object_floor_offset(*obj), vis.shown));
        else if (shadow_rec && in_focus_row(lv, world.apply(object_floor_offset(*obj)), level_height))
          shadow_rec->cells.push_back(make_shadow_receiver(*mesh, cell.cell_index,
              shadow_plane_transform(lv, *obj, lv.lift), obj, vec2{u0, v0}, vec2{u1, v1}, albedo_tex,
              object_floor_offset(*obj), vis.shown));
        continue;
      }
      geometry_vertex verts[4] = {
          {c1.x, c1.y, t1.x, t1.y, emissive, tint.r, tint.g, tint.b, tint.a},
          {c2.x, c2.y, t2.x, t2.y, emissive, tint.r, tint.g, tint.b, tint.a},
          {c3.x, c3.y, t3.x, t3.y, emissive, tint.r, tint.g, tint.b, tint.a},
          {c4.x, c4.y, t4.x, t4.y, emissive, tint.r, tint.g, tint.b, tint.a},
      };
      for (geometry_vertex& vert : verts) {
        vert.normal_x = normal_x;
        if (mesh->flat_on_ground())
          turn_normals(vert, lv.heading);
      }
      // Upright sprites record where they stand, so the lighting pass can tell
      // whether a light is in front of or behind them (spec/33 section 3.6).
      if (sprite_backlight && mesh->receives_shadows() && !mesh->flat_on_ground()) {
        const float base_y = draw.to_clip(world.apply(object_floor_offset(*obj))).y;
        const float judged_clip_x = judged_x ? draw.to_clip({*judged_x, 0.0f}).x : 0.0f;
        for (geometry_vertex& vert : verts) {
          vert.height = (base_y - vert.y) * 0.5f * float(rh) / camera_zoom;
          vert.upright =
              judged_x ? upright_offset_code((vert.x - judged_clip_x) * 0.5f * float(rw) / camera_zoom) : 1.0f;
        }
      }
      append_geometry_quad(runs, geometry_batch_key{pipeline, std::move(textures), std::move(uniform_bytes)}, verts);
      if (shadow_rec && lv.pitch != view_pitch::side)
        shadow_rec->cells.push_back(make_shadow_receiver(*mesh, cell.cell_index, world, obj, vec2{u0, v0},
            vec2{u1, v1}, albedo_tex, object_floor_offset(*obj), vis.shown));
      else if (shadow_rec && in_focus_row(lv, world.apply(object_floor_offset(*obj)), level_height))
        shadow_rec->cells.push_back(make_shadow_receiver(*mesh, cell.cell_index,
            shadow_plane_transform(lv, *obj, lv.lift), obj, vec2{u0, v0}, vec2{u1, v1}, albedo_tex,
            object_floor_offset(*obj), vis.shown));
    }
  });

  if (measured) {
    monitor.set_layers(std::move(layer_counts));
    count(perf::counter_id::overdraw, stats.overdraw);
    count(perf::counter_id::textures_bound, static_cast<double>(stats.textures.size()));
    for (const std::vector<geometry_run>* list : {&runs, &overlay_runs}) {
      for (const geometry_run& run : *list) {
        count(perf::counter_id::vertices, static_cast<double>(run.vertices.size()));
        count(perf::counter_id::triangles, static_cast<double>(run.indices.size() / 3));
      }
    }
    for (const shadow_layer& layer_record : shadow_layers)
      count(perf::counter_id::shadow_casters, static_cast<double>(layer_record.casters.size()));
  }
  enter(perf::system_id::geometry_pass);
  count_pass(static_cast<double>(runs.size()));

  // One draw_gpu() call per run, in order -- see append_geometry_quad().
  draw_geometry_runs(*gpu, runs);

  gpu->end_gpu_pass();

  // Aux pass: the same runs, with motion/depth/mask (spec/34 DESIGN 3.5).
  gpu_target_group aux_targets = nullptr;
  if (g_aux) {
    g_aux = nullptr;
    aux_hist->transforms = std::move(aux_transforms_now);
    aux_hist->base_prev = base_view;
    aux_hist->has_prev = true;
    gpu_pass_desc aux_desc{rw, rh, /*color_count=*/2};
    aux_desc.target_id = reserve_post_target(*gpu, post_state_key, kPostTargetAux);
    aux_targets = gpu->begin_gpu_pass(aux_desc);
    size_t aux_draws = 0;
    gpu_pipeline_id aux_pipeline = gpu->create_gpu_pipeline(aux_pipeline_desc());
    std::optional<rect> aux_scissor;
    for (size_t ri = 0; ri < runs.size() && ri < aux.runs.size(); ++ri) {
      const std::vector<aux_vertex>& verts = aux.runs[ri];
      if (verts.empty() || runs[ri].key.textures.empty())
        continue;
      if (!geometry_batch_key::same_scissor(aux_scissor, runs[ri].key.scissor)) {
        aux_scissor = runs[ri].key.scissor;
        gpu->set_gpu_scissor(aux_scissor);
      }
      gpu->draw_gpu(aux_pipeline, verts.data(), static_cast<int>(verts.size()), runs[ri].indices.data(),
          static_cast<int>(runs[ri].indices.size()), {runs[ri].key.textures[0]});
      ++aux_draws;
    }
    count_pass(static_cast<double>(aux_draws));
    gpu->end_gpu_pass();
  }

  // Shadow pass (spec/33_2d_shadows/DESIGN.md): the mask the lighting pass
  // samples. Without a shadow light it is a cached 1x1 zero texture (no
  // shadow, no extra pass).
  ImTextureID shadow_mask_tex = gpu->create_solid_texture(0, 0, 0, 0);
  if (shadows_active) {
    shadow_pass_params sp;
    sp.width = rw;
    sp.height = rh;
    sp.scale = std::clamp(genie::config::get_as<float>("render.shadow_scale", 0.5f), 0.125f, 1.0f);
    sp.zoom = camera_zoom;
    sp.quality = shadow_quality_setting;
    sp.max_casters = genie::config::get_as<int32_t>("render.shadow_max_casters", 256);
    enter(perf::system_id::shadows);
    shadow_pass_result shadow_result = render_shadow_pass(*gpu, shadow_layers, shadow_lights, sp);
    count(perf::counter_id::render_passes, shadow_result.passes);
    // Stamps, erases and one draw per blur pass.
    count(perf::counter_id::draw_calls,
        shadow_result.stamps + shadow_result.erases + std::max(shadow_result.passes - 1, 0));
    if (shadow_result.rendered)
      shadow_mask_tex = shadow_result.mask;
  }


  enter(perf::system_id::lighting);
  count_pass(1);
  const gpu_target_format lit_format = post_plan.runs ? post_plan.scene_format : gpu_target_format::RGBA8;
  // Targets: lit, illumination (`light` input), sight.
  const int lit_count = sight_wanted ? 3 : post_plan.runs && post_plan.needs_light ? 2 : 1;
  gpu_pass_desc lit_desc{rw, rh, lit_count, lit_format};
  lit_desc.slot = view_slot;
  // With a chain the lit target is the state's own: a 2-target shape-keyed
  // group would be the G-buffer's.
  if (post_plan.runs)
    lit_desc.target_id = reserve_post_target(*gpu, post_state_key, kPostTargetLit);
  gpu_target_group lit_targets = gpu->begin_gpu_pass(lit_desc);

  gpu_pipeline_id lit_pipeline = gpu->create_gpu_pipeline(lighting_pipeline_desc(lit_format, lit_count));
  // The occlusion map, or an all-"no hit" texel when no light is occluded.
  const ImTextureID occlusion_binding = occlusion_tex ? occlusion_tex : gpu->create_solid_texture(255, 255, 255, 255);
  const ImTextureID window_binding = sight_window_tex ? sight_window_tex : gpu->create_solid_texture(0, 0, 0, 0);
  ImTextureID albedo_g = gpu->gpu_target_texture(gbuffer, 0);
  ImTextureID normal_g = gpu->gpu_target_texture(gbuffer, 1);
  ImTextureID facing_g = gpu->gpu_target_texture(gbuffer, 2);

  static constexpr fullscreen_vertex kFullscreenVerts[4] = {
      {-1.0f, -1.0f, 0.0f, 0.0f},
      {1.0f, -1.0f, 1.0f, 0.0f},
      {1.0f, 1.0f, 1.0f, 1.0f},
      {-1.0f, 1.0f, 0.0f, 1.0f},
  };
  static constexpr uint16_t kFullscreenIndices[6] = {0, 1, 2, 0, 2, 3};
  gpu->draw_gpu(lit_pipeline, kFullscreenVerts, 4, kFullscreenIndices, 6, {albedo_g, normal_g, shadow_mask_tex, facing_g, occlusion_binding, window_binding},
      &uniforms,
      sizeof(uniforms));

  gpu->end_gpu_pass();

  if (gs.event_manager && !g_offscreen)
    gs.event_manager->dispatch({"scene_rendered"_key});

  // Layers drawn after post-processing: their own G-buffer and lighting
  // pass, laid over the chain's result by its present pass (DESIGN 3.9).
  ImTextureID overlay_lit{};
  if (post_plan.runs && !overlay_runs.empty()) {
    gpu_pass_desc overlay_desc{rw, rh, /*color_count=*/3};
    overlay_desc.target_id = reserve_post_target(*gpu, post_state_key, kPostTargetOverlayGbuffer);
    gpu_target_group overlay_gbuffer = gpu->begin_gpu_pass(overlay_desc);
    draw_geometry_runs(*gpu, overlay_runs);
    gpu->end_gpu_pass();
    gpu_pass_desc overlay_lit_desc{rw, rh, /*color_count=*/1};
    overlay_lit_desc.target_id = reserve_post_target(*gpu, post_state_key, kPostTargetOverlayLit);
    gpu_target_group overlay_lit_group = gpu->begin_gpu_pass(overlay_lit_desc);
    gpu->draw_gpu(gpu->create_gpu_pipeline(lighting_pipeline_desc()), kFullscreenVerts, 4, kFullscreenIndices, 6,
        {gpu->gpu_target_texture(overlay_gbuffer, 0), gpu->gpu_target_texture(overlay_gbuffer, 1),
            gpu->create_solid_texture(0, 0, 0, 0), gpu->gpu_target_texture(overlay_gbuffer, 2), occlusion_binding,
            window_binding},
        &uniforms, sizeof(uniforms));
    gpu->end_gpu_pass();
    count_pass(static_cast<double>(overlay_runs.size()));
    count_pass(1);
    overlay_lit = gpu->gpu_target_texture(overlay_lit_group, 0);
  }

  // Post-processing chain (spec/34_post_processing/DESIGN.md section 4).
  gpu_target_group final_group = lit_targets;
  ImTextureID post_tex{};
  if (post_plan.runs) {
    enter(perf::system_id::post);
    post_frame_inputs in;
    in.overlay_lit = overlay_lit;
    in.lit = gpu->gpu_target_texture(lit_targets, 0);
    in.albedo = gpu->gpu_target_texture(gbuffer, 0);
    in.normal = gpu->gpu_target_texture(gbuffer, 1);
    if (lit_count >= 2)
      in.light = gpu->gpu_target_texture(lit_targets, 1);
    if (lit_count == 3)
      in.sight = gpu->gpu_target_texture(lit_targets, 2);
    if (aux_targets) {
      in.aux_motion = gpu->gpu_target_texture(aux_targets, 0);
      in.aux_mask = gpu->gpu_target_texture(aux_targets, 1);
    }
    in.clears = game_cam.clears;
    in.background = {game_cam.background.x, game_cam.background.y, game_cam.background.z, game_cam.background.w};
    in.exposure = game_cam.exposure;
    in.tint = {game_cam.filter_gamma.x, game_cam.filter_gamma.y, game_cam.filter_gamma.z};
    in.tone = game_cam.component ? game_cam.component->tone_mapper() : post::tonemapper::None;
    in.viewport_width = width;
    in.viewport_height = height;
    in.upscale_nearest = game_cam.component ? game_cam.component->upscale_nearest() : true;
    const float ortho = game_cam.component ? game_cam.component->orthographic_size() : 360.0f;
    in.camera = {camera_x, camera_y, camera_zoom, ortho};
    if (game_cam.component) {
      const vec2 range = game_cam.component->distance_range();
      in.distance_range = {range.x, range.y};
    }
    const ImVec2 origin = ImGui::GetCursorScreenPos();
    const ImVec2 mouse = ImGui::GetMousePos();
    if (ImGui::IsMousePosValid()) {
      const float u = (mouse.x - origin.x) / float(width);
      const float v = (mouse.y - origin.y) / float(height);
      const float buttons = (ImGui::IsMouseDown(0) ? 1.0f : 0.0f) + (ImGui::IsMouseDown(1) ? 2.0f : 0.0f) +
          (ImGui::IsMouseDown(2) ? 4.0f : 0.0f);
      const bool inside = u >= 0.0f && v >= 0.0f && u <= 1.0f && v <= 1.0f;
      in.pointer = {u, v, buttons, inside ? 1.0f : 0.0f};
    }
    for (int32_t li = 0; li < uniforms.light_count; ++li) {
      const gpu_light_uniform& l = uniforms.lights[li];
      in.lights.push_back({(l.pos_x - camera_x) * camera_zoom / float(rw) + 0.5f,
          (l.pos_y - camera_y) * camera_zoom / float(rh) + 0.5f, l.range * camera_zoom / float(rh),
          static_cast<float>(l.light_type), l.color_r * l.intensity, l.color_g * l.intensity,
          l.color_b * l.intensity, 0.0f});
    }
    in.time_seconds = current_time_seconds();
    in.frame_index = gpu->frames_presented();
    if (g_offscreen && g_offscreen->view->fixed_inputs) {
      const offscreen_inputs& fixed = *g_offscreen->view->fixed_inputs;
      in.time_seconds = fixed.time;
      in.shader_frame = fixed.frame;
      in.pointer = fixed.pointer;
    }
    auto resolve_post_texture = [&](const std::string& path) -> ImTextureID {
      auto full = wish::file_service::resolve_or_fetch(
          path, s.resource_dir, s.allow_absolute_paths, s.allow_url_fetch, image_extensions());
      return full.empty() ? ImTextureID{} : r.get_or_load_texture(full.string(), s.resource_dir, &s.embedded_crc32s);
    };
    post_frame_result post = run_post_chain(*gpu, post_state_key, post_generation, post_plan, in, resolve_post_texture);
    release_idle_post_states(*gpu, in.frame_index);
    final_group = post.group;
    count(perf::counter_id::post_passes, post.passes_run);
    count(perf::counter_id::render_passes, post.passes_run);
    count(perf::counter_id::draw_calls, post.passes_run);
    post_tex = post.texture;
    if (g_offscreen && g_offscreen->view->report) {
      offscreen_report& report = *g_offscreen->view->report;
      report.effects_run = post.effects_run;
      report.effects_failed = post.effects_failed;
      if (post.effects_failed > 0)
        report.error = post.error;
    }
    if (gs.event_manager && !g_offscreen)
      gs.event_manager->dispatch({"post_processed"_key});
  }

  // Offscreen capture (render_scene_offscreen()): read the final image back
  // and skip the window composite and every overlay.
  if (g_offscreen) {
    const offscreen_view& view = *g_offscreen->view;
    if (view.output_id) {
      const gpu_target_group copy =
          copy_to_target(*gpu, gpu->gpu_target_texture(final_group, 0), view.output_id, width, height);
      if (view.report)
        view.report->texture = gpu->gpu_target_texture(copy, 0);
    }
    g_offscreen->done = !view.readback || gpu->read_gpu_target(final_group, 0, *g_offscreen->rgba);
    return;
  }

  // Debug view (editor_manager::viewport_debug_view, spec/09_editor/DESIGN.md):
  // "Color buffer" skips the lighting pass's result and composites the
  // geometry pass's albedo target instead -- gbuffer's textures are still
  // valid to sample here (its own render pass already ended above). "Normal
  // buffer" is the lighting pass itself in its normal-decoding mode
  // (gpu_lighting_uniforms::debug_view), since the normal target is packed
  // (spec/28_unified_deferred_rendering/DESIGN.md section 3.2).
  enter(perf::system_id::overlays);
  ImTextureID composite_tex = gpu->gpu_target_texture(lit_targets, 0);
  if (debug_view == viewport_debug_view::color_buffer)
    composite_tex = gpu->gpu_target_texture(gbuffer, 0);
  float gamma = node.get_as<float>("gamma"_key, 1.0f);
  ImVec4 tint_col = game_cam.found ? game_cam.tint : ImVec4(gamma, gamma, gamma, 1.0f);
  if (post_plan.runs) {
    // The chain's resolve applied the camera's tint (spec/34 DESIGN 3.4).
    composite_tex = post_tex;
    tint_col = ImVec4(1, 1, 1, 1);
  }
  // Every backend's passes leave the screen's top row at v=0 (see to_clip()
  // above), the same top-to-bottom order ImGui's Image expects -- no UV flip
  // needed here.
#ifndef GENIE_PLAYER_ONLY
  // The scenes around this one in its world (docs/worlds.md): those that
  // overlap it go behind, where the composite is transparent.
  const bool world_view = !game_view && !g_offscreen && gs.editor_manager && gs.editor_manager->show_world();
  if (world_view) {
    view_2d at_cursor = display_view;
    at_cursor.origin = to_vec(ImGui::GetCursorScreenPos());
    render_world_neighbours(r, s, *sc, at_cursor, /*behind=*/true, ImGui::GetWindowDrawList());
  }
#endif // GENIE_PLAYER_ONLY
  ImGui::ImageWithBg(
      composite_tex, ImVec2(float(width), float(height)), ImVec2(0, 0), ImVec2(1, 1), ImVec4(0, 0, 0, 0), tint_col);
  if (game_view) {
    gs.game_view_width.store(int32_t(ImGui::GetItemRectMax().x - ImGui::GetItemRectMin().x));
    gs.game_view_height.store(int32_t(ImGui::GetItemRectMax().y - ImGui::GetItemRectMin().y));
  }
  // The player's overlay menu bar (F12, game_shell) spans the whole window
  // and is exactly one menu bar tall. wish windows are sized by fields; the
  // renderer knows both numbers and writes them (only on change). ImGui's
  // minimum window height would otherwise leave an empty strip below it.
  if (game_view && gs.player_window) {
    // The game window covers the whole window (it is not a dock tile).
    const ImVec2 size = ImGui::GetMainViewport()->Size;
    auto& window = *gs.player_window;
    if (window.get_as<int32_t>("width"_key, 0) != int32_t(size.x))
      window["width"_key] = int32_t(size.x);
    if (window.get_as<int32_t>("height"_key, 0) != int32_t(size.y))
      window["height"_key] = int32_t(size.y);
  }
#ifndef GENIE_PLAYER_ONLY
  if (game_view && gs.overlay_bar) {
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowMinSize.y = 1.0f;
    const int32_t bar_w = int32_t(ImGui::GetMainViewport()->Size.x);
    const int32_t bar_h = int32_t(std::ceil(ImGui::GetFrameHeight() + 2.0f * style.WindowBorderSize));
    auto& bar = *gs.overlay_bar;
    if (bar.get_as<int32_t>("width"_key, 0) != bar_w)
      bar["width"_key] = bar_w;
    if (bar.get_as<int32_t>("height"_key, 0) != bar_h)
      bar["height"_key] = bar_h;
  }
  // The overlay darkens the whole game window so the mode is obvious.
  if (game_view && gs.input_manager && gs.input_manager->captured()) {
    const ImVec2 pos = ImGui::GetWindowPos();
    const ImVec2 size = ImGui::GetWindowSize();
    ImGui::GetWindowDrawList()->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), IM_COL32(0, 0, 0, 150));
  }

#endif // GENIE_PLAYER_ONLY
  // Grid + wireframe overlays, drawn on the window draw list right after
  // the composite (see their own doc comments).
  const view_2d screen_view = on_item(display_view);
#ifndef GENIE_PLAYER_ONLY
  // The last Scene view clicked or zoomed is the one the menus act on.
  if (!game_view && gs.editor_manager && scene_view != gs.editor_manager->active_view() && ImGui::IsItemHovered()) {
    const ImGuiIO& io = ImGui::GetIO();
    const bool clicked = io.MouseClicked[ImGuiMouseButton_Left] || io.MouseClicked[ImGuiMouseButton_Right] ||
        io.MouseClicked[ImGuiMouseButton_Middle];
    if ((clicked || (io.MouseWheel != 0.0f && !ImGui::IsAnyMouseDown())) && gs.editor_manager->set_active_view(scene_view))
      gs.editor_manager->notify_view_changed();
  }
  const bool active_view = game_view || !gs.editor_manager || scene_view == gs.editor_manager->active_view();
#else
  constexpr bool active_view = true;
#endif
  // Where this view is in the window, for screenshots (frame_capture.hpp).
  // Not marked when nothing of it shows (a tab behind another).
  if (active_view && ImGui::IsItemVisible())
    gpu->mark_view_region(game_view ? captured_view::game : captured_view::scene, window_region(screen_view));
#ifndef GENIE_PLAYER_ONLY
  if (!game_view && gs.editor_manager && active_view) {
    // Publish what the Scene view shows so an agent can resolve "here"
    // (spec/32_sketch_layer DESIGN 8, get_selection).
    viewport_state vs;
    vs.valid = true;
    vs.scene_name = scene_key;
    vs.center = screen_view.camera;
    vs.zoom = screen_view.zoom;
    vs.visible = screen_view.visible_rect();
    vs.direction = quarter_heading(screen_view.heading);
    const ImVec2 mouse = ImGui::GetMousePos();
    const ImVec2 item_min = ImGui::GetItemRectMin();
    const ImVec2 item_max = ImGui::GetItemRectMax();
    if (ImGui::IsMousePosValid() && mouse.x >= item_min.x && mouse.y >= item_min.y && mouse.x <= item_max.x &&
        mouse.y <= item_max.y && screen_view.zoom != 0.0f) {
      vs.has_cursor = true;
      vs.cursor_world = screen_view.to_world({mouse.x, mouse.y});
    }
    gs.editor_manager->set_viewport_state(vs);
  }
  if (world_view)
    render_world_neighbours(r, s, *sc, screen_view, /*behind=*/false, ImGui::GetWindowDrawList());
  // In 3D, and from the side, the grid lies on the plane being edited.
  const bool side_view = screen_view.pitch == view_pitch::side;
  const bool in_3d = !game_view && gs.editor_manager && gs.editor_manager->view_perspective(scene_view);
  if (in_3d || (!game_view && gs.editor_manager && side_view)) {
    auto& mut_gs = const_cast<context&>(gs);
    const edit_plane plane = make_edit_plane(mut_gs, *sc, scene_key, screen_view);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), true);
    if (in_3d || gs.editor_manager->show_grid() ||
        (gs.editor_manager->show_tile_grid() && selected_tilemap(mut_gs)))
      draw_plane_grid(dl, plane);
    draw_plane_cursor(dl, plane);
    dl->PopClipRect();
  } else if (debug_tools && gs.editor_manager->show_grid()) {
    render_grid_overlay(grid_view(const_cast<context&>(gs), scene_key, screen_view));
  }
  if (world_view)
    render_world_bounds(s, *sc, screen_view, ImGui::GetWindowDrawList());
  if (debug_tools && debug_view == viewport_debug_view::wireframe)
    render_wireframe_overlay(*sc, screen_view);
  if (debug_tools && gs.editor_manager->show_nav_overlay())
    render_nav_overlay(gs, *sc, screen_view);
  if (debug_tools && gs.editor_manager->show_physics_overlay())
    render_physics_overlay(*sc, screen_view, gs.asset_manager.get());

#endif // GENIE_PLAYER_ONLY
  // Input/coroutines/physics/nav/audio are ticked once per frame by
  // update_session(), not here: this draw walk always reflects whatever
  // state the most recent update_session() call left the scene in.

#ifndef GENIE_PLAYER_ONLY
  if (!game_view && gs.editor_manager && gs.editor_manager->show_sketch())
    render_sketch_overlay(*sc, screen_view, gs.editor_manager->sketch_inactive_alpha());
#endif // GENIE_PLAYER_ONLY
  const bool ui_consumed = game_view && route_ui_input(s, screen_view, *sc);
  publish_pointer_events(node, s, screen_view, *sc, ui_consumed);
#ifndef GENIE_PLAYER_ONLY
  if (game_view)
    return;
  if (gs.editor_manager && gs.editor_manager->sketch_mode()) {
    // Sketch mode: the sketch tools own the Scene view (no object picking,
    // gizmo or tile painting). Their state is the editor's, so only the
    // active view runs them.
    if (active_view)
      draw_and_handle_sketch_tool(node, s, screen_view);
    return;
  }
  handle_view_direction_keys(gs, scene_view);
  draw_view_compass(screen_view);
  if (debug_tools && gs.editor_manager->show_side_walls())
    render_side_walls(*sc, screen_view);
  // Ramps look like floors in a flat top view: mark their slope.
  if (!gs.editor_manager->view_perspective(scene_view) && screen_view.pitch == view_pitch::top)
    render_ramp_arrows(*sc, screen_view);
  render_viewport_icons(r, s, screen_view, *sc);
  render_selection_outline(s, screen_view, *sc);

  // Its grid and ghosts reach past the view: keep them off the toolbar.
  ImGui::PushClipRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), true);
  draw_and_handle_tile_tool(r, node, s, screen_view, scene_view);
  if (gs.editor_manager) {
    auto& mut_gs = const_cast<context&>(gs);
    share_tile_guides(ImGui::GetWindowDrawList(), mut_gs, make_edit_plane(mut_gs, *sc, scene_key, screen_view), scene_view,
        ImGui::IsItemHovered());
  }
  ImGui::PopClipRect();
  draw_and_handle_gizmo(node, s, screen_view, *sc, scene_key);
  handle_prefab_drop(s, screen_view, scene_key);
#endif // GENIE_PLAYER_ONLY
}

#else // !(GENIE_SDL3_GPU_ENABLED || GENIE_SDL3_GL_ENABLED)

// With neither GPU backend compiled in, no backend can ever implement
// deferred_capable_renderer, so this reproduces the same reserve-space
// no-op contract directly rather than pulling in genie_shaders.hpp/
// gl_gbuffer_shaders.hpp -- keeps glslc off the default build's dependency
// list entirely (spec/07_rendering/DESIGN.md's "Deferred pipeline" section).
void render_viewport_deferred(wish::imgui_renderer&, const wish::ui_element& node, const wish::context&) {
  auto [width, height] = resolve_viewport_size(node);
  if (width > 0 && height > 0)
    ImGui::Dummy(ImVec2(float(width), float(height)));
}

#endif // GENIE_SDL3_GPU_ENABLED || GENIE_SDL3_GL_ENABLED

} // namespace bdg::genie

#endif // WISH_IMGUI_ENABLED
