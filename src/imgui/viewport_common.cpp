// MIT License © 2026 Binary Dice Games
/**
 * @file viewport_common.cpp
 * @brief Texture resolution, view helpers and the game camera shared by the
 *        Viewport files.
 */
#include "src/imgui/viewport_common.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/assets/texture_asset.hpp"
#include "src/math/view_2d.hpp"
#include "src/particle/particle_emitter_component.hpp"
#include "src/particle/particle_manager.hpp"
#include "src/perf/memory_report.hpp"
#include "src/perf/perf_monitor.hpp"
#include "src/render/deferred_renderer.hpp"
#include "src/render/texture_streamer.hpp"
#include "src/scene/camera_component.hpp"
#include "src/scene/component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/sort_order.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/text_component.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/server/genie_context.hpp"
#include "src/video/video_manager.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/imgui/asset_preview.hpp"
#endif

#include <context/file_service.hpp>
#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#ifdef WISH_IMGUI_ENABLED

namespace bdg::genie::viewport {

using namespace bdg::bison;
namespace wish = bdg::wish;


const std::vector<std::string>& image_extensions() {
  static const std::vector<std::string> kExtensions{"png", "jpg", "jpeg", "bmp", "gif", "webp", "tga"};
  return kExtensions;
}

ImTextureID resolve_texture(wish::imgui_renderer& r, texture_asset& tex, const wish::context& s) {
  auto* gpu = dynamic_cast<deferred_capable_renderer*>(&r);
  const uint64_t epoch = gpu ? gpu->texture_epoch() : 0;
  if (tex.texture_id() && tex.texture_epoch() == epoch)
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
  tex.set_texture_id(id, epoch);
  return id;
}

ImTextureID resolve_atlas_page_texture(wish::imgui_renderer& r, atlas_asset& atlas,
    const std::string& atlas_relative_path, atlas_channel channel, int32_t page_index, const wish::context& s) {
  auto* gpu = dynamic_cast<deferred_capable_renderer*>(&r);
  atlas.sync_page_textures(gpu ? gpu->texture_epoch() : 0);
  ImTextureID cached = atlas.cached_page_texture(channel, page_index);
  if (cached)
    return cached;
  std::string page_path = atlas_page_relative_path(atlas_relative_path, channel, page_index);
  // On screen an image not loaded yet appears some frames later, rather than
  // being decoded here (spec/66 AST-1).
  texture_streamer* streamer = gpu ? &gpu->state<texture_streamer>() : nullptr;
  if (streamer && (!streamer->enabled() || gpu->state<offscreen_slot>().capture))
    streamer = nullptr;
  if (streamer && streamer->waiting(page_path))
    return ImTextureID{};
  auto full_path = wish::file_service::resolve_or_fetch(
      page_path, s.resource_dir, s.allow_absolute_paths, s.allow_url_fetch, image_extensions());
  if (full_path.empty())
    return ImTextureID{};
  // The renderer caches by path; the atlas asks again after a reload.
  if (gpu) {
    gpu->release_stale_texture(full_path.string());
    atlas.sync_page_textures(gpu->texture_epoch()); // that may have released one
    if (streamer && !gpu->has_cached_texture(full_path.string()) && streamer->request(full_path.string(), page_path))
      return ImTextureID{};
  }
  ImTextureID id = r.get_or_load_texture(full_path.string(), s.resource_dir, &s.embedded_crc32s);
  if (id) {
    // The atlas's own "filter", and the mipmaps its padding allows.
    if (gpu)
      gpu->set_texture_filter(id, atlas.filter(), static_cast<uint8_t>(atlas.mip_levels()));
  }
  atlas.set_cached_page_texture(channel, page_index, id);
  return id;
}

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

void add_emitter_cells(layer& lyr, const particle_manager& particles, const view_2d& view,
    std::vector<mesh_cell_ref>& cells) {
  const rect camera = view.visible_rect();
  lyr.for_each_component<particle_emitter_component>(
      "ParticleEmitterComponent"_key, [&](object& obj, particle_emitter_component& emitter) {
        const std::optional<rect> live = particles.live_bounds(obj.id());
        // The test append_emitter_particle_quads() makes per particle.
        const bool standing = emitter.shape_upright();
        if (!live || live->max.x < camera.min.x || live->min.x > camera.max.x ||
            (!standing && (live->max.y < camera.min.y || live->min.y > camera.max.y)))
          return;
        cells.push_back({&obj, kEmitterCell});
      });
}

const std::vector<std::string>& font_extensions() {
  static const std::vector<std::string> kExtensions{"ttf", "otf"};
  return kExtensions;
}

void add_text_cells(layer& lyr, const view_2d& view, const rect& visible, std::vector<mesh_cell_ref>& cells) {
  // The index holds ground boxes: ask for every height the layer has, then
  // test each text at its own.
  rect reach = lyr.cull_rect(view, visible);
  reach.min = {std::min(reach.min.x, visible.min.x) - 1.0f, std::min(reach.min.y, visible.min.y) - 1.0f};
  reach.max = {std::max(reach.max.x, visible.max.x) + 1.0f, std::max(reach.max.y, visible.max.y) + 1.0f};
  std::vector<object*> near_view;
  lyr.query_texts(reach, near_view);
  for (object* obj : near_view) {
    const auto* text = obj->component_as<text_component>();
    if (!text || text->text().empty())
      continue;
    const rect box = obj->draw_transform().transform_rect(text->local_rect());
    const float height = view.level_height > 0.0f && view.pitch != view_pitch::side ? placed_height(*obj) : 0.0f;
    if (view.raised_reach(visible, height, height).intersects(box))
      cells.push_back({obj, kTextCell});
  }
}

bool face_in_sight(const view_2d& view, vec2 a, vec2 b, float bottom, float top) {
  const view_2d north = view.facing_north();
  auto at = [&](vec2 g, float z) { return north.to_screen_raised(g, {g.x, g.y - z}); };
  const vec2 quad[4] = {at(a, top), at(b, top), at(b, bottom), at(a, bottom)};
  float area = 0.0f;
  for (int i = 0; i < 4; ++i)
    area += quad[i].x * quad[(i + 1) % 4].y - quad[(i + 1) % 4].x * quad[i].y;
  return area > 1e-3f;
}

ImVec2 to_im(vec2 v) {
  return ImVec2(v.x, v.y);
}

vec2 to_vec(ImVec2 v) {
  return vec2{v.x, v.y};
}

view_2d on_item(view_2d base) {
  base.origin = to_vec(ImGui::GetItemRectMin());
  return base;
}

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

layer* owning_layer_of(object& obj) {
  auto ud = std::dynamic_pointer_cast<object_parent>(obj.getUserdata());
  return ud ? ud->owning_layer : nullptr;
}

bool in_locked_layer(object& obj) {
  layer* lyr = owning_layer_of(obj);
  return lyr && lyr->locked();
}

vec2 object_floor_offset(object& obj) {
  auto* pose = obj.component_as<pose_component>();
  return pose ? pose->sort_offset() : vec2{0.0f, 0.0f};
}

bool in_focus_row(const view_2d& view, vec2 floor, float level_height) {
  if (level_height <= 0.0f)
    return true;
  return grid_index(view.turn(floor).y, level_height) == grid_index(view.turn(view.camera).y, level_height);
}

transform2d shadow_plane_transform(const view_2d& view, object& obj, float lift) {
  transform2d out = obj.draw_transform();
  auto* pose = obj.component_as<pose_component>();
  const vec2 floor = out.apply(pose ? pose->sort_offset() : vec2{0.0f, 0.0f});
  out.tx += view.turn(floor).x - floor.x;
  out.ty += view.camera.y - lift - floor.y;
  return out;
}

bool sliced_out(const slice_cut& cut, object& obj) {
  const layer* lyr = owning_layer_of(obj);
  if (lyr && lyr->screen_space())
    return false;
  if (auto* map = obj.component_as<tilemap_component>(); map && !map->tile_sprite())
    return false;
  const vec2 at = obj.world_transform().apply({0.0f, 0.0f});
  return !cut.contains(at.x, at.y, height_of(obj));
}

bool face_sliced_out(
    const slice_cut& cut, const tilemap_component& map, const tileset_asset* ts, tile_coord cell, face_ref at) {
  if (map.tile_sprite())
    return false;
  const vec2 centre = map.world_transform().apply(map.grid(ts).cell_centre(cell));
  const float base = map.owner() ? placed_height(*map.owner()) : 0.0f;
  const float z = base + static_cast<float>(at.level) * map.level_unit();
  if (!slice_cut::within(cut.x, centre.x) || !slice_cut::within(cut.y, centre.y))
    return true;
  if (slice_cut::within(cut.z, z))
    return false;
  return !(cut.top_floors && cut.z && at.face == tile_face::floor && std::abs(z - cut.z->y) < slice_cut::kSlack);
}

view_2d object_view(const view_2d& base, object& obj) {
  layer* lyr = owning_layer_of(obj);
  view_2d view = lyr ? layer_view(base, *lyr) : base;
  if (view.level_height > 0.0f && (!lyr || !lyr->screen_space()))
    view.lift += placed_height(obj);
  return view;
}

view_2d standing_view(view_2d view, object& obj) {
  if (!view.needs_upright())
    return view;
  const auto* mesh = obj.component_as<sprite_component>();
  const auto* text = obj.component_as<text_component>();
  const bool flat = mesh ? mesh->flat_on_ground() : text && text->flat_on_ground();
  if (!flat)
    view.stand = obj.world_transform().apply(object_floor_offset(obj));
  return view;
}

// ── Game camera ──────────────────────────────────────────────────────────────
//
// A Viewport with `"game_view"` renders through the scene's active
// CameraComponent instead of its own camera fields, and hides every editor
// overlay (grid, gizmos, icons, selection outline).

game_camera resolve_game_camera(scene& sc, float width, float height, vec2 reference, bool expand) {
  // The height of the reference frame in the view: a view narrower than it
  // zooms out instead of cutting the sides.
  const float framed =
      expand && reference.x > 0.0f && reference.y > 0.0f ? std::min(height, width * reference.y / reference.x) : height;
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
    out.zoom = framed / (2.0f * size);
    out.height = height_of(obj);
    if (cam.pixel_snap()) {
      view_2d look;
      look.pitch = cam.pitch();
      look.heading = heading_for(cam.heading(), look.pitch);
      look.lift = -out.height;
      auto snapped = reference.x > 0.0f && reference.y > 0.0f
          ? camera_component::snap_to_reference(out.position, out.zoom, framed, reference.x, reference.y, look)
          : camera_component::snap_to_pixels(out.position, out.zoom, width, height, look);
      out.position = snapped.position;
      out.zoom = snapped.zoom;
      out.height = snapped.height;
    }
    out.whole_pixels = cam.pixel_snap() && cam.perspective() == 0.0f && std::abs(out.zoom - std::round(out.zoom)) < 1e-4f;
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

} // namespace bdg::genie::viewport

#endif // WISH_IMGUI_ENABLED
