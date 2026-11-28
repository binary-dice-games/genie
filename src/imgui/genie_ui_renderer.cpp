// MIT License © 2026 Binary Dice Games
/// @file genie_ui_renderer.cpp
/// @brief Implements render_viewport() (spec/07_rendering/DESIGN.md's "Forward
///        pipeline" and "Deferred pipeline" sections).
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/imgui/image_pivot_sync.hpp"

#ifdef WISH_IMGUI_ENABLED

#include "src/animation/animation_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/assets/font_asset.hpp"
#include "src/assets/material_asset.hpp"
#include "src/assets/shader_asset.hpp"
#include "src/assets/texture_asset.hpp"
#include "src/audio/audio_manager.hpp"
#include "src/editor/editor_command.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/scene_path.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/math/view_2d.hpp"
#include "src/particle/particle_emitter_component.hpp"
#include "src/particle/particle_manager.hpp"
#include "src/render/deferred_renderer.hpp"
#include "src/render/web_input_source.hpp"
#include "src/scene/animated_mesh_component.hpp"
#include "src/scene/component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/camera_component.hpp"
#include "src/scene/light_component.hpp"
#include "src/scene/material_component.hpp"
#include "src/scene/mesh_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/sort_order.hpp"
#include "src/scene/text_component.hpp"
#include "src/scene/video_component.hpp"
#include "src/server/genie_context.hpp"

#ifdef GENIE_VIDEO_ENABLED
#include "src/video/video_manager.hpp"
#endif

#include "src/bison/bison_object.hpp"

#include <context/file_service.hpp>

#include <imgui.h>
#include <stb_image.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstddef>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <limits>
#include <unordered_map>
#include <vector>

#ifdef GENIE_SDL3_GPU_ENABLED
#include "src/imgui/genie_shaders.hpp"
#endif
#ifdef GENIE_WEB_DEFERRED_ENABLED
#include "src/render/web_gbuffer_shaders.hpp"
#endif
#ifdef GENIE_SDL3_GL_ENABLED
#include "src/render/gl_gbuffer_shaders.hpp"
#endif

namespace bdg::genie {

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
  ImTextureID id = r.get_or_load_texture(full_path.string(), s.resource_dir, &s.embedded_crc32s);
  if (id) {
    // Pixel-art atlases ("filter": "nearest") are point-sampled wherever
    // the renderer draws this page (deferred_capable_renderer::set_texture_filter()).
    if (auto* gpu = dynamic_cast<deferred_capable_renderer*>(&r))
      gpu->set_texture_filter(id, atlas.filter());
  }
  atlas.set_cached_page_texture(channel, page_index, id);
  return id;
}

/// @brief A material's fully resolved atlas image: the GPU handle for each
///        present channel's page (0 if that channel is unused anywhere in
///        the atlas -- callers substitute the usual flat-normal/zero-depth
///        placeholder, same as an unset `normal_texture`/`depth_texture`
///        did before this material system's atlas refactor) plus the
///        normalized UV sub-rect every channel shares.
struct resolved_material_image {
  ImTextureID albedo = ImTextureID{};
  ImTextureID normal = ImTextureID{};
  ImTextureID depth = ImTextureID{};
  rect uv{};
};

/// @brief Resolves @p mat's `"image"` reference end to end: the referenced
///        `atlas_asset` (via `material_asset::resolved_atlas()`), the named
///        logical image's page/UV rect within it, and each present
///        channel's page texture. Shared by both `render_viewport_forward()`
///        and `render_viewport_deferred()`'s per-cell loops -- only what
///        each does with the result differs.
/// @return `std::nullopt` if `"image"` is empty/malformed, the atlas
///         doesn't resolve, the atlas has no image with that name, or the
///         albedo page itself fails to load.
std::optional<resolved_material_image> resolve_material_image(
    wish::imgui_renderer& r, material_asset& mat, asset_manager& am, const wish::context& s) {
  atlas_asset* atlas = mat.resolved_atlas(am);
  if (!atlas)
    return std::nullopt;
  auto entry = atlas->find_image(mat.image_name());
  if (!entry)
    return std::nullopt;

  const std::string atlas_path = mat.atlas_path();
  resolved_material_image result;
  result.uv = entry->uv;
  result.albedo = resolve_atlas_page_texture(r, *atlas, atlas_path, atlas_channel::Albedo, entry->page, s);
  if (!result.albedo)
    return std::nullopt;
  if (atlas->page_count(atlas_channel::Normal) > 0)
    result.normal = resolve_atlas_page_texture(r, *atlas, atlas_path, atlas_channel::Normal, entry->page, s);
  if (atlas->page_count(atlas_channel::Depth) > 0)
    result.depth = resolve_atlas_page_texture(r, *atlas, atlas_path, atlas_channel::Depth, entry->page, s);
  return result;
}

/// @brief Resolves @p anim's currently-playing frame end to end: the
///        referenced `atlas_asset` (`animated_mesh_component::
///        resolved_atlas()`), @p anim_mgr's cached current frame's page/UV
///        rect within it, and the albedo page texture -- mirrors
///        `resolve_material_image()`'s exact shape and is shared the same
///        way between both render paths. Unlike `resolve_material_image()`,
///        `normal`/`depth` are always left unset: an animated mesh has no
///        material/shader-system integration (spec/14_animation/DESIGN.md's
///        "Rendering integration & scope" section), so callers fall back to the
///        same flat-normal/zero-depth placeholder an unset
///        `normal_texture`/`depth_texture` already used.
/// @return `std::nullopt` if the atlas doesn't resolve, `animation_manager`
///         has no current frame recorded for @p object_id (not yet ticked,
///         or no animation selected/resolved), or the frame's albedo page
///         fails to load.
std::optional<resolved_material_image> resolve_animated_mesh_image(wish::imgui_renderer& r,
    animated_mesh_component& anim, animation_manager& anim_mgr, key_t object_id, asset_manager& am,
    const wish::context& s) {
  atlas_asset* atlas = anim.resolved_atlas(am);
  if (!atlas)
    return std::nullopt;
  std::string frame_name = anim_mgr.current_frame_image_name(object_id);
  if (frame_name.empty())
    return std::nullopt;
  auto entry = atlas->find_image(frame_name);
  if (!entry)
    return std::nullopt;

  const std::string atlas_path = anim.atlas_path();
  resolved_material_image result;
  result.uv = entry->uv;
  result.albedo = resolve_atlas_page_texture(r, *atlas, atlas_path, atlas_channel::Albedo, entry->page, s);
  if (!result.albedo)
    return std::nullopt;
  return result;
}

/// @brief Resolves @p emitter's atlas image named @p image_name -- mirrors
///        `resolve_animated_mesh_image()`'s shape, minus the
///        `animation_manager` indirection. @p image_name is an explicit
///        parameter (not always `emitter.base_name()`) because milestone (c)
///        resolves a *different* frame per particle when `"sprite_animation"`/
///        `"frame_curve"` are set (`particle_manager::particle_draw_info::
///        sprite_frame_name`, each live particle's own current age evaluated
///        against the emitter's shared `frame_curve`) -- callers pass that
///        per-particle name when non-empty, or `emitter.base_name()` as the
///        milestones (a)/(b) fallback otherwise.
/// @return `std::nullopt` if @p image_name is empty/malformed, the atlas
///         doesn't resolve, the atlas has no image with that name, or the
///         albedo page itself fails to load.
std::optional<resolved_material_image> resolve_particle_image(wish::imgui_renderer& r,
    particle_emitter_component& emitter, const std::string& image_name, asset_manager& am, const wish::context& s) {
  atlas_asset* atlas = emitter.resolved_atlas(am);
  if (!atlas)
    return std::nullopt;
  auto entry = atlas->find_image(image_name);
  if (!entry)
    return std::nullopt;

  const std::string atlas_path = emitter.atlas_path();
  resolved_material_image result;
  result.uv = entry->uv;
  result.albedo = resolve_atlas_page_texture(r, *atlas, atlas_path, atlas_channel::Albedo, entry->page, s);
  if (!result.albedo)
    return std::nullopt;
  return result;
}

#ifdef GENIE_VIDEO_ENABLED
/// @brief Creates (once, via `create_dynamic_texture()`) and updates (every
///        call, via `update_dynamic_texture()`) the GPU texture backing
///        @p object_id's @p channel -- the shared plumbing
///        `resolve_video_image()` uses for each of its up to three channels
///        (albedo always; normal/depth only when @p pixels is non-null,
///        i.e. the track's `"channel_layout"` is `"Grid2x2"_key`).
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
    video_mgr.set_cached_gpu_texture(object_id, channel, handle);
  }
  gpu.update_dynamic_texture(handle, pixels);
  return gpu.dynamic_texture_handle(handle);
}

/// @brief Resolves @p object_id's currently-decoded video frame
///        (`video_manager::current_frame()`) into up to three live GPU
///        textures (albedo always; normal/depth only when the track's
///        `"channel_layout"` is `"Grid2x2"_key`, spec/16_video/DESIGN.md's
///        "Packed-channel compositing" section) via
///        `resolve_video_channel_texture()` -- mirrors
///        `resolve_animated_mesh_image()`'s shape, but the "atlas page" this
///        pulls from is runtime-decoded rather than baked, and (unlike an
///        animated mesh) a video genuinely can supply its own normal/depth
///        channels, the same trio `resolve_material_image()` resolves from a
///        baked atlas. Takes precedence over both `AnimatedMeshComponent` and
///        `MaterialComponent` when present (spec/16_video/DESIGN.md's
///        "`video_asset` + `video_component`" section) -- an object with more
///        than one image-producing component is unusual but not rejected; the
///        video always wins.
/// @return `std::nullopt` if @p gpu is null (the active renderer backend
///         doesn't implement `deferred_capable_renderer` -- video only
///         renders on genie's own `sdl3_gpu`/`web_deferred` backends, never
///         wish's plain `sdl3`/`web` ones), `video_manager` has no decoded
///         frame yet for @p object_id, or the albedo texture handle hasn't
///         resolved to a real `ImTextureID` yet this frame (the same
///         "not ready, skip" contract `resolve_texture()`/`resolve_font()`
///         use).
std::optional<resolved_material_image> resolve_video_image(
    deferred_capable_renderer* gpu, video_manager& video_mgr, key_t object_id) {
  if (!gpu)
    return std::nullopt;
  video_manager::frame_view frame = video_mgr.current_frame(object_id);
  if (!frame.rgba_pixels)
    return std::nullopt;

  resolved_material_image result;
  result.uv = rect{{0.0f, 0.0f}, {1.0f, 1.0f}};
  result.albedo = resolve_video_channel_texture(*gpu, video_mgr, object_id, video_manager::texture_channel::Albedo,
      frame.rgba_pixels, frame.width, frame.height);
  if (!result.albedo)
    return std::nullopt;
  result.normal = resolve_video_channel_texture(*gpu, video_mgr, object_id, video_manager::texture_channel::Normal,
      frame.normal_pixels, frame.width, frame.height);
  result.depth = resolve_video_channel_texture(*gpu, video_mgr, object_id, video_manager::texture_channel::Depth,
      frame.depth_pixels, frame.width, frame.height);
  return result;
}
#endif // GENIE_VIDEO_ENABLED

/// @brief One forward-path quad's fully computed draw data, accumulated
///        per-layer so the layer's quads can be sorted by texture before
///        being emitted (see `render_viewport_forward()`'s per-layer
///        batching comment).
struct forward_quad_draw {
  ImTextureID tex;
  ImVec2 p1, p2, p3, p4;
  ImVec2 uv1, uv2, uv3, uv4;
  ImU32 tint;
  // PoseComponent::"depth" (0 if the object has none) -- milestone (f)'s
  // primary sort key, ahead of texture (see render_viewport_forward()'s
  // sort comment). The forward path already alpha-blends correctly via
  // ImDrawList's own compositing; this only adds correct back-to-front
  // *ordering* for overlapping transparent quads (particles, in practice --
  // opaque mesh quads don't care about draw order within one layer, same as
  // before this field existed).
  float depth = 0.0f;
  // Point-sample this quad's texture (deferred_capable_renderer::filter_of()).
  bool nearest = false;
};

/// @brief Appends one `forward_quad_draw` per live particle of every
///        `ParticleEmitterComponent` in @p lyr's subtree into @p layer_quads,
///        so they get swept up by `render_viewport_forward()`'s existing
///        per-layer texture sort/emit right alongside ordinary mesh quads --
///        milestone (a)'s "reuse existing opaque batching" rendering
///        strategy (see `spec/19_particles/DESIGN.md`). Unlike a
///        `MeshComponent`, one emitter can produce many quads (one per live
///        particle), so this walks @p lyr's own component index
///        (`layer::for_each_component()`, `spec/04_scene_graph/DESIGN.md`'s
///        "Component index" section) rather than `lyr.query()` -- no quad-tree
///        entry exists per particle.
///
///        Resolves the atlas image **per particle**, not once per emitter,
///        as of milestone (c): each live particle carries its own
///        `sprite_frame_name` (empty unless `"sprite_animation"`/
///        `"frame_curve"` are set), which can differ particle to particle
///        since each has its own age -- see `resolve_particle_image()`'s
///        doc comment.
/// @param view  @p lyr's own view (`layer_view()`), the same one
///              `render_viewport_forward()` draws the layer's mesh quads with.
/// @brief One emitter's part of `append_particle_quads_forward()` (below):
///        appends a quad per live particle of @p emitter, owned by @p obj.
void append_emitter_quads_forward(wish::imgui_renderer& r, object& obj, particle_emitter_component& emitter,
    asset_manager& am, const wish::context& s, particle_manager& pm, const view_2d& view,
    std::vector<forward_quad_draw>& layer_quads) {
  const rect camera_rect = view.visible_rect();
  auto to_screen = [&](vec2 world) {
    vec2 p = view.to_screen(world);
    return ImVec2(p.x, p.y);
  };
  auto* pose_comp = dynamic_cast<pose_component*>(obj.find_component("PoseComponent"_key));
  float base_depth = pose_comp ? pose_comp->depth() : 0.0f;
  key_t id = obj.id();
  pm.for_each_live_particle(id, [&](const particle_manager::particle_draw_info& p) {
    std::string image_name = p.sprite_frame_name.empty() ? emitter.base_name() : p.sprite_frame_name;
    auto image = resolve_particle_image(r, emitter, image_name, am, s);
    if (!image)
      return;

    float half = p.size * 0.5f;
    rect world_rect{{p.world_position.x - half, p.world_position.y - half},
        {p.world_position.x + half, p.world_position.y + half}};
    // Camera-rect AABB cull, mirroring the quad-tree's own culling for
    // ordinary mesh cells -- particles have no spatial index of their
    // own to query, so this per-particle check is the direct substitute.
    if (world_rect.max.x < camera_rect.min.x || world_rect.min.x > camera_rect.max.x ||
        world_rect.max.y < camera_rect.min.y || world_rect.min.y > camera_rect.max.y)
      return;

    ImVec2 p1 = to_screen({world_rect.min.x, world_rect.min.y});
    ImVec2 p2 = to_screen({world_rect.max.x, world_rect.min.y});
    ImVec2 p3 = to_screen({world_rect.max.x, world_rect.max.y});
    ImVec2 p4 = to_screen({world_rect.min.x, world_rect.max.y});
    ImVec2 uv1(image->uv.min.x, image->uv.min.y);
    ImVec2 uv2(image->uv.max.x, image->uv.min.y);
    ImVec2 uv3(image->uv.max.x, image->uv.max.y);
    ImVec2 uv4(image->uv.min.x, image->uv.max.y);
    ImU32 tint = ImGui::ColorConvertFloat4ToU32(ImVec4(p.tint.r, p.tint.g, p.tint.b, p.tint.a));

    layer_quads.push_back({image->albedo, p1, p2, p3, p4, uv1, uv2, uv3, uv4, tint, base_depth});
  });
}

