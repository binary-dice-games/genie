// MIT License © 2026 Binary Dice Games
/// @file genie_ui_renderer.cpp
/// @brief Implements render_viewport() (spec/07_rendering/DESIGN.md's
///        "Deferred pipeline" section).
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/imgui/viewport_common.hpp"
#include "src/imgui/viewport_editor.hpp"
#include "src/render/geometry_batch.hpp"
#include "src/render/quad_emitters.hpp"
#include "src/render/viewport_pipelines.hpp"
#include "src/animation/property_animation_manager.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/assets/post_effect_asset.hpp"
#include "src/assets/shader_asset.hpp"
#include "src/config/config.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/events/event_manager.hpp"
#include "src/game_ui/ui_manager.hpp"
#include "src/i18n/localization_manager.hpp"
#include "src/imgui/light_selection.hpp"
#include "src/imgui/occlusion_pass.hpp"
#include "src/imgui/pipeline_library.hpp"
#include "src/imgui/render_settings.hpp"
#include "src/imgui/post_processing.hpp"
#include "src/imgui/shadow_pass.hpp"
#include "src/imgui/sight_pass.hpp"
#include "src/input/input_manager.hpp"
#include "src/loading/scene_loader.hpp"
#include "src/logging/genie_log.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/math/letterbox.hpp"
#include "src/math/view_2d.hpp"
#include "src/navigation/nav_manager.hpp"
#include "src/particle/particle_emitter_component.hpp"
#include "src/particle/particle_manager.hpp"
#include "src/perf/memory_report.hpp"
#include "src/perf/perf_monitor.hpp"
#include "src/persistence/save_manager.hpp"
#include "src/render/deferred_renderer.hpp"
#include "src/render/post_chain.hpp"
#include "src/scene/camera_component.hpp"
#include "src/scene/component.hpp"
#include "src/scene/cull_volumes.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/light_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/occluder_index.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/shown_image.hpp"
#include "src/scene/sort_order.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/text_component.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/tilemap_draw.hpp"
#include "src/scene/video_component.hpp"
#include "src/scene/vision_component.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/video/video_manager.hpp"
#include "src/vision/vision_manager.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/editor/animation_session.hpp"
#include "src/editor/prefab_commands.hpp"
#include "src/editor/sketch_tool.hpp"
#include "src/imgui/asset_preview.hpp"
#include "src/imgui/world_view.hpp"
#endif

#include <context/file_service.hpp>
#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#ifdef WISH_IMGUI_ENABLED

namespace bdg::genie {

using namespace bdg::bison;
namespace wish = bdg::wish;
using namespace viewport;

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
  struct capture_scope {
    offscreen_slot& slot;
    ~capture_scope() { slot.capture = nullptr; }
  } scope{dynamic_cast<deferred_capable_renderer&>(r).state<offscreen_slot>()};
  scope.slot.capture = &capture;
  render_viewport_deferred(r, *node, s);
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
    auto* text = obj.component_as<text_component>();
    if (!text)
      return std::nullopt;
    local = text->local_rect();
  } else if (cell.cell_index < kTilemapWallCell) {
    auto* mesh = obj.component_as<sprite_component>();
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

  // Set while render_scene_offscreen() draws this Viewport.
  offscreen_capture* const offscreen = gpu->state<offscreen_slot>().capture;
  // The time shaders see: an offscreen render may fix it.
  auto frame_time = [offscreen] {
    return offscreen && offscreen->view->fixed_inputs ? static_cast<float>(offscreen->view->fixed_inputs->time)
                                                      : current_time_seconds();
  };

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
      game_view || offscreen ? 0 : std::clamp(node.get_as<int32_t>("view"_key, 0), 0, kMaxSceneViews - 1);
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
  const int32_t solo_slot = gs.editor_manager && !offscreen ? gs.editor_manager->post_solo_slot() : -1;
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
  const uint64_t custom_key = offscreen ? offscreen->view->state_key : 0;
  const uint64_t node_key = offscreen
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
    if (game_view && !offscreen) {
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
    if (!offscreen || !last) {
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
  const int view_slot = offscreen ? offscreen->view->slot : scene_view * kSceneViewSlots;
  gpu_pass_desc gbuffer_desc{rw, rh, /*color_count=*/3};
  gbuffer_desc.slot = view_slot;
  gpu_target_group gbuffer = gpu->begin_gpu_pass(gbuffer_desc);

  // Offscreen renders (thumbnails, previews) are not the game's frames.
  if (gs.event_manager && !offscreen)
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
  if (!game_view && !offscreen && gs.editor_manager)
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
  if (offscreen && !game_view) {
    heading = offscreen->heading;
    if (is_diagonal(heading))
      pitch = view_pitch::isometric;
  }
  if (offscreen && offscreen->side) {
    pitch = view_pitch::side;
    camera_height = node.get_as<float>("camera_height"_key, 0.0f);
  }
#ifndef GENIE_PLAYER_ONLY
  if (!game_view && !offscreen && gs.editor_manager) {
    pitch = gs.editor_manager->scene_view_pitch(scene_view);
    if (pitch == view_pitch::side)
      camera_height = node.get_as<float>("camera_height"_key, 0.0f);
  }
  if (!game_view && !offscreen && gs.editor_manager && gs.editor_manager->view_perspective(scene_view)) {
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
    else if (!game_view && !offscreen && gs.editor_manager && gs.editor_manager->hide_nearer_slices(scene_view))
      base_view.near_row = facing_row(view_2d{{}, 1.0f, {}, {}, 0.0f, 1.0f, heading}, {}, {lh, lh},
          gs.editor_manager->tile_slice(slice_axis(pitch, heading)));
#endif
  }
  // How far above its layer's floor an object is drawn, per level.
  const float level_height = sc->cell_size();

  // Performance monitor (spec/38_performance_panel): offscreen thumbnail
  // renders are not part of the scene's numbers.
  perf::monitor& monitor = perf::monitor::instance();
  const bool measured = !offscreen && monitor.enabled() && monitor.in_frame();
  struct view_guard {
    bool active;
    ~view_guard() {
      if (active)
        perf::monitor::instance().end_view();
    }
  } view_scope{measured};
  draw_stats stats;
  if (measured)
    monitor.begin_view(game_view ? perf::kGameViewKey : perf::kSceneViewKey);
  std::optional<perf::scope> stage;
  auto enter = [&](perf::system_id id) {
    stage.reset();
    if (!offscreen)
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

  const render_settings& settings = gpu->state<render_settings_cache>().get();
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
  struct occlusion_candidate {
    int uniform_index = 0;
    float strength = 1, softness = 0;
  };
  std::vector<occlusion_candidate> occlusion_candidates;
  std::vector<occlusion_light> occlusion_lights;
  frame_occluders occluders; // occluder components read once for all of them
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
    if (settings.occlusion != occlusion_quality::Off && !ambient && light.occludes()) {
      occlusion_light ol;
      ol.id = static_cast<uint64_t>(obj.id().id);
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
          occluders.gather_slice(light_layer,
              grid_index(obj.world_transform().ty, level_height), level_height,
              {0.0f, camera_y + camera_height}, rect{{at.x - r, at.y - r}, {at.x + r, at.y + r}}, ol.edges);
        }
      } else {
        occluders.gather(light_layer, bounds_layer, ol.edges);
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
    if (settings.shadows != shadow_quality::Off && !ambient && light.casts_shadows() && row_casts) {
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
        settings.occlusion == occlusion_quality::Off ? 1 : occlusion_taps(settings.occlusion);
    viewer_rows =
        gather_sight_viewers(
        *sc, gs.asset_manager.get(), base_view, sight_mask, occlusion_lights, uniforms.sight, occluders);
  }

  // Build or reuse the occlusion rows and tell each light where its row is.
  ImTextureID occlusion_tex{};
  if (!occlusion_lights.empty()) {
    occlusion_result occ = build_occlusion_rows(
        *gpu, post_state_key, occlusion_lights, settings.occlusion_samples, settings.occlusion_bias,
        settings.occlusion_max_edges);
    occlusion_tex = occ.texture;
    uniforms.occlusion_samples = settings.occlusion_samples;
    uniforms.occlusion_bias = settings.occlusion_bias;
    uniforms.occlusion_taps = occlusion_taps(settings.occlusion);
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
  // Offscreen thumbnails and prefab editing: neither shows a game scene, and
  // with no lights it would render black, so give it a white ambient light.
  const auto* prefab_path = sc->findField<std::string>("prefab_path"_key);
  const bool prefab_stage = prefab_path && !prefab_path->empty();
  if ((offscreen || prefab_stage) && uniforms.light_count == 0) {
    gpu_light_uniform& u = uniforms.lights[0];
    u = gpu_light_uniform{};
    u.color_r = u.color_g = u.color_b = 1.0f;
    u.intensity = 1.0f;
    u.light_type = 2; // ambient
    u._pad0 = -1.0f;  // no shadow channel
    uniforms.light_count = 1;
  }
  const gpu_light_uniform* primary_light = uniforms.light_count > 0 ? &uniforms.lights[0] : nullptr;

  ImTextureID flat_normal = gpu->create_solid_texture(128, 128, 255, 255);
  ImTextureID white_tex = gpu->create_solid_texture(255, 255, 255, 255);

  // The frame's geometry in draw order (layers back to front, each in
  // sort_cells() order) as runs of consecutive same-state quads
  // (spec/28_unified_deferred_rendering/DESIGN.md section 3.1), drawn in
  // order after the walk below. Its storage is kept between frames.
  frame_builder& frame = gpu->state<frame_builder>();
  frame.begin(pipeline_library::builtin(*gpu, pipeline_key(pipeline_kind::geometry), geometry_pipeline_desc), white_tex,
      settings.batch_textures);
  if (measured)
    frame.stats = &stats;

  // Aux data for the chain's motion/depth/mask inputs (spec/34 DESIGN 3.5).
  aux_recorder& aux = frame.aux;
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
    frame.record_aux(true);
  }

  asset_manager* am = gs.asset_manager.get();
  const bool sprite_backlight = settings.sprite_backlight;
  const bool ambient_occlusion = settings.ambient_occlusion;

  // Layers drawn after post-processing (DESIGN 3.9) go to the overlay list,
  // drawn into its own G-buffer after the main lighting pass; with no chain
  // they draw in place like any layer.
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
    auto* video_comp = obj.component_as<video_component>();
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
#ifndef GENIE_PLAYER_ONLY
  if (!game_view && !offscreen && gs.editor_manager) {
    frame.cut = make_slice_cut(const_cast<context&>(gs), *sc);
    if (gs.editor_manager->show_tile_edges())
      if (const auto target = selected_tilemap(const_cast<context&>(gs)))
        frame.edges = {target->map, white_tex};
  }
#endif
  // What the cull volumes hide (spec/67_cull_volumes): in the game's own
  // views, and in Scene views that preview them.
  cull_volume_set scene_volumes;
  if (!offscreen && (game_view || (gs.editor_manager && gs.editor_manager->cull_preview())))
    scene_volumes = gather_cull_volumes(*sc, /*settled=*/!game_view);
  sc->for_each_layer_ordered([&](key_t layer_name, layer& lyr) {
    if (!lyr.visible() || !am || (offscreen && offscreen->skip_screen_space && lyr.screen_space())) {
      if (measured) {
        const size_t total = lyr.object_count();
        count(perf::counter_id::objects_total, static_cast<double>(total));
        layer_counts.push_back({layer_label(layer_name), static_cast<int32_t>(total), 0});
      }
      return;
    }
    const bool overlay_layer = split_overlay && lyr.after_post_processing();
    // Overlay layers are not in the aux targets (DESIGN 3.9).
    frame.set_overlay(overlay_layer);

    const cull_volume_set volumes = scene_volumes.for_layer(lyr);
    frame.volumes = volumes.empty() ? nullptr : &volumes;
    // How opaque sight tracking and the volumes leave an object. A sprite's
    // cells come in a row, so the last answer is kept.
    const object* faded = nullptr;
    float faded_alpha = 1.0f;
    const auto object_alpha = [&](const object& obj) {
      if (!game_view)
        return volumes.alpha_of(obj);
      if (faded != &obj) {
        faded = &obj;
        faded_alpha = sight_alpha(obj) * volumes.alpha_of(obj);
      }
      return faded_alpha;
    };

    const view_2d lv = layer_view(base_view, lyr);
    // Tilemap geometry first: both the shadow casters and the draw list
    // query the layer.
    sync_tilemap_geometry(lyr, *am);
    const double tile_time = frame_time();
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
      if (!offscreen)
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
        auto* cm = c.obj->component_as<sprite_component>();
        if (!cm || !cm->casts_shadows() || cm->flat_on_ground() || !visible_in_tree(*c.obj))
          continue;
        const float alpha = object_alpha(*c.obj);
        if (alpha <= 0.0f)
          continue;
        if (lv.pitch == view_pitch::side &&
            !in_focus_row(lv, c.obj->draw_transform().apply(object_floor_offset(*c.obj)), level_height))
          continue;
        if (frame.cut && frame.cut->hides() && sliced_out(*frame.cut, *c.obj))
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
                object_floor_offset(*c.obj), cv.shown)) {
          caster.alpha = alpha;
          shadow_rec->casters.push_back(caster);
        }
      }
      for (auto& [obj, chunks] : caster_chunks) {
        auto* map = obj->component_as<tilemap_component>();
        // A map's floor is flat; only its wall faces cast. From the
        // side its faces are the ground the game stands on, not casters.
        if (lv.pitch == view_pitch::side || !map || !map->casts_shadows() || (map->flat_on_ground() && !map->has_structure()) || !visible_in_tree(*obj))
          continue;
        const float alpha = object_alpha(*obj);
        if (alpha <= 0.0f)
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
          const map_cull cull = volumes.for_map(*map);
          for (const wall_draw& wall : built.walls) {
            if (wall.flat())
              continue;
            const float shown = cull.alpha(wall.cell, wall.at);
            if (shown <= 0.0f)
              continue;
            if (frame.cut && frame.cut->hides() && face_sliced_out(*frame.cut, *map, *ts, wall.cell, wall.at))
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
                    caster)) {
              caster.alpha = alpha * shown;
              shadow_rec->casters.push_back(caster);
            }
          }
          continue;
        }
        // A tile sprite is cut as one object.
        if (frame.cut && frame.cut->hides() && sliced_out(*frame.cut, *obj))
          continue;
        for (const tile_draw& tile : visible_tiles(*map, chunks, reach, tile_time, lv.heading)) {
          if (frame.cut && frame.cut->hides() && face_sliced_out(*frame.cut, *map, *ts, tile.cell, {}))
            continue;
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
                  *map, tile.cell, tile.local, tile_world, obj, entry->uv.min, entry->uv.max, calbedo, caster)) {
            caster.alpha = alpha;
            shadow_rec->casters.push_back(caster);
          }
        }
      }
    }
    auto to_clip = [&](vec2 world) { return to_im(lv.facing_north().to_clip(world)); };
    if (frame.recording_aux()) {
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
    if (!offscreen)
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
    expand_tilemap_cells(lyr, cells, view_rect, tile_vis, face_view_of(lv), &volumes);
    if (gs.particle_manager)
      add_emitter_cells(lyr, *gs.particle_manager, lv, cells, sc->vertical_physics());
    add_text_cells(lyr, lv, seen_rect, cells);
    // Before sorting: what is hidden costs nothing further on.
    if (!volumes.empty())
      std::erase_if(cells, [&](const mesh_cell_ref& c) { return object_alpha(*c.obj) <= 0.0f; });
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
      // Those the cull volumes hide are gone from the list already.
      const float seen_alpha = object_alpha(*obj);
      if (seen_alpha <= 0.0f)
        continue;
      if (shadow_rec)
        shadow_rec->object_alpha = seen_alpha;
      // Objects outside the sliced part of the grid (maps cull face by face).
      const float cut_alpha = frame.cut && sliced_out(*frame.cut, *obj) ? frame.cut->alpha : 1.0f;
      if (cut_alpha <= 0.0f)
        continue;
      frame.set_fade(seen_alpha * cut_alpha);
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
      frame.set_clip(cell_clip);
      if (frame.recording_aux()) {
        // The object's motion since last frame and its mask channels.
        const transform2d now = obj->draw_transform();
        const uint64_t id = static_cast<uint64_t>(obj->id());
        auto prev = aux_hist->transforms.find(id);
        aux.object_moved = prev != aux_hist->transforms.end();
        if (aux.object_moved)
          aux.now_to_prev = transform2d::compose(prev->second, now.inverse());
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
        if (auto* map = obj->component_as<tilemap_component>()) {
          std::vector<tile_draw> tiles;
          face_view shown = face_view_of(lv);
          std::optional<map_cull> cull;
          if (!volumes.empty() && cell.cell_index == kTilemapCell)
            shown.cull = &cull.emplace(volumes.for_map(*map));
          if (cell.cell_index == kTilemapCell) {
            tiles = visible_tiles(*map, tile_vis[obj], view_rect, tile_time, shown);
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
            append_tile_quads(r, *map, tiles, s, lv, frame, shadow_rec, facing_scale, ambient_occlusion);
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
            std::vector<wall_draw> walls = covered ? filter_walls(built->second.walls, seen, shown)
                                                   : visible_walls(*map, seen, tile_time, shown);
            const size_t under = order_walls(*map, walls, lv.heading, lv.camera, side_eye);
            count(perf::counter_id::tiles_drawn, static_cast<double>(walls.size()));
            const auto split = walls.begin() + static_cast<std::ptrdiff_t>(under);
            auto append_walls = [&](const std::vector<wall_draw>& faces) {
              append_wall_quads(r, *map, faces, s, lv, frame, facing_scale, shadow_rec, obj, ambient_occlusion);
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
        if (auto* map = obj->component_as<tilemap_component>()) {
          // As tiles: a run of the map's faces draws in one call.
          std::vector<wall_ref> run{{{cell.tile_x, cell.tile_y}, {static_cast<tile_face>(cell.face), cell.level}}};
          while (ci + 1 < cells.size() && cells[ci + 1].obj == obj && cells[ci + 1].cell_index == kTilemapWallCell) {
            ++ci;
            const mesh_cell_ref& next = cells[ci];
            run.push_back({{next.tile_x, next.tile_y}, {static_cast<tile_face>(next.face), next.level}});
          }
          const std::vector<wall_draw> walls = walls_at(*map, run, tile_time);
          count(perf::counter_id::tiles_drawn, static_cast<double>(walls.size()));
          append_wall_quads(r, *map, walls, s, lv, frame,
              sprite_backlight ? 0.5f * float(rh) / camera_zoom : 0.0f, shadow_rec, obj, ambient_occlusion);
        }
        continue;
      }
      if (cell.cell_index == kTextCell) {
        if (auto* text = obj->component_as<text_component>()) {
          const size_t before = stats.quads;
          append_text_quads(*gpu, s, *am, gs.localization_manager.get(), *obj, *text, lv, frame);
          count(perf::counter_id::text_glyphs, static_cast<double>(stats.quads - before));
        }
        continue;
      }
      if (cell.cell_index == kEmitterCell) {
        if (auto* emitter = obj->component_as<particle_emitter_component>()) {
          const size_t before = stats.quads;
          append_emitter_particle_quads(
              r, *obj, *emitter, *am, s, *gs.particle_manager, lv, frame, sc->vertical_physics());
          count(perf::counter_id::particles_drawn, static_cast<double>(stats.quads - before));
        }
        continue;
      }
      auto* mesh = obj->component_as<sprite_component>();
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

      std::vector<ImTextureID> textures;
      std::vector<uint8_t> uniform_bytes;
      sprite_program program;
      if (shader && vis.surface) {
        // A shader that fails, or has no form for this backend, leaves the
        // sprite to the built-in one.
        gpu_pipeline_id custom = nullptr;
        std::string shader_error;
        if (runs_on(*shader, *gpu)) {
          custom = pipeline_library::get(
              *gpu,
              pipeline_key(pipeline_kind::sprite, {shader->revision()}),
              [&] { return surface_geometry_pipeline_desc(shader); },
              [&] {
                return "sprite shader \"" + shader->get_as<std::string>("path"_key, "") +
                    "\" is drawn as the built-in one";
              },
              &shader_error);
        }
        if (custom) {
          textures = build_geometry_textures(r, *shader, *vis.surface, *am, s, albedo_tex, normal_tex, white_tex);
          uniform_bytes = pack_geometry_uniforms(
              *shader, *vis.surface, frame_time(), camera_x, camera_y, float(rw), float(rh), primary_light);
          program = {custom, textures, uniform_bytes};
        }
        if (offscreen && offscreen->view->report) {
          offscreen_report& report = *offscreen->view->report;
          ++(custom ? report.shader_draws : report.shader_fallbacks);
          if (!custom)
            report.error = shader_error;
        }
      }

      const quad_material material{albedo_tex, image->normal, program.pipeline ? &program : nullptr};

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
        append_perspective_quad(
            frame,
            material,
            draw,
            !mesh->flat_on_ground(),
            sprite_backlight && mesh->receives_shadows(),
            world.apply(object_floor_offset(*obj)),
            corners,
            uvs,
            tmpl,
            judged_x);
        if (shadow_rec && lv.pitch != view_pitch::side)
          shadow_rec->receive(make_shadow_receiver(*mesh, cell.cell_index, world, obj, vec2{u0, v0},
              vec2{u1, v1}, albedo_tex, object_floor_offset(*obj), vis.shown));
        else if (shadow_rec && in_focus_row(lv, world.apply(object_floor_offset(*obj)), level_height))
          shadow_rec->receive(make_shadow_receiver(*mesh, cell.cell_index,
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
      frame.append_quad(material, verts);
      if (shadow_rec && lv.pitch != view_pitch::side)
        shadow_rec->receive(make_shadow_receiver(*mesh, cell.cell_index, world, obj, vec2{u0, v0},
            vec2{u1, v1}, albedo_tex, object_floor_offset(*obj), vis.shown));
      else if (shadow_rec && in_focus_row(lv, world.apply(object_floor_offset(*obj)), level_height))
        shadow_rec->receive(make_shadow_receiver(*mesh, cell.cell_index,
            shadow_plane_transform(lv, *obj, lv.lift), obj, vec2{u0, v0}, vec2{u1, v1}, albedo_tex,
            object_floor_offset(*obj), vis.shown));
    }
    frame.volumes = nullptr;
  });

  if (measured) {
    monitor.set_layers(std::move(layer_counts));
    count(perf::counter_id::overdraw, stats.overdraw);
    count(perf::counter_id::textures_bound, static_cast<double>(stats.textures.size()));
    for (const geometry_list* list : {&frame.main, &frame.overlay}) {
      count(perf::counter_id::vertices, static_cast<double>(list->vertices.size()));
      count(perf::counter_id::triangles, static_cast<double>(list->vertices.size() / 2));
    }
    for (const shadow_layer& layer_record : shadow_layers)
      count(perf::counter_id::shadow_casters, static_cast<double>(layer_record.casters.size()));
  }
  enter(perf::system_id::geometry_pass);
  count_pass(static_cast<double>(frame.main.runs.size()));

  // One upload, then one draw call per run, in order.
  const geometry_buffer geometry = draw_geometry(*gpu, frame.main);

  gpu->end_gpu_pass();

  // Aux pass: the same runs, with motion/depth/mask (spec/34 DESIGN 3.5).
  gpu_target_group aux_targets = nullptr;
  if (aux_hist) {
    aux_hist->transforms = std::move(aux_transforms_now);
    aux_hist->base_prev = base_view;
    aux_hist->has_prev = true;
    gpu_pass_desc aux_desc{rw, rh, /*color_count=*/2};
    aux_desc.target_id = reserve_post_target(*gpu, post_state_key, kPostTargetAux);
    aux_targets = gpu->begin_gpu_pass(aux_desc);
    count_pass(
        static_cast<double>(draw_aux_geometry(
            *gpu,
            pipeline_library::builtin(*gpu, pipeline_key(pipeline_kind::aux), aux_pipeline_desc),
            frame.main,
            geometry)));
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
    sp.scale = settings.shadow_scale;
    sp.zoom = camera_zoom;
    sp.quality = settings.shadows;
    sp.max_casters = settings.shadow_max_casters;
    enter(perf::system_id::shadows);
    shadow_pass_result shadow_result = render_shadow_pass(*gpu, shadow_layers, shadow_lights, sp);
    count(perf::counter_id::render_passes, shadow_result.passes);
    count(perf::counter_id::draw_calls, shadow_result.draws);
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

  gpu_pipeline_id lit_pipeline = pipeline_library::builtin(*gpu,
      pipeline_key(pipeline_kind::lighting, {static_cast<uint64_t>(lit_format), static_cast<uint64_t>(lit_count)}),
      [&] { return lighting_pipeline_desc(lit_format, lit_count); });
  // The occlusion map, or an all-"no hit" texel when no light is occluded.
  const ImTextureID occlusion_binding = occlusion_tex ? occlusion_tex : gpu->create_solid_texture(255, 255, 255, 255);
  const ImTextureID window_binding = sight_window_tex ? sight_window_tex : gpu->create_solid_texture(0, 0, 0, 0);
  ImTextureID albedo_g = gpu->gpu_target_texture(gbuffer, 0);
  ImTextureID normal_g = gpu->gpu_target_texture(gbuffer, 1);
  ImTextureID facing_g = gpu->gpu_target_texture(gbuffer, 2);

  uniforms.single_target = lit_count == 1 ? 1 : 0;
  gpu->draw_gpu(lit_pipeline, kFullscreenQuad, 4, kFullscreenIndices, 6,
      {albedo_g, normal_g, shadow_mask_tex, facing_g, occlusion_binding, window_binding}, &uniforms, sizeof(uniforms));

  gpu->end_gpu_pass();

  if (gs.event_manager && !offscreen)
    gs.event_manager->dispatch({"scene_rendered"_key});

  // Layers drawn after post-processing: their own G-buffer and lighting
  // pass, laid over the chain's result by its present pass (DESIGN 3.9).
  ImTextureID overlay_lit{};
  bool overlay_premultiplied = false;
  if (post_plan.runs && !frame.overlay.runs.empty()) {
    gpu_pass_desc overlay_desc{rw, rh, /*color_count=*/3};
    overlay_desc.target_id = reserve_post_target(*gpu, post_state_key, kPostTargetOverlayGbuffer);
    gpu_target_group overlay_gbuffer = gpu->begin_gpu_pass(overlay_desc);
    draw_geometry(*gpu, frame.overlay);
    gpu->end_gpu_pass();
    count_pass(static_cast<double>(frame.overlay.runs.size()));
    // A HUD with nothing lit in it needs no lighting pass: its albedo is the
    // image, with colours weighted by coverage.
    overlay_premultiplied = frame.overlay.unlit();
    if (overlay_premultiplied) {
      overlay_lit = gpu->gpu_target_texture(overlay_gbuffer, 0);
    } else {
      gpu_pass_desc overlay_lit_desc{rw, rh, /*color_count=*/1};
      overlay_lit_desc.target_id = reserve_post_target(*gpu, post_state_key, kPostTargetOverlayLit);
      gpu_target_group overlay_lit_group = gpu->begin_gpu_pass(overlay_lit_desc);
      uniforms.single_target = 1;
      gpu->draw_gpu(pipeline_library::builtin(*gpu,
          pipeline_key(pipeline_kind::lighting, {static_cast<uint64_t>(gpu_target_format::RGBA8), 1}),
          [] { return lighting_pipeline_desc(); }), kFullscreenQuad, 4, kFullscreenIndices, 6,
          {gpu->gpu_target_texture(overlay_gbuffer, 0), gpu->gpu_target_texture(overlay_gbuffer, 1),
              gpu->create_solid_texture(0, 0, 0, 0), gpu->gpu_target_texture(overlay_gbuffer, 2), occlusion_binding,
              window_binding},
          &uniforms, sizeof(uniforms));
      gpu->end_gpu_pass();
      count_pass(1);
      overlay_lit = gpu->gpu_target_texture(overlay_lit_group, 0);
    }
  }

  // Post-processing chain (spec/34_post_processing/DESIGN.md section 4).
  gpu_target_group final_group = lit_targets;
  ImTextureID post_tex{};
  if (post_plan.runs) {
    enter(perf::system_id::post);
    post_frame_inputs in;
    in.overlay_lit = overlay_lit;
    in.overlay_premultiplied = overlay_premultiplied;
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
    in.time_seconds = frame_time();
    in.frame_index = gpu->frames_presented();
    if (offscreen && offscreen->view->fixed_inputs) {
      const offscreen_inputs& fixed = *offscreen->view->fixed_inputs;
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
    if (offscreen && offscreen->view->report) {
      offscreen_report& report = *offscreen->view->report;
      report.effects_run = post.effects_run;
      report.effects_failed = post.effects_failed;
      if (post.effects_failed > 0)
        report.error = post.error;
    }
    if (gs.event_manager && !offscreen)
      gs.event_manager->dispatch({"post_processed"_key});
  }

  // Offscreen capture (render_scene_offscreen()): read the final image back
  // and skip the window composite and every overlay.
  if (offscreen) {
    const offscreen_view& view = *offscreen->view;
    if (view.output_id) {
      const gpu_target_group copy =
          copy_to_target(*gpu, gpu->gpu_target_texture(final_group, 0), view.output_id, width, height);
      if (view.report)
        view.report->texture = gpu->gpu_target_texture(copy, 0);
    }
    offscreen->done = !view.readback || gpu->read_gpu_target(final_group, 0, *offscreen->rgba);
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
  const bool world_view = !game_view && !offscreen && gs.editor_manager && gs.editor_manager->show_world();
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
  // The grid gizmo takes the pointer before anything else of the view.
  gizmo_drag_state& view_state = gizmo_state_for(node);
  if (!game_view && gs.editor_manager)
    handle_grid_gizmo(view_state, const_cast<context&>(gs), screen_view);
  // The grid lies on the plane being edited: the gizmo's floor or slice. In
  // 3D, and from the side, with a cursor marking the pointer on it.
  const bool side_view = screen_view.pitch == view_pitch::side;
  const bool in_3d = !game_view && gs.editor_manager && gs.editor_manager->view_perspective(scene_view);
  if (!game_view && gs.editor_manager) {
    auto& mut_gs = const_cast<context&>(gs);
    const edit_plane plane = make_edit_plane(mut_gs, *sc, scene_key, screen_view);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), true);
    if (gs.editor_manager->show_grid() ||
        ((in_3d || side_view) && gs.editor_manager->show_tile_grid() && tile_tool_owns_clicks(mut_gs)))
      draw_plane_grid(dl, plane);
    if ((in_3d || side_view) && !view_state.grid_hovered)
      draw_plane_cursor(dl, plane);
    dl->PopClipRect();
  } else if (debug_tools && gs.editor_manager->show_grid()) {
    render_grid_overlay(grid_view(const_cast<context&>(gs), scene_key, screen_view), sc->cell_size());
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
  publish_pointer_events(*gpu, node, s, screen_view, *sc, ui_consumed);
#ifndef GENIE_PLAYER_ONLY
  if (game_view)
    return;
  if (gs.editor_manager && gs.editor_manager->sketch_mode()) {
    // Sketch mode: the sketch tools own the Scene view (no object picking,
    // gizmo or tile painting). Their state is the editor's, so only the
    // active view runs them.
    if (active_view && !view_state.grid_hovered)
      draw_and_handle_sketch_tool(node, s, screen_view);
    draw_grid_gizmo(view_state, const_cast<context&>(gs), screen_view);
    return;
  }
  handle_view_direction_keys(gs, scene_view);
  draw_view_compass(screen_view);
  const std::optional<slice_cut> cut =
      gs.editor_manager ? make_slice_cut(const_cast<context&>(gs), *sc) : std::nullopt;
  if (debug_tools && gs.editor_manager->show_side_walls())
    render_side_walls(*sc, screen_view, cut ? &*cut : nullptr);
  // Ramps look like floors in a flat top view: mark their slope.
  if (!gs.editor_manager->view_perspective(scene_view) && screen_view.pitch == view_pitch::top)
    render_ramp_arrows(*sc, screen_view, cut ? &*cut : nullptr);
  render_viewport_icons(r, s, screen_view, *sc);
  render_selection_outline(s, screen_view, *sc);

  // Its grid and ghosts reach past the view: keep them off the toolbar.
  ImGui::PushClipRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), true);
  draw_and_handle_tile_tool(r, node, s, screen_view, scene_view);
  if (gs.editor_manager) {
    auto& mut_gs = const_cast<context&>(gs);
    share_tile_guides(ImGui::GetWindowDrawList(), mut_gs, make_edit_plane(mut_gs, *sc, scene_key, screen_view), scene_view,
        ImGui::IsItemHovered() && !view_state.grid_hovered);
  }
  ImGui::PopClipRect();
  draw_and_handle_gizmo(node, s, screen_view, *sc, scene_key);
  if (gs.editor_manager)
    draw_grid_gizmo(view_state, const_cast<context&>(gs), screen_view);
  handle_asset_drop(s, screen_view, scene_key);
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