/// @brief Every emitter of @p lyr through `append_emitter_quads_forward()`
///        (the behaviour documented above), for a `Depth`-mode layer; a
///        sorted layer draws each emitter at its place in `sort_cells()`
///        order instead.
void append_particle_quads_forward(wish::imgui_renderer& r, layer& lyr, asset_manager& am, const wish::context& s,
    particle_manager& pm, const view_2d& view, std::vector<forward_quad_draw>& layer_quads) {
  lyr.for_each_component<particle_emitter_component>(
      "ParticleEmitterComponent"_key, [&](object& obj, particle_emitter_component& emitter) {
        append_emitter_quads_forward(r, obj, emitter, am, s, pm, view, layer_quads);
      });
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

/// @brief Resolves and loads @p fa's font if it isn't already cached on the
///        instance, mirroring `resolve_texture()`'s exact shape. A null
///        return means "not ready this frame" -- the first call for a new
///        (path, size) pair on any backend schedules the load and returns
///        null; the caller must skip drawing that frame, same as
///        `resolve_texture()`'s `if (!quad_tex) continue;` convention.
ImFont* resolve_font(wish::imgui_renderer& r, font_asset& fa, const wish::context& s) {
  if (fa.font())
    return fa.font();
  auto path = fa.get_as<std::string>("path"_key, "");
  if (path.empty())
    return nullptr;
  auto full_path = wish::file_service::resolve_or_fetch(
      path, s.resource_dir, s.allow_absolute_paths, s.allow_url_fetch, font_extensions());
  if (full_path.empty())
    return nullptr;
  ImFont* font = r.get_or_load_font(full_path.string(), fa.get_as<float>("size"_key, 16.0f));
  if (font)
    fa.set_font(font);
  return font;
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
view_2d object_view(const view_2d& base, object& obj) {
  layer* lyr = owning_layer_of(obj);
  return lyr ? layer_view(base, *lyr) : base;
}

/// @brief Which drag (a specific gizmo handle, or a camera pan/zoom) is in
///        progress, if any.
enum class gizmo_handle {
  none,
  move_x,
  move_y,
  move_free,
  rotate,
  scale_x,
  scale_y,
  scale_free,
  camera_pan,
  camera_zoom,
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
  /// World position under the cursor at the moment the drag began.
  vec2 start_mouse_world{};
  /// The object's world position at the moment the drag began (the gizmo's
  /// pivot for move/rotate/scale).
  vec2 pivot_world{};
  /// Cached at drag start (not re-read every frame) so a moving parent
  /// mid-drag can't change the local<->world conversion out from under an
  /// in-progress move -- an accepted simplification, see
  /// spec/09_editor/DESIGN.md's "Transform gizmo" section.
  transform2d parent_world{};
  /// World-space direction of the axis being dragged (move_x/scale_x use
  /// the object's world +X; move_y/scale_y use world +Y; unused for the
  /// free/rotate handles).
  vec2 axis_dir_world{1.0f, 0.0f};
  float start_position_x = 0.0f;
  float start_position_y = 0.0f;
  float start_rotation = 0.0f;
  float start_scale_x = 1.0f;
  float start_scale_y = 1.0f;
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

void draw_move_or_scale_gizmo(
    ImDrawList* dl, transform_tool tool, ImVec2 pivot, ImVec2 x_tip, ImVec2 y_tip, gizmo_handle active) {
  bool is_scale = tool == transform_tool::scale;
  draw_axis_handle(dl, pivot, x_tip, kGizmoAxisXColor, is_scale,
      active == gizmo_handle::move_x || active == gizmo_handle::scale_x);
  draw_axis_handle(dl, pivot, y_tip, kGizmoAxisYColor, is_scale,
      active == gizmo_handle::move_y || active == gizmo_handle::scale_y);

  bool free_active = active == gizmo_handle::move_free || active == gizmo_handle::scale_free;
  ImU32 free_col = free_active ? kGizmoActiveColor : kGizmoFreeColor;
  if (is_scale)
    dl->AddRectFilled(ImVec2(pivot.x - kGizmoCenterSize, pivot.y - kGizmoCenterSize),
        ImVec2(pivot.x + kGizmoCenterSize, pivot.y + kGizmoCenterSize), free_col);
  else
    dl->AddCircleFilled(pivot, kGizmoCenterSize, free_col);
}

void draw_rotate_gizmo(ImDrawList* dl, ImVec2 pivot, float radius, float current_angle, bool active) {
  ImU32 col = active ? kGizmoActiveColor : kGizmoRotateColor;
  dl->AddCircle(pivot, radius, col, 48, 2.5f);
  ImVec2 tip(pivot.x + radius * std::cos(current_angle), pivot.y + radius * std::sin(current_angle));
  dl->AddLine(pivot, tip, col, 2.0f);
}

// ── Hit-testing / drag lifecycle ─────────────────────────────────────────

/// @brief Hit-tests @p tool's gizmo (already drawn at @p pivot_screen/
///        @p x_tip/@p y_tip by the caller) against @p mouse, and -- if a
///        handle was hit -- fills in @p state to begin dragging it.
void try_begin_gizmo_drag(gizmo_drag_state& state, transform_tool tool, object& obj, const object_ref& target,
    const view_2d& view, ImVec2 mouse, vec2 pivot_world, ImVec2 pivot_screen, vec2 axis_x, vec2 axis_y,
    ImVec2 x_tip, ImVec2 y_tip) {
  auto dist = [](ImVec2 a, ImVec2 b) {
    float dx = a.x - b.x, dy = a.y - b.y;
    return std::sqrt(dx * dx + dy * dy);
  };

  gizmo_handle picked = gizmo_handle::none;
  vec2 picked_axis{1.0f, 0.0f};
  if (tool == transform_tool::rotate) {
    if (std::abs(dist(mouse, pivot_screen) - kGizmoRotateRadius) <= kGizmoRotateHitBand)
      picked = gizmo_handle::rotate;
  } else {
    bool is_scale = tool == transform_tool::scale;
    if (dist(mouse, pivot_screen) <= kGizmoHandleHitRadius) {
      picked = is_scale ? gizmo_handle::scale_free : gizmo_handle::move_free;
    } else if (dist(mouse, x_tip) <= kGizmoHandleHitRadius) {
      picked = is_scale ? gizmo_handle::scale_x : gizmo_handle::move_x;
      picked_axis = axis_x;
    } else if (dist(mouse, y_tip) <= kGizmoHandleHitRadius) {
      picked = is_scale ? gizmo_handle::scale_y : gizmo_handle::move_y;
      picked_axis = axis_y;
    }
  }
  if (picked == gizmo_handle::none)
    return;

  auto* pose = dynamic_cast<pose_component*>(obj.find_component("PoseComponent"_key));
  if (!pose)
    return;

  transform2d parent_wt; // identity if no parent (top-level object).
  if (auto parent_ud = std::dynamic_pointer_cast<object_parent>(obj.getUserdata()); parent_ud && parent_ud->parent)
    parent_wt = parent_ud->parent->world_transform();

  vec2 mouse_world = view.to_world(to_vec(mouse));
  vec2 d = mouse_world - pivot_world;

  state.handle = picked;
  state.target = target;
  state.pivot_world = pivot_world;
  state.parent_world = parent_wt;
  state.axis_dir_world = picked_axis;
  state.start_mouse_world = mouse_world;
  vec2 start_position = static_cast<vec2>(vec2_field_view((*pose)["position"_key]));
  state.start_position_x = start_position.x;
  state.start_position_y = start_position.y;
  state.start_rotation = pose->get_as<float>("rotation"_key, 0.0f);
  vec2 start_scale = static_cast<vec2>(vec2_field_view((*pose)["scale"_key]));
  state.start_scale_x = start_scale.x;
  state.start_scale_y = start_scale.y;
  state.start_mouse_angle = std::atan2(d.y, d.x);
  state.start_axis_dist = d.dot(picked_axis);
  state.start_radial_dist = d.length();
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
  auto* pose = obj ? dynamic_cast<pose_component*>(obj->find_component("PoseComponent"_key)) : nullptr;
  if (!pose) {
    // The dragged object vanished mid-drag (e.g. removed via the Hierarchy
    // window in the same session) -- abort cleanly rather than dereference
    // a dangling target.
    state.handle = gizmo_handle::none;
    return;
  }

  // The dragged object's own layer view: mouse motion converts into that
  // layer's units, so snapping to kGridSize lands on the active layer's grid
  // (spec/25_camera_parallax/DESIGN.md section 5).
  const view_2d view = object_view(base, *obj);
  vec2 mouse_world = view.to_world(to_vec(ImGui::GetMousePos()));
  bool snap = ImGui::GetIO().KeyCtrl;

  switch (state.handle) {
    case gizmo_handle::move_x:
    case gizmo_handle::move_y:
    case gizmo_handle::move_free: {
      vec2 total = mouse_world - state.start_mouse_world;
      vec2 world_delta =
          state.handle == gizmo_handle::move_free ? total : state.axis_dir_world * total.dot(state.axis_dir_world);
      vec2 new_world_pos = state.pivot_world + world_delta;
      if (snap) {
        new_world_pos.x = snap_to_step(new_world_pos.x, kGridSize);
        new_world_pos.y = snap_to_step(new_world_pos.y, kGridSize);
      }
      vec2 local_pos = state.parent_world.inverse().apply(new_world_pos);
      pose->set_position(local_pos.x, local_pos.y);
      break;
    }
    case gizmo_handle::rotate: {
      vec2 d = mouse_world - state.pivot_world;
      float angle = std::atan2(d.y, d.x);
      float new_rotation = state.start_rotation + (angle - state.start_mouse_angle);
      if (snap)
        new_rotation = snap_to_step(new_rotation, kRotationSnapDegrees * (kPi / 180.0f));
      pose->set_rotation(new_rotation);
      break;
    }
    case gizmo_handle::scale_x:
    case gizmo_handle::scale_y:
    case gizmo_handle::scale_free: {
      vec2 d = mouse_world - state.pivot_world;
      if (state.handle == gizmo_handle::scale_free) {
        float ratio = d.length() / std::max(state.start_radial_dist, 1e-3f);
        float nsx = clamp_scale(state.start_scale_x * ratio);
        float nsy = clamp_scale(state.start_scale_y * ratio);
        if (snap) {
          nsx = snap_scale(nsx);
          nsy = snap_scale(nsy);
        }
        pose->set_scale(nsx, nsy);
      } else {
        float basis = std::abs(state.start_axis_dist) < 1e-3f ? 1e-3f : state.start_axis_dist;
        float ratio = d.dot(state.axis_dir_world) / basis;
        if (state.handle == gizmo_handle::scale_x) {
          float nsx = clamp_scale(state.start_scale_x * ratio);
          pose->set_scale(snap ? snap_scale(nsx) : nsx, state.start_scale_y);
        } else {
          float nsy = clamp_scale(state.start_scale_y * ratio);
          pose->set_scale(state.start_scale_x, snap ? snap_scale(nsy) : nsy);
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
  gizmo_handle handle = state.handle;
  state.handle = gizmo_handle::none; // reset first: an early return below must not wedge the drag open.
  if (!gs.editor_manager)
    return;
  object* obj = resolve_object(gs, state.target);
  auto* pose = obj ? dynamic_cast<pose_component*>(obj->find_component("PoseComponent"_key)) : nullptr;
  if (!pose)
    return;

  auto make_cmd = [&](key_t method, dynamic new_params, dynamic old_params) {
    return std::make_unique<call_method_command>(
        state.target, method, std::move(new_params), method, std::move(old_params), "PoseComponent"_key);
  };

  switch (handle) {
    case gizmo_handle::move_x:
    case gizmo_handle::move_y:
    case gizmo_handle::move_free: {
      vec2 new_position = static_cast<vec2>(vec2_field_view((*pose)["position"_key]));
      float nx = new_position.x;
      float ny = new_position.y;
      if (!changed(nx, state.start_position_x) && !changed(ny, state.start_position_y))
        return;
      dynamic new_p, old_p;
      new_p["x"_key] = nx;
      new_p["y"_key] = ny;
      old_p["x"_key] = state.start_position_x;
      old_p["y"_key] = state.start_position_y;
      gs.editor_manager->execute(gs, make_cmd("set_position"_key, std::move(new_p), std::move(old_p)));
      break;
    }
    case gizmo_handle::rotate: {
      float nr = pose->get_as<float>("rotation"_key, 0.0f);
      if (!changed(nr, state.start_rotation))
        return;
      dynamic new_p, old_p;
      new_p["radians"_key] = nr;
      old_p["radians"_key] = state.start_rotation;
      gs.editor_manager->execute(gs, make_cmd("set_rotation"_key, std::move(new_p), std::move(old_p)));
      break;
    }
    case gizmo_handle::scale_x:
    case gizmo_handle::scale_y:
    case gizmo_handle::scale_free: {
      vec2 new_scale = static_cast<vec2>(vec2_field_view((*pose)["scale"_key]));
      float nx = new_scale.x;
      float ny = new_scale.y;
      if (!changed(nx, state.start_scale_x) && !changed(ny, state.start_scale_y))
        return;
      dynamic new_p, old_p;
      new_p["x"_key] = nx;
      new_p["y"_key] = ny;
      old_p["x"_key] = state.start_scale_x;
      old_p["y"_key] = state.start_scale_y;
      gs.editor_manager->execute(gs, make_cmd("set_scale"_key, std::move(new_p), std::move(old_p)));
      break;
    }
    default:
      break;
  }
}

// ── Click-to-select ──────────────────────────────────────────────────────

/// @brief Alpha below this (in [0,1], after multiplying by the material's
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
      std::ifstream file(full_path, std::ios::binary);
      std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
      if (file && !bytes.empty()) {
        int w = 0, h = 0, channels = 0;
        unsigned char* pixels =
            stbi_load_from_memory(bytes.data(), static_cast<int>(bytes.size()), &w, &h, &channels, 4);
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
///        alpha-aware picking" section). If @p obj has neither a resolved
///        `material_asset` (via `MaterialComponent`) nor a resolved current
///        animation frame (via `AnimatedMeshComponent`), there's nothing to
///        sample -- picking falls back to mesh-footprint-only behavior (`true`,
///        i.e. solid) rather than rejecting the object, since requiring a
///        texture would silently make every untextured object unselectable.
///        Otherwise computes the same UV the draw loop would render at this
///        cell/point, samples the decoded texture's alpha there, multiplies by
///        the tint alpha (mirrors the draw loop's alpha blend: `final_alpha =
///        texture_alpha * tint_alpha`), and compares against
///        `kAlphaPickThreshold`.
bool object_passes_alpha_test(context& gs, object& obj, mesh_component& mesh, int cell_index, vec2 local_point) {
  if (!gs.asset_manager)
    return true;

  // An AnimatedMeshComponent's currently-playing frame takes precedence
  // over a MaterialComponent, mirroring the draw loops' own resolution
  // order (see render_viewport_forward()'s identical branch) -- picking
  // must sample whatever frame is actually on screen this frame, not a
  // stale material image.
  std::optional<atlas_image_entry> entry;
  std::string atlas_path;
  float tint_a = 1.0f;
  auto* anim_comp = dynamic_cast<animated_mesh_component*>(obj.find_component("AnimatedMeshComponent"_key));
  if (anim_comp && gs.animation_manager) {
    atlas_asset* atlas = anim_comp->resolved_atlas(*gs.asset_manager);
    std::string frame_name = gs.animation_manager->current_frame_image_name(obj.id());
    if (!atlas || frame_name.empty())
      return true;
    entry = atlas->find_image(frame_name);
    atlas_path = anim_comp->atlas_path();
    tint_a = anim_comp->color().a;
  } else {
    auto* mat_comp = dynamic_cast<material_component*>(obj.find_component("MaterialComponent"_key));
    if (!mat_comp)
      return true;
    material_asset* mat = mat_comp->resolved_material(*gs.asset_manager);
    if (!mat)
      return true;
    atlas_asset* atlas = mat->resolved_atlas(*gs.asset_manager);
    if (!atlas)
      return true;
    entry = atlas->find_image(mat->image_name());
    atlas_path = mat->atlas_path();
    tint_a = static_cast<color4>(color4_field_view((*mat)["color"_key])).a;
  }
  if (!entry)
    return true;
  std::string path = atlas_page_relative_path(atlas_path, atlas_channel::Albedo, entry->page);
  if (path.empty())
    return true;

  int32_t cols = mesh.grid_cols();
  int32_t rows = mesh.grid_rows();
  cols = cols > 0 ? cols : 1;
  rows = rows > 0 ? rows : 1;
  int col = cell_index % cols;
  int row = cell_index / cols;

  rect local = mesh.local_cell_rect(cell_index);
  float cell_w = local.max.x - local.min.x;
  float cell_h = local.max.y - local.min.y;
  float t_x = cell_w != 0.0f ? std::clamp((local_point.x - local.min.x) / cell_w, 0.0f, 1.0f) : 0.0f;
  float t_y = cell_h != 0.0f ? std::clamp((local_point.y - local.min.y) / cell_h, 0.0f, 1.0f) : 0.0f;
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
///        Requires only a `MeshComponent` for the geometric hit-test, so an
///        untextured object is still selectable by its mesh footprint. Every
///        geometric candidate under the point is then tried in depth order
///        (closest first) against `object_passes_alpha_test()` -- an object
///        whose rendered pixel is transparent at this point is skipped in
///        favor of the next-closest candidate, so a click-through-the-gap of
///        a sprite's alpha border reaches whatever is visibly behind it
///        (spec/09_editor/DESIGN.md's "Click-to-select and alpha-aware picking"
///        section).
///
///        Overlapping objects are tried front to back in draw order, the
///        same in both render modes (spec/27_sprite_sorting/DESIGN.md
///        section 5): a front layer before a back layer; inside a sorted
///        layer, the reverse of `sort_cells()`'s order (a text box, drawn
///        in the overlay on top, first); inside a `Depth` layer, smaller
///        `PoseComponent::"depth"` first, matching the deferred pipeline's
///        "smaller depth = closer to camera" convention
///        (spec/07_rendering/DESIGN.md's "Geometry pass" section).
/// @return The winning object, or `nullptr` if nothing solid is under the
///         point.
object* find_object_at_point(context& gs, scene& sc, const view_2d& base, vec2 screen_point,
                             const std::function<bool(object&)>& accept = {},
                             vec2* hit_layer_point = nullptr) {
  struct candidate {
    object* obj;
    mesh_component* mesh;
    int cell_index;
    vec2 local_point;
    float depth;
    bool is_text = false; ///< Text boxes are solid: no alpha test.
    vec2 layer_point{};   ///< The point in the candidate's layer coordinates.
    int layer_rank = 0;   ///< Layer draw position: larger is in front.
    bool sorted = false;  ///< In a layer whose sort_mode is not Depth.
    int sort_pos = 0;     ///< Draw position inside a sorted layer.
  };
  std::vector<candidate> candidates;
  std::unordered_map<const layer*, int> layer_ranks;

  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    if (!lyr.visible())
      return;
    const int layer_rank = static_cast<int>(layer_ranks.size());
    layer_ranks.emplace(&lyr, layer_rank);
    const bool sorted = layer_sort_mode(lyr) != sort_mode::Depth;
    const vec2 world_point = layer_view(base, lyr).to_world(screen_point);
    rect point_rect{world_point, world_point};
    std::vector<mesh_cell_ref> cells = lyr.query(point_rect);
    // sort_cells() is a total order, so sorting only the hit cells gives
    // their relative draw order.
    if (sorted)
      sort_cells(lyr, cells);
    for (size_t pos = 0; pos < cells.size(); ++pos) {
      const mesh_cell_ref& cell = cells[pos];
      object* obj = cell.obj;
      auto* mesh = dynamic_cast<mesh_component*>(obj->find_component("MeshComponent"_key));
      if (!mesh)
        continue;

      transform2d world = obj->world_transform();
      float det = world.m00 * world.m11 - world.m01 * world.m10;
      if (std::abs(det) < 1e-8f)
        continue; // Degenerate (zero-scale) transform -- nothing to hit-test against.
      vec2 local_point = world.inverse().apply(world_point);
      if (!mesh->local_cell_rect(cell.cell_index).contains(local_point))
        continue;

      float depth = 0.0f;
      if (auto* pose = dynamic_cast<pose_component*>(obj->find_component("PoseComponent"_key)))
        depth = pose->depth();
      candidates.push_back(
          {obj, mesh, cell.cell_index, local_point, depth, false, world_point, layer_rank, sorted, static_cast<int>(pos)});
    }
  });

  // Text components have no mesh cells (so no quad-tree entries): test every
  // text box directly against the point.
  sc.for_each_component<text_component>("TextComponent"_key, [&](layer& lyr, object& obj, text_component& text) {
    if (!lyr.visible() || text.text().empty())
      return;
    transform2d world = obj.world_transform();
    float det = world.m00 * world.m11 - world.m01 * world.m10;
    if (std::abs(det) < 1e-8f)
      return;
    const vec2 world_point = layer_view(base, lyr).to_world(screen_point);
    vec2 local_point = world.inverse().apply(world_point);
    if (!text.local_rect().contains(local_point))
      return;
    float depth = 0.0f;
    if (auto* pose = dynamic_cast<pose_component*>(obj.find_component("PoseComponent"_key)))
      depth = pose->depth();
    auto rank = layer_ranks.find(&lyr);
    const bool sorted = layer_sort_mode(lyr) != sort_mode::Depth;
    candidates.push_back({&obj, nullptr, 0, local_point, depth, true, world_point,
        rank == layer_ranks.end() ? 0 : rank->second, sorted, std::numeric_limits<int>::max()});
  });

  std::stable_sort(candidates.begin(), candidates.end(), [](const candidate& a, const candidate& b) {
    if (a.layer_rank != b.layer_rank)
      return a.layer_rank > b.layer_rank;
    if (a.sorted)
      return a.sort_pos > b.sort_pos;
    return a.depth < b.depth;
  });

  for (candidate& c : candidates) {
    if (accept && !accept(*c.obj))
      continue;
    if (c.is_text || object_passes_alpha_test(gs, *c.obj, *c.mesh, c.cell_index, c.local_point)) {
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
///        depth-ordered picking, restricted to those objects, so a click
///        falls through decorative sprites to the clickable one behind.
///        The events are queued; `script_manager` dispatches them at the
///        start of its next tick, never mid-render.
///        The event's `"x"`/`"y"` are the pointer position in the hovered
///        object's layer coordinates (reference-plane coordinates when
///        nothing is hovered; spec/25_camera_parallax/DESIGN.md).
void publish_pointer_events(const wish::ui_element& node, const wish::context& s, const view_2d& base, scene& sc) {
  const auto& gs = static_cast<const context&>(s);
  static std::unordered_map<const wish::ui_element*, std::uint32_t> hovered_by_view;
  if (!gs.script_manager || !gs.event_manager || gs.simulation_now() != context::simulation_state::running) {
    hovered_by_view.erase(&node);
    return;
  }
  script_runtime* rt = gs.script_manager->runtime();
  if (rt == nullptr || !rt->any_pointer_listeners())
    return;
  auto& mut_gs = const_cast<context&>(gs);
  vec2 world{};
  std::uint32_t hovered = 0;
  if (ImGui::IsItemHovered()) {
    const vec2 mouse = to_vec(ImGui::GetMousePos());
    world = base.to_world(mouse);
    if (object* obj = find_object_at_point(mut_gs, sc, base, mouse,
                                           [rt](object& o) { return rt->wants_pointer_events(o.id().id); }, &world))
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
      item.center = to_im(layer_view(base, lyr).to_screen(obj.world_transform().apply(vec2{0.0f, 0.0f})));
      item.icon = cls.icon;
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
  auto selection = gs.editor_manager->current_selection();

  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(to_im(view.origin), to_im(view.origin + view.size), true);
  const float half = kViewportIconSize * 0.5f;
  for (const auto& item : items) {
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
    if (selection && selection->object_id == item.obj->id())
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
    object_ref ref{scene_name, it->obj->id()};
    auto current = gs.editor_manager->current_selection();
    if (!(current && *current == ref))
      gs.editor_manager->select(ref);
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
  object_ref ref{scene_name, obj->id()};
  auto current = gs.editor_manager->current_selection();
  if (current && *current == ref)
    return; // Already selected -- avoid a redundant select()/event churn.
  gs.editor_manager->select(ref);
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
    const vec2 under_cursor = anchor.to_world(mouse);
    const float rel_x = mouse.x - base.origin.x - base.size.x * 0.5f;
    const float rel_y = mouse.y - base.origin.y - base.size.y * 0.5f;
    const float new_layer_zoom = new_zoom * anchor_scale;
    auto& mut_node = const_cast<wish::ui_element&>(node);
    mut_node["camera_zoom"_key] = new_zoom;
    vec2_field_view camera_position_view(mut_node["camera_position"_key]);
    camera_position_view = vec2{under_cursor.x - rel_x / new_layer_zoom, under_cursor.y - rel_y / new_layer_zoom};
  }

  // 1. Continue or end whatever drag (if any) is already in progress. This
  //    runs before hit-testing a *new* interaction so a drag started last
  //    frame keeps tracking the mouse even if it has since left the
  //    viewport's bounds (ImGui::IsItemHovered() would go false) -- the
  //    same "capture until release" feel every real click-drag UI has.
  if (state.handle == gizmo_handle::camera_pan) {
    ImGuiIO& io = ImGui::GetIO();
    auto& mut_node = const_cast<wish::ui_element&>(node);
    vec2_field_view camera_position_view(mut_node["camera_position"_key]);
    const float pan_zoom = camera_zoom * anchor_scale;
    camera_position_view =
        vec2{base.camera.x - io.MouseDelta.x / pan_zoom, base.camera.y - io.MouseDelta.y / pan_zoom};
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
  if (state.handle != gizmo_handle::none) {
    update_gizmo_drag(state, mut_gs, base);
    if (ImGui::IsMouseReleased(ImGuiMouseButton_Left))
      commit_gizmo_drag(state, mut_gs);
    // Fall through to redraw below at the position/rotation/scale just
    // applied above -- no one-frame lag between dragging and redrawing.
  }

  // 2. Draw the gizmo for the current tool/selection, if any.
  object* obj = nullptr;
  pose_component* pose = nullptr;
  vec2 pivot_world{};
  vec2 axis_x{1.0f, 0.0f};
  vec2 axis_y{0.0f, 1.0f};
  ImVec2 pivot_screen{};
  ImVec2 x_tip{};
  ImVec2 y_tip{};
  bool have_gizmo = false;
  view_2d view = base;

  if (tool != transform_tool::none && selection) {
    obj = resolve_object(mut_gs, *selection);
    // No gizmo for an object in a locked layer (spec/09_editor/DESIGN.md
    // section 3, "Layer visibility and lock"): its drag writes live.
    pose = obj && !in_locked_layer(*obj) ? dynamic_cast<pose_component*>(obj->find_component("PoseComponent"_key))
                                         : nullptr;
    if (pose) {
      have_gizmo = true;
      view = object_view(base, *obj);
      transform2d world = obj->world_transform();
      pivot_world = world.apply({0.0f, 0.0f});
      axis_x = safe_normalized(world.apply_vector({1.0f, 0.0f}), {1.0f, 0.0f});
      axis_y = safe_normalized(world.apply_vector({0.0f, 1.0f}), {0.0f, 1.0f});
      pivot_screen = to_im(view.to_screen(pivot_world));
      x_tip = to_im(view.to_screen(pivot_world + axis_x * (kGizmoArmLength / view.zoom)));
      y_tip = to_im(view.to_screen(pivot_world + axis_y * (kGizmoArmLength / view.zoom)));

      ImDrawList* dl = ImGui::GetWindowDrawList();
      if (tool == transform_tool::rotate) {
        draw_rotate_gizmo(dl, pivot_screen, kGizmoRotateRadius, std::atan2(axis_x.y, axis_x.x),
            state.handle == gizmo_handle::rotate);
      } else {
        draw_move_or_scale_gizmo(dl, tool, pivot_screen, x_tip, y_tip, state.handle);
      }
    }
  }

  // 3. Try to start a new interaction this frame -- only once nothing else
  //    is being dragged, and only while hovering the viewport image itself
  //    (see IsItemHovered()'s doc comment on why step 1 above doesn't need
  //    this same check for an *ongoing* drag).
  if (state.handle == gizmo_handle::none && ImGui::IsItemHovered()) {
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
      if (have_gizmo) {
        try_begin_gizmo_drag(state, tool, *obj, *selection, view, ImGui::GetMousePos(), pivot_world, pivot_screen,
            axis_x, axis_y, x_tip, y_tip);
      }
      // Click-to-select: whenever the click didn't grab a gizmo handle --
      // either because there was no gizmo to grab (no selection, or the
      // "Pan" tool), or because it missed every handle -- try selecting
      // whatever object is under the cursor instead. Runs regardless of
      // which tool is active, matching Unity's own "click a different
      // object while a transform tool is active re-selects it" behavior.
      // A component icon (light, audio source...) wins over what is drawn
      // under it: it is small and exists to be clicked.
      if (state.handle == gizmo_handle::none &&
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

} // namespace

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
        state.component_class = node.get_as<key_t>("target_component_class"_key, key_t{0U});
        state.field_name = node.get_as<key_t>("target_field"_key, key_t{0U});
        state.start_value = v;
        break;
      }
    }
  }
}

namespace {

// ── Grid + wireframe overlays (shared, mode-agnostic) ────────────────────
//
// Both driven by editor_manager (show_grid()/current_debug_view(), src/
// editor/DESIGN.md), and both, like render_text_overlay() below, called
// from *both* render_viewport_forward() and render_viewport_deferred()
// right after each one's own composite ImGui::ImageWithBg() call -- one
// shared implementation instead of two that could drift apart
// (spec/01_core_architecture/DESIGN.md's "Render-mode parity policy" section),
// drawn directly onto the window's real draw list rather than baked into either
// path's offscreen render target.
//
// Wireframe is deliberately an overlay, not a real GPU polygon-mode switch:
// a true wireframe fill mode would need a new field on the genie-owned
// deferred_capable_renderer/gpu_pipeline_desc interface, an
// SDL_GPU_FILLMODE_LINE-based implementation in sdl3_gpu_renderer, *and* a
// client-side line-emulation rewrite in web_deferred_renderer's client.js
// (WebGL2 has no polygon-mode primitive at all) -- real work, on both of
// genie's two "main" renderers (spec/01_core_architecture/DESIGN.md's
// "Architectural decisions" section), for a debug visualization this
// iteration's scope is a mesh-cell outline view, not a render-pipeline feature.
// Drawing outlines the same way the gizmo/grid already do gets a mode-agnostic
// wireframe view "for free": zero GPU-pipeline changes, works identically under
// Forward and Deferred, and is exactly as useful for spotting a mesh cell's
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

/// @brief Dims the already-composited image, then draws every visible mesh
///        cell's outline on top -- `editor_manager::viewport_debug_view::wireframe`'s
///        implementation (see the section comment above for why this is an
///        overlay rather than a real GPU fill-mode change). No texture/
///        material resolution needed: only `MeshComponent`'s own cell rect
///        and the object's `world_transform()` matter for an outline, the
///        same "requires only a mesh, not a material" contract
///        `find_object_at_point()` already established for picking.
void render_wireframe_overlay(scene& sc, const view_2d& base) {
  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->AddRectFilled(to_im(base.origin), to_im(base.origin + base.size), kWireframeScrimColor);

  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    if (!lyr.visible())
      return;
    const view_2d view = layer_view(base, lyr);
    auto to_screen = [&](vec2 world) { return to_im(view.to_screen(world)); };
    for (const mesh_cell_ref& cell : lyr.query(view.visible_rect())) {
      object* obj = cell.obj;
      auto* mesh = dynamic_cast<mesh_component*>(obj->find_component("MeshComponent"_key));
      if (!mesh)
        continue;
      rect local = mesh->local_cell_rect(cell.cell_index);
      transform2d world = obj->world_transform();
      ImVec2 p1 = to_screen(world.apply({local.min.x, local.min.y}));
      ImVec2 p2 = to_screen(world.apply({local.max.x, local.min.y}));
      ImVec2 p3 = to_screen(world.apply({local.max.x, local.max.y}));
      ImVec2 p4 = to_screen(world.apply({local.min.x, local.max.y}));
      dl->AddQuad(p1, p2, p3, p4, kWireframeLineColor, 1.5f);
    }
  });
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

  dl->PushClipRect(to_im(view.origin), to_im(view.origin + view.size), true);
  gs.nav_manager->for_each_cell_in_view(sc, view.visible_rect(), [&](const nav_overlay_cell& cell) {
    ImU32 color;
    if (cell.dynamically_blocked)
      color = kNavDynamicBlockedColor;
    else if (!cell.walkable)
      color = kNavBlockedColor;
    else if (cell.terrain_cost != 1.0f)
      color = kNavCostColor;
    else
      color = kNavWalkableColor;
    dl->AddRectFilled(to_screen(cell.world_rect.min), to_screen(cell.world_rect.max), color);
  });

  if (gs.editor_manager) {
    std::vector<vec2> path = gs.editor_manager->nav_test_path();
    for (std::size_t i = 1; i < path.size(); ++i)
      dl->AddLine(to_screen(path[i - 1]), to_screen(path[i]), kNavPathColor, 2.5f);
    for (const vec2& p : path)
      dl->AddCircleFilled(to_screen(p), 4.0f, kNavPathColor);
  }
  dl->PopClipRect();
}

// ── Text overlay (shared, mode-agnostic -- spec/07_rendering/DESIGN.md) ─────
//
// Called from *both* render_viewport_forward() and render_viewport_deferred()
// right after each one's own composite ImGui::ImageWithBg() call, so text
// rendering has exactly one implementation instead of two that could drift
// out of sync -- see spec/01_core_architecture/DESIGN.md's "Render-mode parity
// policy" section. Draws directly onto the current window's draw list (the same
// one every other wish widget already flows through at end_frame()), rather
// than baking into either path's pre-composite offscreen texture, so it needs
// no new render-target/flush support on any backend, at the deliberate cost of
// text being unaffected by the `"gamma"` post-process and never lit by the
// deferred pass's lighting -- see the doc comment on render_viewport() for the
// full rationale.

/// @brief Draws every visible `TextComponent` in @p sc, culled against the
///        current camera rect, on top of whatever the caller already
///        composited into the Viewport's on-screen rect.
///
/// Must be called immediately after the caller's own `ImGui::ImageWithBg()`/
/// `ImGui::Image()` composite call (before any other widget call) -- like
/// `draw_and_handle_gizmo()`, it reads `ImGui::GetItemRectMin()` to find
/// that image's on-screen position, since neither `render_viewport_forward()`
/// nor `render_viewport_deferred()` has any other way to report it back
/// through their `void` return type.
void render_text_overlay(wish::imgui_renderer& r, const wish::context& s, const view_2d& base, scene& sc) {
  const auto& gs = static_cast<const context&>(s);
  asset_manager* am = gs.asset_manager.get();
  if (!am)
    return;

  const ImVec2 origin = to_im(base.origin);
  const float width = base.size.x;
  const float height = base.size.y;
  ImDrawList* dl = ImGui::GetWindowDrawList();

  sc.for_each_component<text_component>("TextComponent"_key, [&](layer& lyr, object& obj, text_component& text) {
    const auto& str = text.text();
    if (str.empty())
      return;
    const view_2d view = layer_view(base, lyr);
    const rect camera_rect = view.visible_rect();
    const float camera_zoom = view.zoom;
    auto to_screen = [&](vec2 world) { return to_im(view.to_screen(world)); };

    font_asset* fa = text.resolved_font(*am);
    if (!fa)
      return;
    ImFont* font = resolve_font(r, *fa, s);
    if (!font)
      return;

    rect local_box = text.local_rect();
    transform2d world = obj.world_transform();
    rect world_box = world.transform_rect(local_box);
    if (!camera_rect.intersects(world_box))
      return;

    // The box is drawn unrotated at its own on-screen size (object scale x
    // camera zoom), then every glyph vertex is rotated about the box
    // centre -- so rotating the object turns the text instead of resizing
    // its bounding box, and the glyph size comes from "font_size" only.
    const float sx = std::hypot(world.m00, world.m10);
    const float sy = std::hypot(world.m01, world.m11);
    const float angle = std::atan2(world.m10, world.m00);
    const ImVec2 centre = to_screen(world.apply({0.0f, 0.0f}));
    const float box_w = (local_box.max.x - local_box.min.x) * sx * camera_zoom;
    const float box_h = (local_box.max.y - local_box.min.y) * sy * camera_zoom;
    const ImVec2 abs_min(centre.x - box_w * 0.5f, centre.y - box_h * 0.5f);
    const ImVec2 abs_max(centre.x + box_w * 0.5f, centre.y + box_h * 0.5f);

    float glyph = text.font_size();
    if (glyph <= 0.0f)
      glyph = fa->get_as<float>("size"_key, 16.0f);
    const float px = glyph * sy * camera_zoom;

    color4 text_tint = text.color();
    ImU32 tint = ImGui::ColorConvertFloat4ToU32(ImVec4(text_tint.r, text_tint.g, text_tint.b, text_tint.a));

    // Word-wraps at the box width (AddText's wrap_width; newlines always break).
    // An unrotated box also clips to itself on the height axis, since ImGui
    // has no vertical line-count cutoff; a rotated one cannot use the
    // axis-aligned clip rect, so it draws unclipped.
    // Either way the text never leaves the Viewport's own image rect (the
    // clip rect is a scissor, so it still applies after the rotation).
    const bool rotated = std::abs(angle) > 1e-4f;
    const ImVec2 view_max(origin.x + width, origin.y + height);
    if (!rotated) {
      dl->PushClipRect(ImVec2(std::max(abs_min.x, origin.x), std::max(abs_min.y, origin.y)),
          ImVec2(std::min(abs_max.x, view_max.x), std::min(abs_max.y, view_max.y)), false);
    } else {
      dl->PushClipRect(origin, view_max, false);
    }
    const int first_vtx = dl->VtxBuffer.Size;
    dl->AddText(font, px, abs_min, tint, str.c_str(), nullptr, box_w);
    if (rotated) {
      const float c = std::cos(angle);
      const float s_ = std::sin(angle);
      for (int i = first_vtx; i < dl->VtxBuffer.Size; ++i) {
        ImVec2& p = dl->VtxBuffer[i].pos;
        const float dx = p.x - centre.x;
        const float dy = p.y - centre.y;
        p = ImVec2(centre.x + dx * c - dy * s_, centre.y + dx * s_ + dy * c);
      }
    }
    dl->PopClipRect();
  });
}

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
};

/// @brief The enabled camera with the highest priority (first wins ties),
///        resolved against a viewport @p height pixels tall.
game_camera resolve_game_camera(scene& sc, float width, float height) {
  game_camera out;
  int32_t best = 0;
  sc.for_each_component<camera_component>("CameraComponent"_key, [&](layer&, object& obj, camera_component& cam) {
    if (!cam.enabled() || (out.found && cam.priority() <= best))
      return;
    best = cam.priority();
    out.found = true;
    out.position = obj.world_transform().apply({0.0f, 0.0f});
    const float size = std::max(cam.orthographic_size(), 0.001f);
    out.zoom = height / (2.0f * size);
    if (cam.pixel_snap()) {
      auto snapped = camera_component::snap_to_pixels(out.position, out.zoom, width, height);
      out.position = snapped.position;
      out.zoom = snapped.zoom;
    }
    const float g = cam.gamma();
    const float k = g * cam.exposure();
    const color3 f = cam.color_filter();
    out.tint = ImVec4(k * f.r, k * f.g, k * f.b, 1.0f);
    if (cam.clears()) {
      const color4 b = cam.background_color();
      out.background = ImVec4(b.r, b.g, b.b, b.a);
    } else {
      out.background = ImVec4(0, 0, 0, 0);
    }
  });
  return out;
}

// ── Selection outline ────────────────────────────────────────────────────────
//
// Draws the oriented bounds (mesh footprint and/or text box, rotated and
// scaled with the object) of every selected object, in edit mode, on top of
// the scene. Shared by both render modes.

/// @brief Local-space bounds of @p obj's drawable components; `nullopt` if it
///        has none (lights etc. get their icon ring instead).
std::optional<rect> object_local_bounds(object& obj) {
  std::optional<rect> out;
  auto grow = [&](const rect& r) {
    if (!out) {
      out = r;
      return;
    }
    out->min = {std::min(out->min.x, r.min.x), std::min(out->min.y, r.min.y)};
    out->max = {std::max(out->max.x, r.max.x), std::max(out->max.y, r.max.y)};
  };
  if (auto* mesh = dynamic_cast<mesh_component*>(obj.find_component("MeshComponent"_key))) {
    float w = mesh->width() * 0.5f;
    float h = mesh->height() * 0.5f;
    if (w > 0.0f && h > 0.0f)
      grow(rect{{-w, -h}, {w, h}});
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
    const view_2d view = object_view(base, *obj);
    // On a sorted layer, a cross marks the point the object is sorted by:
    // its group root's sort point (spec/27_sprite_sorting/DESIGN.md
    // section 9), drawn even for objects without visible bounds.
    layer* lyr = owning_layer_of(*obj);
    if (lyr && layer_sort_mode(*lyr) != sort_mode::Depth)
      draw_sort_point_marker(*dl, to_im(view.to_screen(sort_point(group_root(*obj)))));
    auto bounds = object_local_bounds(*obj);
    if (!bounds)
      continue;
    transform2d world = obj->world_transform();
    ImVec2 pts[4] = {
        to_im(view.to_screen(world.apply({bounds->min.x, bounds->min.y}))),
        to_im(view.to_screen(world.apply({bounds->max.x, bounds->min.y}))),
        to_im(view.to_screen(world.apply({bounds->max.x, bounds->max.y}))),
        to_im(view.to_screen(world.apply({bounds->min.x, bounds->max.y})))};
    dl->AddPolyline(pts, 4, IM_COL32(255, 160, 40, 255), ImDrawFlags_Closed, 2.0f);
  }
  dl->PopClipRect();
}

#if defined(GENIE_SDL3_GPU_ENABLED) || defined(GENIE_WEB_DEFERRED_ENABLED) || defined(GENIE_SDL3_GL_ENABLED)

constexpr int kMaxLights = 16;

// Deferred geometry pass vertex: clip-space (NDC) position, texture uv, and
// this quad's base depth (pose_component::"depth" -- the geometry
// fragment shader adds a per-pixel offset sampled from the material's
// depth_texture, spec/07_rendering/DESIGN.md's "Geometry pass" section).
struct geometry_vertex {
  float x, y;
  float u, v, depth;
  float emissive; // 0 = lit, 1 = unlit albedo (geometry pass writes normal.a = 1 - emissive)
  // Depth-test value = depth_bias + depth_scale * clamp(depth + offset, 0, 1):
  // the layer's depth slice, or a sorted layer's rank depth with scale 0
  // (spec/27_sprite_sorting/DESIGN.md section 6.3).
  float depth_bias, depth_scale;
};
static_assert(sizeof(geometry_vertex) == 8 * sizeof(float), "mirrors web_gbuffer_protocol's gbuffer_geometry_vertex");

// Deferred lighting pass vertex: a hardcoded full-screen quad needs only
// clip-space position and uv, no per-object data.
struct fullscreen_vertex {
  float x, y, u, v;
};

// Deferred particle pass vertex (milestone (f)): like geometry_vertex, plus
// a per-vertex RGBA tint -- the deferred path's first vertex color, letting
// a particle's sampled/curved tint (particle_manager::particle_draw_info::
// tint) finally reach this path. `depth` is already mapped into the
// particle's layer depth slice (spec/27_sprite_sorting/DESIGN.md section
// 6.4): it orders the CPU painter's-algorithm sort in
// append_particle_quads_transparent()'s caller and is the fragment's depth
// for the depth test, but is never written to the depth buffer (the
// particle pipeline is depth-test-on/depth-write-off -- see
// particle_pipeline_desc()).
struct particle_vertex {
  float x, y;
  float u, v, depth;
  float r, g, b, a;
};

/// @brief Everything about a deferred geometry-pass draw that must match
///        exactly for two quads to share one draw_gpu() call: pipeline,
///        bound textures (in order), and uniform bytes. Quads with a
///        material shader whose declared "Custom" params differ naturally
///        land in different batches (different uniform_bytes) -- batching
///        never changes what gets drawn, only how many draw_gpu() calls it
///        takes.
struct geometry_batch_key {
  gpu_pipeline_id pipeline = nullptr;
  std::vector<ImTextureID> textures;
  std::vector<uint8_t> uniform_bytes;

  bool operator==(const geometry_batch_key& o) const {
    return pipeline == o.pipeline && textures == o.textures && uniform_bytes == o.uniform_bytes;
  }
};

struct geometry_batch_key_hash {
  size_t operator()(const geometry_batch_key& k) const {
    uint64_t h = 1469598103934665603ull; // FNV-1a offset basis, mirrors sdl3_gpu_renderer.cpp's own pipeline-cache hash.
    auto mix = [&](uint64_t v) {
      h ^= v;
      h *= 1099511628211ull;
    };
    mix(static_cast<uint64_t>(reinterpret_cast<uintptr_t>(k.pipeline)));
    for (ImTextureID t : k.textures)
      mix(static_cast<uint64_t>(t));
    for (uint8_t b : k.uniform_bytes)
      mix(static_cast<uint64_t>(b));
    return static_cast<size_t>(h);
  }
};

/// @brief One draw_gpu() call's worth of accumulated quads for a given
///        `geometry_batch_key`. A key may span more than one `geometry_batch`
///        (see `kMaxQuadsPerBatch`) once its quad count would overflow
///        `draw_gpu()`'s 16-bit vertex index space.
struct geometry_batch {
  std::vector<geometry_vertex> vertices;
  std::vector<uint16_t> indices;
};

/// @brief Max quads per `geometry_batch`: each quad contributes 4 unique
///        vertices, and `draw_gpu()`'s index buffer is `uint16_t` (max
///        value 65535), so this stays comfortably under `65536 / 4`.
constexpr size_t kMaxQuadsPerBatch = 16000;

/// @brief Appends one quad's 4 vertices + 6 indices into whichever chunk of
///        `batches[key]` still has room, starting a fresh chunk first if
///        needed. This is the accumulation step
///        `render_viewport_deferred()`'s geometry pass uses instead of
///        calling `draw_gpu()` per quad -- see that function's own comment
///        on why deferred quads can batch across the whole scene, not just
///        within one layer.
void append_geometry_quad(std::unordered_map<geometry_batch_key, std::vector<geometry_batch>, geometry_batch_key_hash>&
        batches,
    geometry_batch_key key, const geometry_vertex (&verts)[4]) {
  std::vector<geometry_batch>& chunks = batches[std::move(key)];
  if (chunks.empty() || chunks.back().vertices.size() + 4 > kMaxQuadsPerBatch * 4)
    chunks.emplace_back();
  geometry_batch& batch = chunks.back();
  auto base = static_cast<uint16_t>(batch.vertices.size());
  batch.vertices.insert(batch.vertices.end(), std::begin(verts), std::end(verts));
  static constexpr uint16_t kQuadIndexOffsets[6] = {0, 1, 2, 0, 2, 3};
  for (uint16_t offset : kQuadIndexOffsets)
    batch.indices.push_back(static_cast<uint16_t>(base + offset));
}

/// @brief One live particle's alpha-blended quad, collected by
///        `append_particle_quads_transparent()` for
///        `render_viewport_deferred()`'s caller to depth-sort and batch
///        after the lighting pass (milestone (f)) -- unlike
///        `append_geometry_quad()`'s free-reorder opaque batching, order
///        matters here (painter's algorithm for particle-vs-particle
///        blending), so entries are collected into a flat, sortable vector
///        rather than an unordered batch map.
struct transparent_particle_entry {
  float depth = 0.0f;
  ImTextureID tex = ImTextureID{};
  particle_vertex verts[4];
};

/// @brief Deferred-path counterpart to `append_particle_quads_forward()`, as
///        of milestone (f): collects one `particle_vertex` quad per live
///        particle into @p out, for the caller to depth-sort across the
///        *whole* scene (not just this layer) and batch into the
///        alpha-blended particle pass that runs after the lighting
///        composite -- see `render_viewport_deferred()`'s particle-pass call
///        site for that sort/batch step. Resolves the atlas image **per
///        particle**, as of milestone (c) -- see `resolve_particle_image()`'s
///        doc comment.
/// @param base_depth  Used both as this quad's CPU depth-sort key and its
///                     `particle_vertex::depth` field: the owning emitter
///                     object's own `PoseComponent::"depth"`, or 0 if it has
///                     none -- every particle from one emitter shares one
///                     depth for now; genuine per-particle depth is future
///                     work, same v1 scope cut milestones (a)-(e) already
///                     accepted for this same value.
/// @param slice           @p lyr's depth slice (spec/27_sprite_sorting/DESIGN.md
///                        section 6.3); every particle depth is mapped into it.
/// @param emitter_depths  On a sorted layer, each emitter's already-mapped
///                        rank depth (section 6.4); an emitter missing from it
///                        (or a null map, on a `Depth` layer) uses its pose
///                        depth mapped into @p slice.
void append_particle_quads_transparent(wish::imgui_renderer& r, layer& lyr, asset_manager& am, const wish::context& s,
    particle_manager& pm, const view_2d& view, const depth_slice& slice,
    const std::unordered_map<const object*, float>* emitter_depths, std::vector<transparent_particle_entry>& out) {
  // Same clip-space convention as render_viewport_deferred()'s own
  // to_clip() -- see the comment there. @p view is @p lyr's layer_view().
  const rect camera_rect = view.visible_rect();
  auto to_clip = [&](vec2 world) { return to_im(view.to_clip(world)); };

  lyr.for_each_component<particle_emitter_component>(
      "ParticleEmitterComponent"_key, [&](object& obj, particle_emitter_component& emitter) {
        auto* pose_comp = dynamic_cast<pose_component*>(obj.find_component("PoseComponent"_key));
        float base_depth = slice.map(pose_comp ? pose_comp->depth() : 0.0f);
        if (emitter_depths) {
          if (auto it = emitter_depths->find(&obj); it != emitter_depths->end())
            base_depth = it->second;
        }
        key_t id = obj.id();

        pm.for_each_live_particle(id, [&](const particle_manager::particle_draw_info& p) {
          std::string image_name = p.sprite_frame_name.empty() ? emitter.base_name() : p.sprite_frame_name;
          auto image = resolve_particle_image(r, emitter, image_name, am, s);
          if (!image)
            return;

          float half = p.size * 0.5f;
          rect world_rect{{p.world_position.x - half, p.world_position.y - half},
              {p.world_position.x + half, p.world_position.y + half}};
          if (world_rect.max.x < camera_rect.min.x || world_rect.min.x > camera_rect.max.x ||
              world_rect.max.y < camera_rect.min.y || world_rect.min.y > camera_rect.max.y)
            return;

          ImVec2 c1 = to_clip({world_rect.min.x, world_rect.min.y});
          ImVec2 c2 = to_clip({world_rect.max.x, world_rect.min.y});
          ImVec2 c3 = to_clip({world_rect.max.x, world_rect.max.y});
          ImVec2 c4 = to_clip({world_rect.min.x, world_rect.max.y});

          transparent_particle_entry entry;
          entry.depth = base_depth;
          entry.tex = image->albedo;
          entry.verts[0] = {
              c1.x, c1.y, image->uv.min.x, image->uv.min.y, base_depth, p.tint.r, p.tint.g, p.tint.b, p.tint.a};
          entry.verts[1] = {
              c2.x, c2.y, image->uv.max.x, image->uv.min.y, base_depth, p.tint.r, p.tint.g, p.tint.b, p.tint.a};
          entry.verts[2] = {
              c3.x, c3.y, image->uv.max.x, image->uv.max.y, base_depth, p.tint.r, p.tint.g, p.tint.b, p.tint.a};
          entry.verts[3] = {
              c4.x, c4.y, image->uv.min.x, image->uv.max.y, base_depth, p.tint.r, p.tint.g, p.tint.b, p.tint.a};
          out.push_back(entry);
        });
      });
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
  float _pad3[2];
};
static_assert(sizeof(gpu_light_uniform) == 64, "keep gpu_light_uniform a whole number of 16-byte std140 groups");

struct gpu_lighting_uniforms {
  float camera_x, camera_y, camera_zoom, _pad0;
  float viewport_width, viewport_height, _pad1, _pad2;
  int32_t light_count;
  int32_t _pad2b[3];
  gpu_light_uniform lights[kMaxLights];
};

// Populates whichever of gpu_shader_desc::bytecode (SPIR-V, sdl3_gpu_renderer)
// / glsl_es300_source (web_deferred_renderer) each enabled GPU backend
// needs, so this one function serves every backend without render_viewport_
// deferred() itself needing to know which concrete backend is active --
// see deferred_renderer.hpp's doc comment on gpu_shader_desc::glsl_es300_source.
gpu_pipeline_desc geometry_pipeline_desc() {
  gpu_pipeline_desc desc;
  desc.vertex_shader.stage = gpu_shader_desc::shader_stage::vertex;
  desc.fragment_shader.stage = gpu_shader_desc::shader_stage::fragment;
#ifdef GENIE_SDL3_GPU_ENABLED
  desc.vertex_shader.bytecode = geometry_vert_spv();
  desc.fragment_shader.bytecode = geometry_frag_spv();
#endif
#ifdef GENIE_WEB_DEFERRED_ENABLED
  desc.vertex_shader.glsl_es300_source = std::string(web_gbuffer_shaders::kGeometryVertSrc);
  desc.fragment_shader.glsl_es300_source = std::string(web_gbuffer_shaders::kGeometryFragSrc);
#endif
#ifdef GENIE_SDL3_GL_ENABLED
  desc.vertex_shader.glsl_desktop_source = std::string(gl_gbuffer_shaders::kGeometryVertSrc);
  desc.fragment_shader.glsl_desktop_source = std::string(gl_gbuffer_shaders::kGeometryFragSrc);
#endif
  desc.fragment_shader.sampler_count = 3; // albedo, normal, depth
  desc.vertex_layout = {
      {gpu_vertex_attr::format::float2, static_cast<uint32_t>(offsetof(geometry_vertex, x))},
      {gpu_vertex_attr::format::float4, static_cast<uint32_t>(offsetof(geometry_vertex, u))},
      {gpu_vertex_attr::format::float2, static_cast<uint32_t>(offsetof(geometry_vertex, depth_bias))},
  };
  desc.vertex_stride = sizeof(geometry_vertex);
  desc.color_target_count = 3;
  desc.depth_test = true;
  desc.depth_write = true;
  return desc;
}

// ── Per-material shader binding (spec/07_rendering/DESIGN.md's "Material
// shaders" section) ───────────────────────────────────────────────────────────
//
// Customizes only geometry_pipeline_desc()'s fragment stage/sampler count/
// uniform size, per the resolved material_asset's shader_asset (if any) --
// the vertex shader, vertex layout, and 3-color-target + depth-stencil
// contract above stay fixed and shared by every material.

/// @brief Seconds since this process's first deferred-mode frame -- the
///        value bound to a `Time`-usage shader parameter. A plain
///        monotonic clock, not scene/simulation time (genie has no single
///        authoritative "scene clock" elsewhere to reuse instead).
float current_time_seconds() {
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
///        list -- shared by `material_geometry_pipeline_desc()` (pipeline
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
///        @p shader's (if non-null and it has a usable stage for whichever
///        backend is compiled in -- each backend's own field is only
///        overwritten when @p shader actually supplies one, so a
///        web-only or sdl3-only material shader still falls back to the
///        built-in fragment shader on the backend it doesn't cover).
///        `nullptr` (no shader assigned/resolved) returns the untouched
///        built-in pipeline -- zero behavior change from before this
///        feature existed.
gpu_pipeline_desc material_geometry_pipeline_desc(shader_asset* shader) {
  gpu_pipeline_desc desc = geometry_pipeline_desc();
  if (!shader)
    return desc;
#ifdef GENIE_SDL3_GPU_ENABLED
  if (!shader->fragment_spv().empty())
    desc.fragment_shader.bytecode = shader->fragment_spv();
#endif
#ifdef GENIE_WEB_DEFERRED_ENABLED
  if (!shader->fragment_es300_source().empty())
    desc.fragment_shader.glsl_es300_source = shader->fragment_es300_source();
#endif
  // 3 fixed (albedo/normal/depth, bindings 0-2) + this shader's own
  // declared additional textures (bindings 3+) -- see build_geometry_
  // textures()/shader_texture_desc's doc comment on why the fixed three
  // are never reordered or omitted.
  desc.fragment_shader.sampler_count = 3 + static_cast<uint32_t>(shader->texture_count());
  desc.fragment_shader.uniform_buffer_size = static_cast<uint32_t>(geometry_uniform_buffer_size(*shader));
  return desc;
}

/// @brief Packs @p shader's declared `"params"` list into a std140-layout
///        byte buffer for `draw_gpu()`'s geometry-pass fragment uniform
///        data. `Custom`-usage slots read their current value from @p
///        mat's `"shader_params"`; every other usage is computed fresh
///        from current render state (camera/viewport/@p primary_light,
///        the first `LightComponent` the lighting pass itself collected --
///        `nullptr` if the scene has none). A material's authoring shader
///        source is expected to declare its uniform block members in the
///        same order/types as this list -- the same hand-kept-in-sync
///        std140 contract spec/07_rendering/DESIGN.md's "Shaders" section
///        already documents for the existing lighting uniform struct.
std::vector<uint8_t> pack_geometry_uniforms(shader_asset& shader, material_asset& mat, float camera_x,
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
        if (auto* params_obj = mat.findField<dynamic_ptr>("shader_params"_key); params_obj && *params_obj) {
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
///        call needs: @p albedo_tex/@p normal_tex/@p depth_tex first
///        (bindings 0-2, identical to the no-shader path, always -- see
///        `shader_texture_desc`'s doc comment on why this order is never
///        reshuffled), then one entry per @p shader's declared
///        `"textures"` list (bindings 3+), resolved from @p mat's
///        `"shader_textures"` and falling back to @p white_tex when unset.
std::vector<ImTextureID> build_geometry_textures(wish::imgui_renderer& r, shader_asset& shader, material_asset& mat,
    const wish::context& s, ImTextureID albedo_tex, ImTextureID normal_tex, ImTextureID depth_tex,
    ImTextureID white_tex) {
  std::vector<ImTextureID> textures{albedo_tex, normal_tex, depth_tex};
  textures.reserve(3 + shader.texture_count());
  for (size_t i = 0; i < shader.texture_count(); ++i) {
    shader_texture_desc* desc = shader.texture_at(i);
    std::string slot_name = desc ? desc->get_as<std::string>("name"_key, "") : "";

    ImTextureID tex{};
    if (auto* textures_obj = mat.findField<dynamic_ptr>("shader_textures"_key); textures_obj && *textures_obj) {
      if (auto* tf = (*textures_obj)->findField<dynamic_ptr>(key_t{slot_name})) {
        auto* tex_asset = *tf ? dynamic_cast<texture_asset*>(tf->get()) : nullptr;
        if (tex_asset)
          tex = resolve_texture(r, *tex_asset, s);
      }
    }
    if (!tex)
      tex = white_tex;
    textures.push_back(tex);
  }
  return textures;
}

gpu_pipeline_desc lighting_pipeline_desc() {
  gpu_pipeline_desc desc;
  desc.vertex_shader.stage = gpu_shader_desc::shader_stage::vertex;
  desc.fragment_shader.stage = gpu_shader_desc::shader_stage::fragment;
#ifdef GENIE_SDL3_GPU_ENABLED
  desc.vertex_shader.bytecode = lighting_vert_spv();
  desc.fragment_shader.bytecode = lighting_frag_spv();
#endif
#ifdef GENIE_WEB_DEFERRED_ENABLED
  desc.vertex_shader.glsl_es300_source = std::string(web_gbuffer_shaders::kLightingVertSrc);
  desc.fragment_shader.glsl_es300_source = std::string(web_gbuffer_shaders::kLightingFragSrc);
#endif
#ifdef GENIE_SDL3_GL_ENABLED
  desc.vertex_shader.glsl_desktop_source = std::string(gl_gbuffer_shaders::kLightingVertSrc);
  desc.fragment_shader.glsl_desktop_source = std::string(gl_gbuffer_shaders::kLightingFragSrc);
#endif
  desc.fragment_shader.sampler_count = 3; // albedo, normal, depth G-buffers
  desc.fragment_shader.uniform_buffer_size = sizeof(gpu_lighting_uniforms);
  desc.vertex_layout = {
      {gpu_vertex_attr::format::float2, static_cast<uint32_t>(offsetof(fullscreen_vertex, x))},
      {gpu_vertex_attr::format::float2, static_cast<uint32_t>(offsetof(fullscreen_vertex, u))},
  };
  desc.vertex_stride = sizeof(fullscreen_vertex);
  desc.color_target_count = 1;
  desc.depth_test = false;
  desc.depth_write = false;
  return desc;
}

// Milestone (f)'s alpha-blended particle pass: depth-tests (not writes)
// against the geometry pass's reused depth attachment (occluded by opaque
// scene geometry) and blends onto the lighting pass's already-composited
// 1-color target (loaded, not cleared) -- see render_viewport_deferred()'s
// particle-pass call site for the begin_gpu_pass()/gpu_pass_desc wiring
// that makes this depth/color reuse work.
gpu_pipeline_desc particle_pipeline_desc() {
  gpu_pipeline_desc desc;
  desc.vertex_shader.stage = gpu_shader_desc::shader_stage::vertex;
  desc.fragment_shader.stage = gpu_shader_desc::shader_stage::fragment;
#ifdef GENIE_SDL3_GPU_ENABLED
  desc.vertex_shader.bytecode = particle_vert_spv();
  desc.fragment_shader.bytecode = particle_frag_spv();
#endif
#ifdef GENIE_WEB_DEFERRED_ENABLED
  desc.vertex_shader.glsl_es300_source = std::string(web_gbuffer_shaders::kParticleVertSrc);
  desc.fragment_shader.glsl_es300_source = std::string(web_gbuffer_shaders::kParticleFragSrc);
#endif
#ifdef GENIE_SDL3_GL_ENABLED
  desc.vertex_shader.glsl_desktop_source = std::string(gl_gbuffer_shaders::kParticleVertSrc);
  desc.fragment_shader.glsl_desktop_source = std::string(gl_gbuffer_shaders::kParticleFragSrc);
#endif
  desc.fragment_shader.sampler_count =
      1; // albedo only -- unlit (spec/19_particles/DESIGN.md).
  desc.vertex_layout = {
      {gpu_vertex_attr::format::float2, static_cast<uint32_t>(offsetof(particle_vertex, x))},
      {gpu_vertex_attr::format::float3, static_cast<uint32_t>(offsetof(particle_vertex, u))},
      {gpu_vertex_attr::format::float4, static_cast<uint32_t>(offsetof(particle_vertex, r))},
  };
  desc.vertex_stride = sizeof(particle_vertex);
  desc.color_target_count = 1;
  desc.depth_test = true;
  desc.depth_write = false;
  desc.blend_enabled = true;
  return desc;
}

#endif // GENIE_SDL3_GPU_ENABLED || GENIE_WEB_DEFERRED_ENABLED || GENIE_SDL3_GL_ENABLED

// Input (spec/12_input/DESIGN.md's "Multitouch, accelerometer, and gestures"
// section): bridges a web_input_source-capable renderer's browser-reported
// touch/motion samples into input_manager before tick() resolves this frame's
// actions. dynamic_cast<web_input_source*>(&r) mirrors the existing
// dynamic_cast<deferred_capable_renderer*>(&r) capability check elsewhere in
// this file -- sdl3_gpu_renderer doesn't implement the interface, so this
// naturally no-ops there (it feeds input_manager by sampling SDL3's own
// touch/sensor APIs directly instead).
void ingest_web_input_if_available(wish::imgui_renderer& r, input_manager& mgr) {
  auto* web_input = dynamic_cast<web_input_source*>(&r);
  if (!web_input)
    return;
  mgr.ingest_web_touch_samples(web_input->poll_touch_samples());
  if (auto motion = web_input->poll_motion_sample())
    mgr.ingest_web_motion_sample(*motion);
}

/// @brief Runs `sync_image_pivots()` on every loaded scene -- every frame,
///        in edit and play mode, after simulation and before any Viewport
///        culls (spec/27_sprite_sorting/DESIGN.md section 6.5).
void sync_scene_image_pivots(const context& gs) {
  if (!gs.scene_manager || !gs.asset_manager)
    return;
  const animation_manager* anim_mgr = gs.animation_manager ? &*gs.animation_manager : nullptr;
  gs.scene_manager->for_each_scene(
      [&](key_t, scene& sc) { sync_image_pivots(sc, *gs.asset_manager, anim_mgr); });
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
  if (preroll >= 0.0f) {
    if (gs.physics_manager)
      gs.physics_manager->reset_clock(preroll);
    if (gs.animation_manager)
      gs.animation_manager->reset_clock(preroll);
    if (gs.particle_manager)
      gs.particle_manager->reset_clock(preroll);
    if (gs.coroutine_manager)
      gs.coroutine_manager->reset_clock(preroll);
    if (gs.script_manager)
      gs.script_manager->reset_clock(preroll);
  }
  if (!simulate) {
    // Edit mode (spec/23_scripting/DESIGN.md section 8.1): scripts only run
    // in play mode; returning to edit mode destroys their instances
    // (on_disable/on_destroy), as Unity does on exiting play mode.
    if (gs.script_manager && gs.simulation_now() == context::simulation_state::stopped)
      gs.script_manager->clear();
    if (gs.scene_manager && gs.audio_manager)
      gs.scene_manager->for_each_scene([&](key_t, scene& sc) { gs.audio_manager->tick(sc); });
    sync_scene_image_pivots(gs);
    return;
  }

  // Input (spec/12_input/DESIGN.md): session-global (no scene&), ticked before
  // physics so a script reacting to input this frame (e.g.
  // set_linear_velocity() from an "on_player_jump" handler) still lands
  // before physics steps this same frame. Ticked exactly once per frame
  // here, unlike every scene-scoped manager below -- there is only ever one
  // input_manager per session, not one per scene.
  if (gs.input_manager) {
    ingest_web_input_if_available(r, *gs.input_manager);
    gs.input_manager->tick();
  }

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
  if (gs.script_manager)
    gs.script_manager->tick();

  if (gs.coroutine_manager)
    gs.coroutine_manager->tick();

  if (!gs.scene_manager)
    return;

#ifdef GENIE_VIDEO_ENABLED
  auto* video_gpu = dynamic_cast<deferred_capable_renderer*>(&r);
#endif

  // Every loaded scene is ticked exactly once per frame here, regardless of
  // how many (if any) Viewport widgets currently display it -- render_viewport()
  // /render_viewport_forward()/render_viewport_deferred() (below) only draw
  // whatever state the scene is already in; they never advance simulation
  // themselves. A scene with zero Viewports is still simulated (unlike the
  // old per-Viewport-tick design), consistent with an ordinary game loop
  // decoupling simulation from rendering.
  gs.scene_manager->for_each_scene([&](key_t, scene& sc) {
    // Animation (spec/14_animation/DESIGN.md's "`animation_manager`" section):
    // ticked before physics/audio below, same relative order
    // render_viewport_forward()/_deferred() used to apply -- an animated
    // sprite's current frame must already be current by the time
    // render_viewport_forward()/_deferred() draw it later this frame.
    if (gs.animation_manager)
      gs.animation_manager->tick(sc);

    // Particles (spec/19_particles/DESIGN.md): same reasoning as animation
    // above.
    if (gs.particle_manager)
      gs.particle_manager->tick(sc);

#ifdef GENIE_VIDEO_ENABLED
    // Video (spec/16_video/DESIGN.md's "`video_asset` + `video_component`"
    // section): same reasoning as animation above. video only produces a
    // texture on a deferred_capable_renderer backend (sdl3_gpu/web_deferred) --
    // see resolve_video_image()'s doc comment -- so a null video_gpu here just
    // means take_orphaned_gpu_textures() below has nothing to hand off to;
    // tick() itself still runs regardless.
    if (gs.video_manager) {
      gs.video_manager->tick(sc);
      if (video_gpu) {
        for (void* handle : gs.video_manager->take_orphaned_gpu_textures())
          video_gpu->destroy_dynamic_texture(handle);
      }
    }
#endif

    // Physics (spec/11_physics/DESIGN.md's "`physics_manager`" section):
    // stepped before audio so a body that moved this frame is already at its
    // post-step position by the time audio reads world_transform() for
    // spatialization.
    if (gs.physics_manager)
      gs.physics_manager->tick(sc);

    // Nav mesh dynamic obstacles (spec/17_navigation/DESIGN.md): ticked right
    // after physics so a physics-driven door/enemy has already moved this frame
    // before nav_manager evaluates which cells it currently blocks. Only syncs
    // the dynamic-obstacle overlay onto whatever grid bake() last produced --
    // never bakes/rebakes on its own.
    if (gs.nav_manager)
      gs.nav_manager->tick(sc);

    // Audio (spec/10_audio/DESIGN.md's "`audio_manager`" section).
    if (gs.audio_manager)
      gs.audio_manager->tick(sc);
  });

  // Scripts' late phase: on_late_tick, genie.send messages, script-published
  // channels, deferred destroy/load (spec/23_scripting/DESIGN.md section 8.2).
  if (gs.script_manager)
    gs.script_manager->late_tick();

  sync_scene_image_pivots(gs);
}

std::pair<int32_t, int32_t> resolve_viewport_size(const wish::ui_element& node) {
  int32_t width = node.get_as<int32_t>("width"_key, 0);
  int32_t height = node.get_as<int32_t>("height"_key, 0);
  if (width < 0 || height < 0) {
    // Fill mode (spec/06_viewport/DESIGN.md "Fields"): a negative axis takes
    // whatever content region is left in the enclosing window, so a docked
    // Scene panel's viewport follows the panel's size.
    ImVec2 avail = ImGui::GetContentRegionAvail();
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

void render_viewport(wish::imgui_renderer& r, const wish::ui_element& node, const wish::context& s) {
  auto mode = node.get_as<key_t>("render_mode"_key, "Forward"_key);
  if (mode.id == "Deferred"_key.id) {
    render_viewport_deferred(r, node, s);
    return;
  }
  render_viewport_forward(r, node, s);
}

void render_viewport_forward(wish::imgui_renderer& r, const wish::ui_element& node, const wish::context& s) {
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

  scene_ptr sc = gs.scene_manager->find(key_t{scene_name});
  if (!sc) {
    reserve();
    return;
  }

  ImTextureID target_tex = r.begin_render_target(width, height);
  if (!target_tex) {
    reserve();
    return;
  }

  if (gs.event_manager)
    gs.event_manager->dispatch({"scene_will_render"_key});

  // Per-texture filtering registered by resolve_atlas_page_texture().
  auto* gpu_for_filter = dynamic_cast<deferred_capable_renderer*>(&r);

  vec2 camera_pos = as_vector<vec2>(node["camera_position"_key]);
  float camera_x = camera_pos.x;
  float camera_y = camera_pos.y;
  float camera_zoom = node.get_as<float>("camera_zoom"_key, 1.0f);
  if (camera_zoom <= 0.0f)
    camera_zoom = 1.0f;

  const bool game_view = node.get_as<bool>("game_view"_key, false);
  game_camera game_cam;
  if (game_view) {
    game_cam = resolve_game_camera(*sc, float(width), float(height));
    if (game_cam.found) {
      camera_x = game_cam.position.x;
      camera_y = game_cam.position.y;
      camera_zoom = game_cam.zoom;
    }
  }

  // The viewport's base view (reference plane); each layer draws with its
  // own layer_view() of it (spec/25_camera_parallax/DESIGN.md section 5).
  // World -> screen, top-left origin (matches ImGui's own Y-down convention).
  const view_2d base_view{{camera_x, camera_y}, camera_zoom, {float(width), float(height)}, {}};

  ImDrawList draw_list(ImGui::GetDrawListSharedData());
  draw_list._ResetForNewFrame();
  draw_list.PushClipRect(ImVec2(0.0f, 0.0f), ImVec2(float(width), float(height)));

  asset_manager* am = gs.asset_manager.get();

  // Animation/particle/video/physics/nav/audio are all ticked once per
  // frame per loaded scene by update_session() (called from each renderer
  // backend's render_server_frame(), before any Viewport renders) rather
  // than here -- see that function's doc comment. render_viewport_forward()
  // only draws whatever state the scene is already in.

#ifdef GENIE_VIDEO_ENABLED
  // video only produces a texture on a deferred_capable_renderer backend
  // (sdl3_gpu/web_deferred) -- see resolve_video_image()'s doc comment --
  // so this cast is checked again per-object below rather than bailing out
  // of the whole viewport here, matching this function's existing "keep
  // drawing whatever else the scene has" tolerance for a single missing
  // capability.
  auto* video_gpu = dynamic_cast<deferred_capable_renderer*>(&r);
#endif

  // Accumulated per-cell draw data for the *current* layer only, sorted by
  // texture and emitted after the layer's own quad-tree walk finishes (see
  // below) -- reused across layer iterations to avoid a fresh allocation
  // per layer.
  std::vector<forward_quad_draw> layer_quads;
  sc->for_each_layer_ordered([&](key_t, layer& lyr) {
    if (!lyr.visible())
      return;
    if (!am)
      return;

    layer_quads.clear();
    const view_2d lv = layer_view(base_view, lyr);
    auto to_screen = [&](vec2 world) { return to_im(lv.to_screen(world)); };
    // A sorted layer (spec/27_sprite_sorting) draws in sort_cells() order,
    // its emitters' particles at their objects' places; a Depth layer keeps
    // the depth/texture sort below.
    const bool sorted = layer_sort_mode(lyr) != sort_mode::Depth;
    std::vector<mesh_cell_ref> cells = lyr.query(lv.visible_rect());
    if (sorted) {
      if (gs.particle_manager)
        add_emitter_cells(lyr, cells);
      sort_cells(lyr, cells);
    }
    for (const mesh_cell_ref& cell : cells) {
      object* obj = cell.obj;
      if (cell.cell_index == kEmitterCell) {
        if (auto* emitter = dynamic_cast<particle_emitter_component*>(
                obj->find_component("ParticleEmitterComponent"_key)))
          append_emitter_quads_forward(r, *obj, *emitter, *am, s, *gs.particle_manager, lv, layer_quads);
        continue;
      }
      auto* mesh = dynamic_cast<mesh_component*>(obj->find_component("MeshComponent"_key));
      if (!mesh)
        continue;

      // A VideoComponent takes precedence over an AnimatedMeshComponent,
      // which in turn takes precedence over a MaterialComponent, for
      // texture/tint resolution -- an object with more than one is unusual
      // but not rejected; the highest-precedence one simply wins (mirrors
      // object_passes_alpha_test()'s identical resolution order).
      std::optional<resolved_material_image> image;
      float tint_r = 1.0f, tint_g = 1.0f, tint_b = 1.0f, tint_a = 1.0f;
      auto* video_comp = dynamic_cast<video_component*>(obj->find_component("VideoComponent"_key));
      auto* anim_comp = dynamic_cast<animated_mesh_component*>(obj->find_component("AnimatedMeshComponent"_key));
#ifdef GENIE_VIDEO_ENABLED
      if (video_comp && gs.video_manager) {
        image = resolve_video_image(video_gpu, *gs.video_manager, obj->id());
      } else if (anim_comp && gs.animation_manager) {
#else
      (void)video_comp;
      if (anim_comp && gs.animation_manager) {
#endif
        image = resolve_animated_mesh_image(
            r, *anim_comp, *gs.animation_manager, obj->id(), *am, s);
        color4 anim_tint = anim_comp->color();
        tint_r = anim_tint.r;
        tint_g = anim_tint.g;
        tint_b = anim_tint.b;
        tint_a = anim_tint.a;
      } else {
        auto* mat_comp = dynamic_cast<material_component*>(obj->find_component("MaterialComponent"_key));
        if (!mat_comp)
          continue;
        material_asset* mat = mat_comp->resolved_material(*am);
        if (!mat)
          continue;
        image = resolve_material_image(r, *mat, *am, s);
        if (image) {
          color4 mat_tint = static_cast<color4>(color4_field_view((*mat)["color"_key]));
          tint_r = mat_tint.r;
          tint_g = mat_tint.g;
          tint_b = mat_tint.b;
          tint_a = mat_tint.a;
        }
      }
      if (!image)
        continue;

      rect local = mesh->local_cell_rect(cell.cell_index);
      transform2d world = obj->world_transform();
      ImVec2 p1 = to_screen(world.apply({local.min.x, local.min.y}));
      ImVec2 p2 = to_screen(world.apply({local.max.x, local.min.y}));
      ImVec2 p3 = to_screen(world.apply({local.max.x, local.max.y}));
      ImVec2 p4 = to_screen(world.apply({local.min.x, local.max.y}));

      // Grid cells share one material image, subdivided proportionally to
      // their (col, row) position -- see mesh_component::local_cell_rect()'s
      // doc comment for the matching world-space partition. The cell's UV
      // range is a lerp *within* the atlas image's own UV sub-rect
      // (image->uv), not the full [0,1] page range: a non-atlased texture
      // used to occupy a whole page, but now every material samples some
      // sub-rect of a shared page.
      int32_t cols = mesh->grid_cols();
      int32_t rows = mesh->grid_rows();
      cols = cols > 0 ? cols : 1;
      rows = rows > 0 ? rows : 1;
      int col = cell.cell_index % cols;
      int row = cell.cell_index / cols;
      float uv_w = image->uv.max.x - image->uv.min.x;
      float uv_h = image->uv.max.y - image->uv.min.y;
      ImVec2 uv1(image->uv.min.x + uv_w * float(col) / float(cols), image->uv.min.y + uv_h * float(row) / float(rows));
      ImVec2 uv3(image->uv.min.x + uv_w * float(col + 1) / float(cols),
          image->uv.min.y + uv_h * float(row + 1) / float(rows));
      ImVec2 uv2(uv3.x, uv1.y);
      ImVec2 uv4(uv1.x, uv3.y);

      ImU32 tint = ImGui::ColorConvertFloat4ToU32(ImVec4(tint_r, tint_g, tint_b, tint_a));

      // Same "read the object's own PoseComponent::depth, 0 if absent"
      // source render_viewport_deferred() already uses for its own quads --
      // see forward_quad_draw::depth's doc comment.
      auto* pose_comp = dynamic_cast<pose_component*>(obj->find_component("PoseComponent"_key));
      float depth = pose_comp ? pose_comp->depth() : 0.0f;

      layer_quads.push_back({image->albedo, p1, p2, p3, p4, uv1, uv2, uv3, uv4, tint, depth});
    }

    if (gs.particle_manager && !sorted)
      append_particle_quads_forward(r, lyr, *am, s, *gs.particle_manager, lv, layer_quads);

    // Primary sort: back-to-front by depth (descending), so overlapping
    // transparent quads within this layer -- particles, in practice, since
    // ordinary opaque mesh quads don't care about draw order -- composite
    // correctly via ImDrawList's own alpha blending (milestone (f);
    // spec/19_particles/DESIGN.md). Secondary sort (ties only, the common case
    // for same-depth opaque mesh quads sharing a page): by texture, so
    // ImGui's own ImDrawList still merges consecutive AddImageQuad calls
    // sharing one texture into a single ImDrawCmd -- preserves the batching
    // benefit the texture-only sort used to provide, without breaking
    // painter's-algorithm correctness for overlapping transparent ones.
    // Safe across the *whole* layer, not just adjacent cells:
    // spec/04_scene_graph/DESIGN.md's "Core types" section already documents
    // "objects within one layer render in no particular guaranteed order"
    // beyond what this sort now imposes -- only layer order itself (untouched
    // by this sort) is a real compositing guarantee otherwise, in the forward
    // path's ImDrawList-based compositing.
    if (!sorted) {
      std::stable_sort(layer_quads.begin(), layer_quads.end(),
          [](const forward_quad_draw& a, const forward_quad_draw& b) {
            return a.depth != b.depth ? a.depth > b.depth : a.tex < b.tex;
          });
    }
    // Pixel-art textures are point-sampled through ImGui's standard sampler
    // callbacks (platform_io.DrawCallback_SetSampler*), set by the SDL GPU
    // and OpenGL ImGui backends; a backend without them (wish's web draw
    // protocol) keeps linear sampling in this fallback path.
    const ImGuiPlatformIO& pio = ImGui::GetPlatformIO();
    const bool can_switch = pio.DrawCallback_SetSamplerNearest && pio.DrawCallback_SetSamplerLinear;
    bool sampling_nearest = false;
    for (auto& q : layer_quads) {
      q.nearest = gpu_for_filter && gpu_for_filter->filter_of(q.tex) == texture_filter::Nearest;
      if (can_switch && q.nearest != sampling_nearest) {
        draw_list.AddCallback(q.nearest ? pio.DrawCallback_SetSamplerNearest : pio.DrawCallback_SetSamplerLinear, nullptr);
        sampling_nearest = q.nearest;
      }
      draw_list.AddImageQuad(q.tex, q.p1, q.p2, q.p3, q.p4, q.uv1, q.uv2, q.uv3, q.uv4, q.tint);
    }
    if (sampling_nearest)
      draw_list.AddCallback(pio.DrawCallback_SetSamplerLinear, nullptr);
  });

  draw_list.PopClipRect();
  r.flush_draw_list(draw_list, width, height);
  r.end_render_target();

  if (gs.event_manager)
    gs.event_manager->dispatch({"scene_rendered"_key});

  // The resolved gamma post-process (spec/07_rendering/DESIGN.md's "Forward
  // pipeline" section): an SDL_SetTextureColorMod-level approximation (a flat
  // per-channel brightness multiply), applied here as the composite's tint
  // color instead of a literal SDL call, since imgui_renderer's public API has
  // no backend-specific texture handle to call SDL_SetTextureColorMod on --
  // ImGui::Image()'s tint_col parameter is itself a vertex-color multiply over
  // the sampled texture, the same effect SDL_SetTextureColorMod would have,
  // without genie needing raw SDL access.
  float gamma = node.get_as<float>("gamma"_key, 1.0f);
  ImVec4 tint_col = game_cam.found ? game_cam.tint : ImVec4(gamma, gamma, gamma, 1.0f);
  ImGui::ImageWithBg(
      target_tex, ImVec2(float(width), float(height)), ImVec2(0, 0), ImVec2(1, 1), game_cam.background, tint_col);

  // Grid + wireframe overlays (see their own doc comments) -- "Color/Normal/
  // Depth buffer" debug views have no meaning here (no G-buffer under
  // Forward) and degrade to this same normal composite, matching
  // render_viewport_deferred()'s own contract for a non-deferred-capable
  // renderer.
  const view_2d screen_view = on_item(base_view);
  if (!game_view && gs.editor_manager && gs.editor_manager->show_grid())
    render_grid_overlay(grid_view(const_cast<context&>(gs), key_t{scene_name}, screen_view));
  if (!game_view && gs.editor_manager && gs.editor_manager->current_debug_view() == viewport_debug_view::wireframe)
    render_wireframe_overlay(*sc, screen_view);
  if (!game_view && gs.editor_manager && gs.editor_manager->show_nav_overlay())
    render_nav_overlay(gs, *sc, screen_view);

  // Input/coroutines/physics/nav/audio are all ticked once per frame by
  // update_session() (see that function's doc comment), not here -- this
  // draw walk always reflects whatever state the most recent update_session()
  // call left the scene in, the same accepted one-frame-relative-to-input
  // lag the old per-Viewport tick already had for physics/audio.

  render_text_overlay(r, s, screen_view, *sc);
  publish_pointer_events(node, s, screen_view, *sc);
  if (game_view)
    return;
  render_viewport_icons(r, s, screen_view, *sc);
  render_selection_outline(s, screen_view, *sc);

  draw_and_handle_gizmo(node, s, screen_view, *sc, key_t{scene_name});
}

#if defined(GENIE_SDL3_GPU_ENABLED) || defined(GENIE_WEB_DEFERRED_ENABLED) || defined(GENIE_SDL3_GL_ENABLED)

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

  scene_ptr sc = gs.scene_manager->find(key_t{scene_name});
  if (!sc) {
    reserve();
    return;
  }

  auto* gpu = dynamic_cast<deferred_capable_renderer*>(&r);
  if (!gpu) {
    reserve();
    return;
  }

  gpu_target_group gbuffer = gpu->begin_gpu_pass(gpu_pass_desc{width, height, /*color_count=*/3, /*depth_stencil=*/true});

  if (gs.event_manager)
    gs.event_manager->dispatch({"scene_will_render"_key});

  vec2 camera_pos = as_vector<vec2>(node["camera_position"_key]);
  float camera_x = camera_pos.x;
  float camera_y = camera_pos.y;
  float camera_zoom = node.get_as<float>("camera_zoom"_key, 1.0f);
  if (camera_zoom <= 0.0f)
    camera_zoom = 1.0f;

  const bool game_view = node.get_as<bool>("game_view"_key, false);
  game_camera game_cam;
  if (game_view) {
    game_cam = resolve_game_camera(*sc, float(width), float(height));
    if (game_cam.found) {
      camera_x = game_cam.position.x;
      camera_y = game_cam.position.y;
      camera_zoom = game_cam.zoom;
    }
  }

  // The viewport's base view (reference plane); each layer draws with its
  // own layer_view() of it (spec/25_camera_parallax/DESIGN.md section 5).
  const view_2d base_view{{camera_x, camera_y}, camera_zoom, {float(width), float(height)}, {}};

  // World -> screen pixels (same convention as render_viewport_forward's
  // to_screen()) -> clip space (NDC in [-1,1]), screen Y mapped straight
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
  // (spec/07_rendering/DESIGN.md's "Material shaders" section) can read the
  // scene's first light while building each material's per-object uniform
  // buffer below -- the same walk also still feeds the lighting pass's own
  // uniforms unchanged, just done once instead of twice.
  gpu_lighting_uniforms uniforms{};
  uniforms.camera_x = camera_x;
  uniforms.camera_y = camera_y;
  uniforms.camera_zoom = camera_zoom;
  uniforms.viewport_width = float(width);
  uniforms.viewport_height = float(height);
  uniforms.light_count = 0;

  // Lights are projected into the reference plane with their own layer's
  // view (position and range), so the lighting shader's UV -> world
  // reconstruction from the base camera stays unchanged
  // (spec/25_camera_parallax/DESIGN.md section 6.6).
  sc->for_each_component<light_component>("LightComponent"_key, [&](layer& light_layer, object& obj,
                                                                     light_component& light) {
    if (uniforms.light_count >= kMaxLights)
      return;

    transform2d world = obj.world_transform();
    const vec2 light_pos = light_layer.layer_to_view({world.tx, world.ty}, base_view.camera);
    auto* pose_comp = dynamic_cast<pose_component*>(obj.find_component("PoseComponent"_key));
    float depth = pose_comp ? pose_comp->depth() : 0.0f;

    auto light_type = light.light_type();
    bool directional = light_type.id == "Directional"_key.id;
    bool ambient = light_type.id == "Ambient"_key.id;
    vec2 dir{0.0f, -1.0f};
    float dir_z = 0.0f;
    if (directional) {
      // "elevation" tilts the light toward the viewer side (+depth), so it
      // also lights flat, normal-less surfaces: xy scaled by cos, z = sin.
      dir = world.apply_vector({0.0f, -1.0f});
      float len = std::sqrt(dir.x * dir.x + dir.y * dir.y);
      if (len > 1e-6f)
        dir = {dir.x / len, dir.y / len};
      float elevation = light.elevation_radians();
      dir = {dir.x * std::cos(elevation), dir.y * std::cos(elevation)};
      dir_z = std::sin(elevation);
    }

    gpu_light_uniform& u = uniforms.lights[uniforms.light_count];
    u.pos_x = light_pos.x;
    u.pos_y = light_pos.y;
    u.pos_z = depth;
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
    ++uniforms.light_count;
  });
  const gpu_light_uniform* primary_light = uniforms.light_count > 0 ? &uniforms.lights[0] : nullptr;

  gpu_pipeline_id default_geom_pipeline = gpu->create_gpu_pipeline(geometry_pipeline_desc());
  ImTextureID flat_normal = gpu->create_solid_texture(128, 128, 255, 255);
  ImTextureID zero_depth = gpu->create_solid_texture(0, 0, 0, 255);
  ImTextureID white_tex = gpu->create_solid_texture(255, 255, 255, 255);

  // Accumulated across the *whole* scene (every visible layer), not
  // per-layer like the forward path's texture sort: the geometry pass's
  // overlap correctness comes from a real depth test on gl_FragDepth
  // (spec/07_rendering/DESIGN.md's "Geometry pass" section), not draw order, so
  // quads never need to stay in layer-relative submission order here -- a
  // strictly larger batching opportunity than the forward path gets. Flushed to
  // draw_gpu() once per batch after the walk below finishes.
  std::unordered_map<geometry_batch_key, std::vector<geometry_batch>, geometry_batch_key_hash> batches;

  // Milestone (f): collected across the *whole* scene like `batches` above,
  // but kept as a flat, order-preserving vector rather than folded into
  // `batches` -- particles render in a separate, later, alpha-blended pass
  // (after the lighting composite, see this function's particle-pass call
  // site below), not the opaque geometry pass `batches` feeds.
  std::vector<transparent_particle_entry> transparent_particles;

  asset_manager* am = gs.asset_manager.get();

  // Animation/particle/video are ticked once per frame per loaded scene by
  // update_session() (see that function's doc comment; same rationale as
  // render_viewport_forward()'s identical note), not here.

  // Per-layer depth slices (spec/27_sprite_sorting/DESIGN.md section 6.3):
  // every layer's depths map into its own slice, later layers nearer, so
  // layer order holds in Deferred as in Forward despite the shared depth
  // buffer and cross-layer batching.
  int32_t visible_layer_count = 0;
  sc->for_each_layer_ordered([&](key_t, layer& lyr) {
    if (lyr.visible())
      ++visible_layer_count;
  });
  int32_t visible_layer_index = 0;

  sc->for_each_layer_ordered([&](key_t, layer& lyr) {
    if (!lyr.visible())
      return;
    const depth_slice slice = layer_depth_slice(visible_layer_index++, visible_layer_count);
    if (!am)
      return;

    const view_2d lv = layer_view(base_view, lyr);
    auto to_clip = [&](vec2 world) { return to_im(lv.to_clip(world)); };

    // A sorted layer takes its draw order from sort_cells(), turned into
    // strictly increasing rank depths in its slice; emitters join as
    // kEmitterCell cells so their particles get their own rank (6.4).
    const bool sorted = layer_sort_mode(lyr) != sort_mode::Depth;
    std::vector<mesh_cell_ref> cells = lyr.query(lv.visible_rect());
    std::vector<sort_rank> ranks;
    std::unordered_map<const object*, float> emitter_depths;
    if (sorted) {
      if (gs.particle_manager)
        add_emitter_cells(lyr, cells);
      sort_cells(lyr, cells, &ranks);
      for (size_t i = 0; i < cells.size(); ++i) {
        if (cells[i].cell_index == kEmitterCell)
          emitter_depths[cells[i].obj] = slice.map(rank_depth(ranks[i]));
      }
    }
    for (size_t cell_pos = 0; cell_pos < cells.size(); ++cell_pos) {
      const mesh_cell_ref& cell = cells[cell_pos];
      if (cell.cell_index == kEmitterCell)
        continue;
      object* obj = cell.obj;
      auto* mesh = dynamic_cast<mesh_component*>(obj->find_component("MeshComponent"_key));
      if (!mesh)
        continue;
      const float depth_bias = sorted ? slice.map(rank_depth(ranks[cell_pos])) : slice.near_depth;
      const float depth_scale = sorted ? 0.0f : slice.size;

      // A VideoComponent takes precedence over an AnimatedMeshComponent,
      // which in turn takes precedence over a MaterialComponent, mirroring
      // render_viewport_forward()'s identical resolution order. Neither
      // integrates with the material shader system
      // (spec/14_animation/DESIGN.md's "Rendering integration & scope" section)
      // -- `mat` stays null for them, so the shader lookup below is skipped and
      // they always use the fixed pipeline.
      material_asset* mat = nullptr;
      std::optional<resolved_material_image> image;
      auto* video_comp = dynamic_cast<video_component*>(obj->find_component("VideoComponent"_key));
      auto* anim_comp = dynamic_cast<animated_mesh_component*>(obj->find_component("AnimatedMeshComponent"_key));
#ifdef GENIE_VIDEO_ENABLED
      if (video_comp && gs.video_manager) {
        image = resolve_video_image(gpu, *gs.video_manager, obj->id());
      } else if (anim_comp && gs.animation_manager) {
#else
      (void)video_comp;
      if (anim_comp && gs.animation_manager) {
#endif
        image = resolve_animated_mesh_image(
            r, *anim_comp, *gs.animation_manager, obj->id(), *am, s);
      } else {
        auto* mat_comp = dynamic_cast<material_component*>(obj->find_component("MaterialComponent"_key));
        if (!mat_comp)
          continue;
        mat = mat_comp->resolved_material(*am);
        if (!mat)
          continue;
        image = resolve_material_image(r, *mat, *am, s);
      }
      if (!image)
        continue;

      // Fixed albedo/normal/depth resolution -- identical whether or not a
      // shader is assigned (spec/07_rendering/DESIGN.md's "Material shaders"
      // section): these three always occupy sampler bindings 0-2, never
      // reordered or dropped by a material shader's own declared textures. A
      // channel this atlas doesn't have (image->normal/image->depth left at 0)
      // falls back to the same flat-normal/zero-depth placeholder an unset
      // normal_texture/depth_texture used before this material system's atlas
      // refactor.
      ImTextureID albedo_tex = image->albedo;
      ImTextureID normal_tex = image->normal ? image->normal : flat_normal;
      ImTextureID depth_tex = image->depth ? image->depth : zero_depth;

      // Per-material shader (spec/07_rendering/DESIGN.md's "Material shaders"
      // section): a resolved shader_asset swaps the geometry pass's fragment
      // stage and appends its declared textures/params to the draw_gpu() call
      // below; no shader (the common case, and every scene predating this
      // feature, plus every animated mesh -- see above) falls straight back to
      // the fixed 3-texture pipeline, unchanged from before.
      shader_asset* shader = mat ? mat->resolved_shader(*am) : nullptr;

      gpu_pipeline_id pipeline = default_geom_pipeline;
      std::vector<ImTextureID> textures{albedo_tex, normal_tex, depth_tex};
      std::vector<uint8_t> uniform_bytes;
      if (shader && mat) {
        pipeline = gpu->create_gpu_pipeline(material_geometry_pipeline_desc(shader));
        textures = build_geometry_textures(r, *shader, *mat, s, albedo_tex, normal_tex, depth_tex, white_tex);
        uniform_bytes =
            pack_geometry_uniforms(*shader, *mat, camera_x, camera_y, float(width), float(height), primary_light);
      }

      auto* pose_comp = dynamic_cast<pose_component*>(obj->find_component("PoseComponent"_key));
      float base_depth = pose_comp ? pose_comp->depth() : 0.0f;

      rect local = mesh->local_cell_rect(cell.cell_index);
      transform2d world = obj->world_transform();
      ImVec2 c1 = to_clip(world.apply({local.min.x, local.min.y}));
      ImVec2 c2 = to_clip(world.apply({local.max.x, local.min.y}));
      ImVec2 c3 = to_clip(world.apply({local.max.x, local.max.y}));
      ImVec2 c4 = to_clip(world.apply({local.min.x, local.max.y}));

      // Same grid-cell UV partition as render_viewport_forward, lerped
      // within the atlas image's own UV sub-rect rather than [0,1].
      int32_t cols = mesh->grid_cols();
      int32_t rows = mesh->grid_rows();
      cols = cols > 0 ? cols : 1;
      rows = rows > 0 ? rows : 1;
      int col = cell.cell_index % cols;
      int row = cell.cell_index / cols;
      float uv_w = image->uv.max.x - image->uv.min.x;
      float uv_h = image->uv.max.y - image->uv.min.y;
      float u0 = image->uv.min.x + uv_w * float(col) / float(cols);
      float v0 = image->uv.min.y + uv_h * float(row) / float(rows);
      float u1 = image->uv.min.x + uv_w * float(col + 1) / float(cols);
      float v1 = image->uv.min.y + uv_h * float(row + 1) / float(rows);

      // "emissive" (spec/26_genie_app_and_demos G3): from the animated mesh
      // or the material; video stays lit.
      float emissive = 0.0f;
      if (anim_comp && !video_comp)
        emissive = anim_comp->emissive();
      else if (mat)
        emissive = mat->emissive();
      emissive = std::clamp(emissive, 0.0f, 1.0f);

      geometry_vertex verts[4] = {
          {c1.x, c1.y, u0, v0, base_depth, emissive, depth_bias, depth_scale},
          {c2.x, c2.y, u1, v0, base_depth, emissive, depth_bias, depth_scale},
          {c3.x, c3.y, u1, v1, base_depth, emissive, depth_bias, depth_scale},
          {c4.x, c4.y, u0, v1, base_depth, emissive, depth_bias, depth_scale},
      };
      append_geometry_quad(batches, geometry_batch_key{pipeline, std::move(textures), std::move(uniform_bytes)}, verts);
    }

    if (gs.particle_manager) {
      append_particle_quads_transparent(r, lyr, *am, s, *gs.particle_manager, lv, slice,
          sorted ? &emitter_depths : nullptr, transparent_particles);
    }
  });

  // One draw_gpu() call per accumulated batch (chunk) instead of one per
  // quad -- see append_geometry_quad()'s and geometry_batch_key's doc
  // comments. On web_deferred_renderer, this collapses what used to be one
  // GEOMETRY_DRAW WebSocket message per quad into one per batch too, with
  // no wire-protocol change needed (gbuffer_geometry_draw::vertices/indices
  // are already generically-sized vectors).
  for (auto& [key, chunks] : batches) {
    for (auto& batch : chunks) {
      gpu->draw_gpu(key.pipeline, batch.vertices.data(), static_cast<int>(batch.vertices.size()), batch.indices.data(),
          static_cast<int>(batch.indices.size()), key.textures,
          key.uniform_bytes.empty() ? nullptr : key.uniform_bytes.data(), key.uniform_bytes.size());
    }
  }

  gpu->end_gpu_pass();

  gpu_target_group lit_targets =
      gpu->begin_gpu_pass(gpu_pass_desc{width, height, /*color_count=*/1, /*depth_stencil=*/false});

  gpu_pipeline_id lit_pipeline = gpu->create_gpu_pipeline(lighting_pipeline_desc());
  ImTextureID albedo_g = gpu->gpu_target_texture(gbuffer, 0);
  ImTextureID normal_g = gpu->gpu_target_texture(gbuffer, 1);
  ImTextureID depth_g = gpu->gpu_target_texture(gbuffer, 2);

  static constexpr fullscreen_vertex kFullscreenVerts[4] = {
      {-1.0f, -1.0f, 0.0f, 0.0f},
      {1.0f, -1.0f, 1.0f, 0.0f},
      {1.0f, 1.0f, 1.0f, 1.0f},
      {-1.0f, 1.0f, 0.0f, 1.0f},
  };
  static constexpr uint16_t kFullscreenIndices[6] = {0, 1, 2, 0, 2, 3};
  gpu->draw_gpu(lit_pipeline, kFullscreenVerts, 4, kFullscreenIndices, 6, {albedo_g, normal_g, depth_g}, &uniforms,
      sizeof(uniforms));

  gpu->end_gpu_pass();

  // Milestone (f): alpha-blended particle pass, after the lighting
  // composite -- see particle_pipeline_desc()'s doc comment for why
  // (occluded by, but never occluding, opaque scene geometry) and
  // gpu_pass_desc::load_existing_color/depth_source for how this composites
  // onto lit_targets (the *same* cached target group the lighting pass just
  // wrote into, per pass_shape_key()'s shape-only cache key) while
  // depth-testing against gbuffer's already-populated depth attachment.
  // This call's position -- after the lighting pass's end_gpu_pass(), before
  // "scene_rendered" -- is itself the only thing guaranteeing correct
  // layering on the web backend too; see web_gbuffer_protocol.hpp's
  // message-order doc comment.
  if (!transparent_particles.empty()) {
    // Painter's algorithm, farthest first: particle-vs-particle blending
    // order comes from this CPU sort; particle-vs-opaque-geometry occlusion
    // comes independently from the real depth test above, regardless of
    // draw order.
    std::stable_sort(transparent_particles.begin(), transparent_particles.end(),
        [](const transparent_particle_entry& a, const transparent_particle_entry& b) { return a.depth > b.depth; });

    gpu_target_group particle_targets = gpu->begin_gpu_pass(gpu_pass_desc{width, height, /*color_count=*/1,
        /*depth_stencil=*/false, /*load_existing_color=*/true, /*depth_source=*/gbuffer});
    (void)particle_targets; // Same cached group as lit_targets -- composite_tex below needs no change.
    gpu_pipeline_id particle_pipeline = gpu->create_gpu_pipeline(particle_pipeline_desc());

    // One draw_gpu() call per maximal run of consecutive same-texture
    // entries -- never reordered across a depth-sort boundary, unlike
    // append_geometry_quad()'s free-reorder assumption (not applicable
    // here, see transparent_particle_entry's doc comment). Same
    // kMaxQuadsPerBatch limit as append_geometry_quad() (16-bit index
    // buffer) also starts a fresh run.
    std::vector<particle_vertex> run_verts;
    std::vector<uint16_t> run_indices;
    static constexpr uint16_t kQuadIndexOffsets[6] = {0, 1, 2, 0, 2, 3};
    ImTextureID run_tex = ImTextureID{};
    auto flush_run = [&] {
      if (run_verts.empty())
        return;
      gpu->draw_gpu(particle_pipeline, run_verts.data(), static_cast<int>(run_verts.size()), run_indices.data(),
          static_cast<int>(run_indices.size()), {run_tex});
      run_verts.clear();
      run_indices.clear();
    };
    for (const transparent_particle_entry& entry : transparent_particles) {
      if (entry.tex != run_tex || run_verts.size() + 4 > kMaxQuadsPerBatch * 4) {
        flush_run();
        run_tex = entry.tex;
      }
      auto base = static_cast<uint16_t>(run_verts.size());
      run_verts.insert(run_verts.end(), std::begin(entry.verts), std::end(entry.verts));
      for (uint16_t offset : kQuadIndexOffsets)
        run_indices.push_back(static_cast<uint16_t>(base + offset));
    }
    flush_run();

    gpu->end_gpu_pass();
  }

  if (gs.event_manager)
    gs.event_manager->dispatch({"scene_rendered"_key});

  // Debug view (editor_manager::viewport_debug_view, spec/09_editor/DESIGN.md):
  // "Color/Normal/Depth buffer" skip the lighting pass's result entirely
  // and composite one of the geometry pass's own three G-buffer attachments
  // instead -- gbuffer's textures are still valid to sample here (its own
  // render pass already ended above; gpu_target_texture() has the same
  // "read the finished pass's result" contract the lighting pass itself
  // just used for albedo_g/normal_g/depth_g). The lighting pass still runs
  // unconditionally either way -- this only changes which already-computed
  // texture gets shown, not the pipeline itself, keeping this a
  // single-branch change at the composite step rather than a restructure.
  ImTextureID composite_tex = gpu->gpu_target_texture(lit_targets, 0);
  if (gs.editor_manager && !game_view) {
    switch (gs.editor_manager->current_debug_view()) {
      case viewport_debug_view::color_buffer:
        composite_tex = gpu->gpu_target_texture(gbuffer, 0);
        break;
      case viewport_debug_view::normal_buffer:
        composite_tex = gpu->gpu_target_texture(gbuffer, 1);
        break;
      case viewport_debug_view::depth_buffer:
        composite_tex = gpu->gpu_target_texture(gbuffer, 2);
        break;
      default:
        break;
    }
  }
  float gamma = node.get_as<float>("gamma"_key, 1.0f);
  ImVec4 tint_col = game_cam.found ? game_cam.tint : ImVec4(gamma, gamma, gamma, 1.0f);
  // Every backend's passes leave the screen's top row at v=0 (see to_clip()
  // above), the same top-to-bottom order ImGui's Image expects -- no UV flip
  // needed here, matching render_viewport_forward()'s zero-flip
  // ImageWithBg() call.
  ImGui::ImageWithBg(
      composite_tex, ImVec2(float(width), float(height)), ImVec2(0, 0), ImVec2(1, 1), ImVec4(0, 0, 0, 0), tint_col);

  // Grid + wireframe overlays -- see render_viewport_forward()'s identical
  // call site (right after its own composite) for the shared rationale.
  const view_2d screen_view = on_item(base_view);
  if (!game_view && gs.editor_manager && gs.editor_manager->show_grid())
    render_grid_overlay(grid_view(const_cast<context&>(gs), key_t{scene_name}, screen_view));
  if (!game_view && gs.editor_manager && gs.editor_manager->current_debug_view() == viewport_debug_view::wireframe)
    render_wireframe_overlay(*sc, screen_view);
  if (!game_view && gs.editor_manager && gs.editor_manager->show_nav_overlay())
    render_nav_overlay(gs, *sc, screen_view);

  // Input/coroutines/physics/nav/audio are ticked once per frame by
  // update_session() -- see render_viewport_forward()'s identical note.

  render_text_overlay(r, s, screen_view, *sc);
  publish_pointer_events(node, s, screen_view, *sc);
  if (game_view)
    return;
  render_viewport_icons(r, s, screen_view, *sc);
  render_selection_outline(s, screen_view, *sc);

  draw_and_handle_gizmo(node, s, screen_view, *sc, key_t{scene_name});
}

#else // !(GENIE_SDL3_GPU_ENABLED || GENIE_WEB_DEFERRED_ENABLED || GENIE_SDL3_GL_ENABLED)

// With neither GPU backend compiled in, no backend can ever implement
// deferred_capable_renderer, so this reproduces the same reserve-space
// no-op contract directly rather than pulling in genie_shaders.hpp/
// web_gbuffer_shaders.hpp -- keeps glslc off the default build's dependency
// list entirely (spec/07_rendering/DESIGN.md's "Deferred pipeline" section).
void render_viewport_deferred(wish::imgui_renderer&, const wish::ui_element& node, const wish::context&) {
  auto [width, height] = resolve_viewport_size(node);
  if (width > 0 && height > 0)
    ImGui::Dummy(ImVec2(float(width), float(height)));
}

#endif // GENIE_SDL3_GPU_ENABLED || GENIE_WEB_DEFERRED_ENABLED || GENIE_SDL3_GL_ENABLED

} // namespace bdg::genie

#endif // WISH_IMGUI_ENABLED
