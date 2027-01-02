// MIT License © 2026 Binary Dice Games
/// @file genie_ui_renderer.cpp
/// @brief Implements render_viewport() (spec/07_rendering/DESIGN.md's
///        "Deferred pipeline" section).
#include "src/imgui/genie_ui_renderer.hpp"
#include "src/imgui/viewport_common.hpp"
#include "src/imgui/viewport_editor.hpp"
#include "src/imgui/viewport_frame.hpp"
#include "src/animation/property_animation_manager.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/assets/post_effect_asset.hpp"
#include "src/config/config.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/events/event_manager.hpp"
#include "src/game_ui/ui_manager.hpp"
#include "src/i18n/localization_manager.hpp"
#include "src/imgui/render_settings.hpp"
#include "src/imgui/post_processing.hpp"
#include "src/imgui/touch_controls.hpp"
#include "src/input/input_manager.hpp"
#include "src/loading/scene_loader.hpp"
#include "src/logging/genie_log.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/math/letterbox.hpp"
#include "src/math/view_2d.hpp"
#include "src/navigation/nav_manager.hpp"
#include "src/perf/memory_report.hpp"
#include "src/perf/perf_monitor.hpp"
#include "src/persistence/save_manager.hpp"
#include "src/render/deferred_renderer.hpp"
#include "src/render/post_chain.hpp"
#include "src/render/quad_emitters.hpp"
#include "src/scene/camera_component.hpp"
#include "src/scene/component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/text_component.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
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
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <utility>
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

/// @brief The Viewport's `"reference_expand"`: the view fills the space it has
///        and frames at least the reference size (docs/platforms.md).
static bool reference_expand(const wish::ui_element& node) {
  return node.get_as<bool>("reference_expand"_key, false);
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
    if (const vec2 ref = reference_size(node); width < 0 && height < 0 && ref.x > 0.0f && ref.y > 0.0f &&
        !reference_expand(node)) {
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

void render_block_palette(wish::imgui_renderer& r, const wish::ui_element& node, const wish::context& s) {
  draw_block_palette(r, node, s);
}

void render_block_guide(wish::imgui_renderer& r, const wish::ui_element& node, const wish::context& s) {
  draw_block_guide(r, node, s);
}
#endif // GENIE_PLAYER_ONLY

void render_viewport(wish::imgui_renderer& r, const wish::ui_element& node, const wish::context& s) {
  // One pipeline (spec/28_unified_deferred_rendering/DESIGN.md): a legacy
  // "render_mode" field on the node is ignored.
  render_viewport_deferred(r, node, s);
}

#if defined(GENIE_SDL3_GPU_ENABLED) || defined(GENIE_SDL3_GL_ENABLED)

namespace {

/// The chain a view last planned, and what it was made from.
struct kept_plan {
  std::vector<post::resolved_slot> slots;
  post::plan_settings settings;
  std::shared_ptr<const post::post_plan> plan;
};
constexpr size_t kMaxKeptPlans = 64;

/// Of one renderer.
struct kept_plans {
  std::unordered_map<uint64_t, kept_plan> by_view;
};

/// @brief Plans @p cam's post-processing chain (spec/34_post_processing
///        DESIGN section 4 step 1): each slot's effect is requested from
///        @p am (asynchronously; unloaded effects are skipped this frame).
///
/// The plan is kept under @p key while the slots and the settings stay the
/// same (spec/66 GPU-5).
std::shared_ptr<const post::post_plan> plan_camera_post(camera_component& cam, asset_manager& am,
    deferred_capable_renderer& gpu, uint64_t key, int scene_w, int scene_h, int view_w, int view_h,
    bool internal_resolution, bool force_resolve, int32_t solo_slot = -1) {
  std::vector<post::resolved_slot> slots;
  // "render.post_processing" off (weak devices): no effects. HDR, tone mapping
  // and the internal resolution stay, as the picture is made for them.
  int32_t count = config::get_as<bool>("render.post_processing", true) ? cam.effect_count() : 0;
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
  auto& kept = gpu.state<kept_plans>().by_view;
  if (const auto it = kept.find(key); it != kept.end() && it->second.slots == slots && it->second.settings == settings)
    return it->second.plan;
  const auto made = std::make_shared<const post::post_plan>(post::plan_post_chain(slots, settings));
  const post::post_plan& plan = *made;
  if (kept.size() >= kMaxKeptPlans)
    kept.clear(); // views that are gone
  kept.insert_or_assign(key, kept_plan{std::move(slots), settings, made});
  // Each distinct warning once (a slot waiting for its asset is normal for a
  // few frames, so only warnings about loaded effects are logged).
  static std::set<std::string> logged;
  for (const std::string& warning : plan.warnings) {
    if (warning.find("not loaded") == std::string::npos && logged.insert(warning).second)
      log_warning(kLogRendering, "post-processing: " + warning);
  }
  if (plan.hdr_fallback && logged.insert("hdr-fallback").second)
    log_warning(kLogRendering, "post-processing: RGBA16F targets unsupported; HDR falls back to RGBA8");
  return made;
}

/// Fills in the view's camera and zoom, the render size, the camera's
/// post-processing chain and the keys of the state kept for this view.
void resolve_camera_and_chain(viewport_frame& f, const wish::ui_element& node, const std::string& scene_name) {
  const context& gs = f.gs;
  f.view.camera = as_vector<vec2>(node["camera_position"_key]);
  f.view.zoom = node.get_as<float>("camera_zoom"_key, 1.0f);
  if (f.view.zoom <= 0.0f)
    f.view.zoom = 1.0f;

  // The chain state is one (Viewport, camera) pair's. A Viewport node lives
  // as long as its window, so its address keys it; render_scene_offscreen()
  // builds a transient node per call, so an offscreen render is keyed by
  // scene and size instead.
  const uint64_t custom_key = f.offscreen ? f.offscreen->view->state_key : 0;
  const uint64_t node_key = f.offscreen
      ? static_cast<uint64_t>(std::hash<std::string>{}(scene_name)) * 31u + static_cast<uint64_t>(f.width)
      : static_cast<uint64_t>(reinterpret_cast<uintptr_t>(&node));

  game_camera& cam = f.camera;
  // Render size: the Viewport's, or the active camera's internal resolution
  // (spec/34_post_processing/DESIGN.md section 3.7).
  f.plan = std::make_shared<const post::post_plan>(); // no chain
#ifdef GENIE_PLAYER_ONLY
  constexpr int32_t solo_slot = -1;
#else
  // A debug aid for the views on screen, not for thumbnails and previews.
  const int32_t solo_slot = gs.editor_manager && !f.offscreen ? gs.editor_manager->post_solo_slot() : -1;
#endif
  if (f.game_view) {
    const bool expand = reference_expand(node);
    cam = resolve_game_camera(f.sc, float(f.width), float(f.height), reference_size(node), expand);
    if (cam.found && cam.component) {
      const vec2 internal = cam.component->internal_resolution();
      const bool has_internal = internal.x >= 1.0f && internal.y >= 1.0f;
      const int limit = f.settings.max_resolution;
      const int shorter = std::min(f.width, f.height);
      f.limited = !has_internal && limit > 0 && shorter > limit;
      if (f.limited) {
        // The same frame with fewer pixels: a zoom is pixels per unit.
        const float scale = float(limit) / float(shorter);
        f.rw = std::max(static_cast<int>(std::lround(float(f.width) * scale)), 1);
        f.rh = std::max(static_cast<int>(std::lround(float(f.height) * scale)), 1);
        cam = resolve_game_camera(f.sc, float(f.rw), float(f.rh), reference_size(node), expand);
      } else if (has_internal) {
        f.rw = static_cast<int>(internal.x);
        f.rh = static_cast<int>(internal.y);
        if (expand) {
          // Grow the longer axis to the view's shape: the pixels stay square.
          const float ratio = float(f.width) / float(std::max(f.height, 1));
          if (ratio > internal.x / internal.y)
            f.rw = static_cast<int>(std::lround(internal.y * ratio));
          else
            f.rh = static_cast<int>(std::lround(internal.x / ratio));
        }
        cam = resolve_game_camera(f.sc, float(f.rw), float(f.rh), expand ? internal : vec2{}, expand);
      }
      // A tinted camera with a layer drawn after post-processing runs a
      // resolve-only chain so that layer is never tinted (DESIGN 3.9).
      bool has_overlay_layer = false;
      f.sc.for_each_layer_ordered([&](key_t, layer& l) {
        if (l.visible() && l.after_post_processing())
          has_overlay_layer = true;
      });
      const ImVec4 t = cam.tint;
      const bool tinted = t.x != 1.0f || t.y != 1.0f || t.z != 1.0f;
      if (gs.asset_manager && cam.component)
        f.plan = plan_camera_post(*cam.component, *gs.asset_manager, f.gpu, node_key, f.rw, f.rh, f.width,
            f.height, has_internal || f.limited, has_overlay_layer && tinted, solo_slot);
    }
    if (cam.found) {
      f.view.camera.x = cam.position.x;
      f.view.camera.y = cam.position.y;
      f.view.zoom = cam.zoom;
    }
#ifndef GENIE_PLAYER_ONLY
  } else if (gs.editor_manager && gs.editor_manager->post_preview() &&
             gs.editor_manager->current_debug_view(f.scene_view) == viewport_debug_view::normal) {
    // Scene view preview (DESIGN 5.6): the active camera's chain over the
    // editor's own view, at the Viewport's size (no internal resolution).
    game_camera preview = resolve_game_camera(f.sc, float(f.width), float(f.height));
    if (preview.found && preview.component && gs.asset_manager) {
      f.plan = plan_camera_post(*preview.component, *gs.asset_manager, f.gpu, node_key, f.width, f.height,
          f.width, f.height, false, false, solo_slot);
      cam.component = preview.component;
      cam.object_id = preview.object_id;
      cam.exposure = preview.exposure;
      cam.filter_gamma = preview.filter_gamma;
      cam.tint = preview.tint;
      cam.clears = preview.clears;
      cam.background = preview.background;
    }
#endif // GENIE_PLAYER_ONLY
  }
  if (!f.plan->runs) {
    f.rw = f.width;
    f.rh = f.height;
  }
  f.state_key = custom_key ? custom_key : (node_key * 1099511628211ull) ^ cam.object_id;
  f.post_generation = cam.component ? cam.component->history_generation() : 0;
  // The window composite samples the targets at the end of the frame, so
  // Scene views of one size each need their own.
  constexpr int kSceneViewSlots = 16; // clear of the slots passes use themselves
  f.target_slot = f.offscreen ? f.offscreen->view->slot : f.scene_view * kSceneViewSlots;
}

/// Game UI layout (spec/44_game_ui section 5): Screen canvases follow the
/// game camera's view; the scene view reuses the last game view (else its
/// own), so editing shows the UI as the game lays it out. Offscreen renders
/// (thumbnails, render textures) reuse the last layout: laying the same
/// scene out for two views a frame would move its UI back and forth.
void layout_game_ui(viewport_frame& f) {
  const context& gs = f.gs;
  if (!gs.ui_manager)
    return;
  ui_viewport ui_view{{float(f.rw), float(f.rh)}, f.view.zoom, f.view.camera, {}};
  if (f.game_view && !f.offscreen) {
    // The player's video settings and the display's modes (section 8.2).
    if (gs.video_settings) {
      if (auto request = gs.video_settings->take(); request && gs.owns_window)
        f.gpu.apply_video_request(*request);
      if (!gs.video_settings->has_display_modes())
        gs.video_settings->set_display_modes(f.gpu.display_modes());
    }
    // The window's safe area, as insets of this view in render pixels.
    if (gs.owns_window && f.width > 0 && f.height > 0)
      if (const auto safe = f.gpu.window_safe_area()) {
        const ImVec2 origin = ImGui::GetCursorScreenPos();
        const float sx = float(f.rw) / float(f.width), sy = float(f.rh) / float(f.height);
        const float sa_x = float((*safe)[0]), sa_y = float((*safe)[1]);
        const float sa_r = sa_x + float((*safe)[2]), sa_b = sa_y + float((*safe)[3]);
        ui_view.safe_insets = {std::max(0.0f, sa_x - origin.x) * sx, std::max(0.0f, sa_y - origin.y) * sy,
            std::max(0.0f, origin.x + float(f.width) - sa_r) * sx,
            std::max(0.0f, origin.y + float(f.height) - sa_b) * sy};
      }
  }
  const std::optional<ui_viewport> last = gs.ui_manager->last_viewport(f.sc);
  if (!f.game_view && last)
    ui_view = *last;
  if (!f.offscreen || !last) {
    asset_manager* am = gs.asset_manager.get();
    const localization_manager* l10n = gs.localization_manager.get();
    const float measure_zoom = ui_view.zoom;
    ui_text_measurer measure;
    ui_string_measurer measure_string;
    if (am) {
      measure = [&, am, l10n, measure_zoom](text_component& text, float wrap) {
        return measure_ui_text(f.gpu, f.s, *am, l10n, text, wrap, measure_zoom);
      };
      measure_string = [&, am, l10n, measure_zoom](text_component& text, const std::string& str) {
        return measure_ui_string(f.gpu, f.s, *am, l10n, text, str, measure_zoom);
      };
    }
    gs.ui_manager->set_running(gs.simulation_now() == context::simulation_state::running);
    gs.ui_manager->layout(f.sc, ui_view, measure, measure_string);
  }
}

/// The viewport's base view (reference plane); each layer draws with its
/// own layer_view() of it (spec/25_camera_parallax/DESIGN.md section 5).
/// A Game view is tilted by its camera's perspective (spec/49 3.2); the Scene
/// view by its 3D mode (spec/55_side_view).
void resolve_view(viewport_frame& f, const wish::ui_element& node) {
  const context& gs = f.gs;
  const game_camera& cam = f.camera;
  float perspective = f.game_view && cam.found ? cam.perspective : 0.0f;
  float lean = f.game_view && cam.found ? cam.lean : 0.0f;
  view_heading heading = f.game_view && cam.found ? cam.heading : view_heading::north;
#ifndef GENIE_PLAYER_ONLY
  // The Scene view looks where the editor was told to (spec/53_view_directions).
  if (!f.game_view && !f.offscreen && gs.editor_manager)
    heading = gs.editor_manager->view_direction(f.scene_view);
#endif
  // The pitch and the camera's height (spec/55_side_view): the game camera's,
  // or in the Scene view the editor's pitch and the Viewport's height.
  view_pitch pitch = view_pitch::top;
  float horizon = 0.0f, camera_height = 0.0f;
  if (f.game_view && cam.found) {
    pitch = cam.pitch;
    horizon = cam.horizon;
    camera_height = cam.height;
  }
  if (f.offscreen && !f.game_view) {
    heading = f.offscreen->heading;
    if (is_diagonal(heading))
      pitch = view_pitch::isometric;
  }
  if (f.offscreen && f.offscreen->side) {
    pitch = view_pitch::side;
    camera_height = node.get_as<float>("camera_height"_key, 0.0f);
  }
#ifndef GENIE_PLAYER_ONLY
  if (!f.game_view && !f.offscreen && gs.editor_manager) {
    pitch = gs.editor_manager->scene_view_pitch(f.scene_view);
    if (pitch == view_pitch::side)
      camera_height = node.get_as<float>("camera_height"_key, 0.0f);
  }
  if (!f.game_view && !f.offscreen && gs.editor_manager && gs.editor_manager->view_perspective(f.scene_view)) {
    // The scene camera's own look, when it has one.
    const game_camera scene_cam = resolve_game_camera(f.sc, float(f.width), float(f.height));
    const bool tilted = scene_cam.found && scene_cam.perspective > 0.0f;
    perspective = tilted ? scene_cam.perspective : kScenePerspective;
    lean = scene_cam.found ? scene_cam.lean : 0.0f;
    horizon = scene_cam.found ? scene_cam.horizon : 2.0f * f.sc.cell_size();
  }
#endif
  heading = heading_for(heading, pitch);
  view_2d& view = f.view;
  view = view_2d{view.camera, view.zoom, {float(f.rw), float(f.rh)}, {}, perspective, lean, heading};
  view.pitch = pitch;
  view.horizon = horizon;
  view.lift = -camera_height;
  view.whole_pixels = f.game_view && cam.found && cam.whole_pixels;
  view.level_height = f.sc.cell_size();
  // From the side, depth rows in front of the focused one are hidden: the
  // game camera's row ("level_cull"), or in the Scene view, when asked, the
  // row being edited.
  if (pitch == view_pitch::side && view.level_height > 0.0f) {
    const float lh = view.level_height;
    if (f.game_view && cam.found && cam.cull_nearer)
      view.near_row = (std::floor(view.turn_vector(view.camera).y / lh) + 1.0f) * lh;
#ifndef GENIE_PLAYER_ONLY
    else if (!f.game_view && !f.offscreen && gs.editor_manager && gs.editor_manager->hide_nearer_slices(f.scene_view))
      view.near_row = facing_row(view_2d{{}, 1.0f, {}, {}, 0.0f, 1.0f, heading}, {}, {lh, lh},
          gs.editor_manager->tile_slice(slice_axis(pitch, heading)));
#endif
  }
}

/// What collect_frame_lights() is asked for this frame.
light_request lights_of(const viewport_frame& f) {
  light_request out{.view = f.view, .settings = f.settings, .state_key = f.state_key,
      .assets = f.gs.asset_manager.get()};
  switch (f.debug_view) {
    case viewport_debug_view::normal_buffer: out.debug_view = 1.0f; break;
    case viewport_debug_view::lighting: out.debug_view = 2.0f; break;
    case viewport_debug_view::shadow_buffer: out.debug_view = 3.0f; break;
    case viewport_debug_view::occlusion_map: out.debug_view = 4.0f; break;
    case viewport_debug_view::sight: out.debug_view = 5.0f; break;
    default: break;
  }
  // The sight buffer (spec/52_visibility 3.6): only when an effect or the
  // debug view reads it.
  out.sight = (f.plan->runs && f.plan->needs_sight) || f.debug_view == viewport_debug_view::sight;
  if (f.game_view)
    out.sight_mask = f.camera.component ? f.camera.component->sight_mask() : 1u;
  // Offscreen thumbnails and prefab editing: neither shows a game scene, and
  // with no lights it would render black.
  const auto* prefab_path = f.sc.findField<std::string>("prefab_path"_key);
  out.white_if_unlit = f.offscreen || (prefab_path && !prefab_path->empty());
  out.measured = f.measured;
  return out;
}

#ifndef GENIE_PLAYER_ONLY
bool shows_world(const viewport_frame& f) {
  return !f.game_view && !f.offscreen && f.gs.editor_manager && f.gs.editor_manager->show_world();
}
#endif // GENIE_PLAYER_ONLY

/// The player's overlay menu bar (F12, game_shell) spans the whole window
/// and is exactly one menu bar tall. wish windows are sized by fields; the
/// renderer knows both numbers and writes them (only on change). ImGui's
/// minimum window height would otherwise leave an empty strip below it.
void fit_game_windows(const context& gs) {
  if (gs.player_window) {
    // The game window covers the whole window (it is not a dock tile).
    const ImVec2 size = ImGui::GetMainViewport()->Size;
    auto& window = *gs.player_window;
    if (window.get_as<int32_t>("width"_key, 0) != int32_t(size.x))
      window["width"_key] = int32_t(size.x);
    if (window.get_as<int32_t>("height"_key, 0) != int32_t(size.y))
      window["height"_key] = int32_t(size.y);
  }
#ifndef GENIE_PLAYER_ONLY
  if (gs.overlay_bar) {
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
  if (gs.input_manager && gs.input_manager->captured()) {
    const ImVec2 pos = ImGui::GetWindowPos();
    const ImVec2 size = ImGui::GetWindowSize();
    ImGui::GetWindowDrawList()->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y), IM_COL32(0, 0, 0, 150));
  }
#endif // GENIE_PLAYER_ONLY
}

/// Puts the finished image in the window. The debug view "Color buffer" shows
/// the G-buffer's albedo instead; the others are modes of the lighting pass
/// (spec/09_editor/DESIGN.md).
void composite_image(
    const viewport_frame& f, const wish::ui_element& node, const viewport_images& images, const view_2d& display_view) {
  ImTextureID composite_tex = images.image;
  float gamma = node.get_as<float>("gamma"_key, 1.0f);
  ImVec4 tint_col = f.camera.found ? f.camera.tint : ImVec4(gamma, gamma, gamma, 1.0f);
  if (f.plan->runs)
    tint_col = ImVec4(1, 1, 1, 1); // the chain's resolve applied the camera's tint (spec/34 DESIGN 3.4)
  else if (f.debug_view == viewport_debug_view::color_buffer)
    composite_tex = images.albedo;
  // Every backend's passes leave the screen's top row at v=0 (see
  // view_2d::to_clip()), as ImGui's Image expects: no UV flip needed here.
#ifndef GENIE_PLAYER_ONLY
  // The scenes around this one in its world (docs/worlds.md): those that
  // overlap it go behind, where the composite is transparent.
  if (shows_world(f)) {
    view_2d at_cursor = display_view;
    at_cursor.origin = to_vec(ImGui::GetCursorScreenPos());
    render_world_neighbours(f.r, f.s, f.sc, at_cursor, /*behind=*/true, ImGui::GetWindowDrawList());
  }
#endif // GENIE_PLAYER_ONLY
  // The game camera's background, tinted like the scene over it. A chain's
  // compose pass painted it already.
  ImVec4 background(0, 0, 0, 0);
  if (f.camera.found && f.camera.clears && !f.plan->runs) {
    const ImVec4& b = f.camera.background;
    background = ImVec4(b.x * tint_col.x, b.y * tint_col.y, b.z * tint_col.z, b.w);
  }
  ImGui::ImageWithBg(
      composite_tex, ImVec2(float(f.width), float(f.height)), ImVec2(0, 0), ImVec2(1, 1), background, tint_col);
  if (f.game_view) {
    f.gs.game_view_width.store(int32_t(ImGui::GetItemRectMax().x - ImGui::GetItemRectMin().x));
    f.gs.game_view_height.store(int32_t(ImGui::GetItemRectMax().y - ImGui::GetItemRectMin().y));
    fit_game_windows(f.gs);
  }
}

/// The grid, gizmos and editor tools over the composite, drawn on the window
/// draw list (see their own doc comments), and the pointer's events.
void draw_view_overlays(viewport_frame& f, const wish::ui_element& node, key_t scene_key, const view_2d& screen_view) {
  const wish::context& s = f.s;
  const context& gs = f.gs;
  const bool game_view = f.game_view;
#ifndef GENIE_PLAYER_ONLY
  const int32_t scene_view = f.scene_view;
  const bool world_view = shows_world(f);
  const bool debug_tools = gs.editor_manager && (!game_view || gs.editor_manager->game_debug_tools());
  // The last Scene view clicked or zoomed is the one the menus act on.
  if (!game_view && gs.editor_manager && scene_view != gs.editor_manager->active_view() && ImGui::IsItemHovered()) {
    const ImGuiIO& io = ImGui::GetIO();
    const bool clicked = io.MouseClicked[ImGuiMouseButton_Left] || io.MouseClicked[ImGuiMouseButton_Right] ||
        io.MouseClicked[ImGuiMouseButton_Middle];
    if ((clicked || (io.MouseWheel != 0.0f && !ImGui::IsAnyMouseDown())) &&
        gs.editor_manager->set_active_view(scene_view))
      gs.editor_manager->notify_view_changed();
  }
  const bool active_view = game_view || !gs.editor_manager || scene_view == gs.editor_manager->active_view();
#else
  constexpr bool active_view = true;
#endif
  // Where this view is in the window, for screenshots (frame_capture.hpp).
  // Not marked when nothing of it shows (a tab behind another).
  if (active_view && ImGui::IsItemVisible())
    f.gpu.mark_view_region(game_view ? captured_view::game : captured_view::scene, window_region(screen_view));
  if (f.cursor)
    f.gpu.show_cursor(*f.cursor);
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
    render_world_neighbours(f.r, f.s, f.sc, screen_view, /*behind=*/false, ImGui::GetWindowDrawList());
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
    const edit_plane plane = make_edit_plane(mut_gs, f.sc, scene_key, screen_view);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), true);
    if (gs.editor_manager->show_grid() ||
        ((in_3d || side_view) && gs.editor_manager->show_tile_grid() && tile_tool_owns_clicks(mut_gs)))
      draw_plane_grid(dl, plane);
    if ((in_3d || side_view) && !view_state.grid_hovered)
      draw_plane_cursor(dl, plane);
    dl->PopClipRect();
  } else if (debug_tools && gs.editor_manager->show_grid()) {
    render_grid_overlay(grid_view(const_cast<context&>(gs), scene_key, screen_view), f.sc.cell_size());
  }
  if (world_view)
    render_world_bounds(s, f.sc, screen_view, ImGui::GetWindowDrawList());
  if (debug_tools && f.debug_view == viewport_debug_view::wireframe)
    render_wireframe_overlay(f.sc, screen_view);
  if (debug_tools && gs.editor_manager->show_nav_overlay())
    render_nav_overlay(gs, f.sc, screen_view);
  if (debug_tools && gs.editor_manager->show_physics_overlay())
    render_physics_overlay(f.sc, screen_view, gs.asset_manager.get());

#endif // GENIE_PLAYER_ONLY
  // Input/coroutines/physics/nav/audio are ticked once per frame by
  // update_session(), not here: this draw walk always reflects whatever
  // state the most recent update_session() call left the scene in.

#ifndef GENIE_PLAYER_ONLY
  if (!game_view && gs.editor_manager && gs.editor_manager->show_sketch())
    render_sketch_overlay(f.sc, screen_view, gs.editor_manager->sketch_inactive_alpha());
#endif // GENIE_PLAYER_ONLY
  if (game_view) {
    ui::edges4 insets{};
    if (const auto ui_view = gs.ui_manager ? gs.ui_manager->last_viewport(f.sc) : std::nullopt) {
      const float sx = float(f.width) / float(std::max(f.rw, 1)), sy = float(f.height) / float(std::max(f.rh, 1));
      const ui::edges4& safe = ui_view->safe_insets;
      insets = {safe[0] * sx, safe[1] * sy, safe[2] * sx, safe[3] * sy};
    }
    draw_touch_controls(gs, insets);
  }
  const bool ui_consumed = game_view && route_ui_input(s, screen_view, f.sc);
  publish_pointer_events(f.gpu, node, s, screen_view, f.sc, ui_consumed);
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
      gs.editor_manager ? make_slice_cut(const_cast<context&>(gs), f.sc) : std::nullopt;
  if (debug_tools && gs.editor_manager->show_side_walls())
    render_side_walls(f.sc, screen_view, cut ? &*cut : nullptr);
  // Ramps look like floors in a flat top view: mark their slope.
  if (!gs.editor_manager->view_perspective(scene_view) && screen_view.pitch == view_pitch::top)
    render_ramp_arrows(f.sc, screen_view, cut ? &*cut : nullptr);
  render_viewport_icons(f.r, f.s, screen_view, f.sc);
  render_selection_outline(s, screen_view, f.sc);

  // Its grid and ghosts reach past the view: keep them off the toolbar.
  ImGui::PushClipRect(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), true);
  draw_and_handle_tile_tool(f.r, node, s, screen_view, scene_view);
  if (gs.editor_manager) {
    auto& mut_gs = const_cast<context&>(gs);
    share_tile_guides(ImGui::GetWindowDrawList(), mut_gs, make_edit_plane(mut_gs, f.sc, scene_key, screen_view),
        scene_view, ImGui::IsItemHovered() && !view_state.grid_hovered);
  }
  ImGui::PopClipRect();
  draw_and_handle_gizmo(node, s, screen_view, f.sc, scene_key);
  if (gs.editor_manager)
    draw_grid_gizmo(view_state, const_cast<context&>(gs), screen_view);
  handle_asset_drop(s, screen_view, scene_key);
#endif // GENIE_PLAYER_ONLY
}

} // namespace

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
  scene_ptr sc = scene_name == "*" ? gs.shown_scene() : gs.scene_manager->find(scene_key);
  auto* gpu = dynamic_cast<deferred_capable_renderer*>(&r);
  if (!sc || !gpu) {
    reserve();
    // The window has its size by the time the first scene starts.
    if (gpu && scene_name == "*")
      fit_game_windows(gs);
    return;
  }

  // Set while render_scene_offscreen() draws this Viewport.
  offscreen_capture* const offscreen = gpu->state<offscreen_slot>().capture;
  const bool game_view = node.get_as<bool>("game_view"_key, false);
#ifdef GENIE_PLAYER_ONLY
  constexpr int32_t scene_view = 0;
#else
  // Which of the editor's Scene views this is; the Game view and offscreen
  // renders use the first one's debug view.
  const int32_t scene_view =
      game_view || offscreen ? 0 : std::clamp(node.get_as<int32_t>("view"_key, 0), 0, kMaxSceneViews - 1);
#endif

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

  viewport_frame f{.r = r,
      .s = s,
      .gs = gs,
      .gpu = *gpu,
      .sc = *sc,
      .offscreen = offscreen,
      .settings = gpu->state<render_settings_cache>().get(),
      .geometry = gpu->state<frame_builder>()};
  f.game_view = game_view;
  f.scene_view = scene_view;
  f.width = f.rw = width;
  f.height = f.rh = height;
  f.measured = measured;
  resolve_camera_and_chain(f, node, scene_name);
  layout_game_ui(f);
  // Offscreen renders (thumbnails, previews) are not the game's frames.
  if (gs.event_manager && !offscreen)
    gs.event_manager->dispatch({"scene_will_render"_key});
  resolve_view(f, node);

#ifndef GENIE_PLAYER_ONLY
  // The player's Debug panel opts the Game view in (game_debug_tools()).
  if (gs.editor_manager && (!game_view || gs.editor_manager->game_debug_tools()))
    f.debug_view = gs.editor_manager->current_debug_view(scene_view);
#endif // GENIE_PLAYER_ONLY
  if (measured)
    monitor.begin_view(game_view ? perf::kGameViewKey : perf::kSceneViewKey);
  f.enter(perf::system_id::geometry_build);
  f.lights = collect_frame_lights(*gpu, *sc, lights_of(f));
  build_scene_geometry(f);
  find_game_cursor(f);
  draw_game_cursor(f);
  const viewport_images images = run_viewport_passes(f);

  // Offscreen capture (render_scene_offscreen()): read the final image back
  // and skip the window composite and every overlay.
  if (offscreen) {
    const offscreen_view& view = *offscreen->view;
    if (view.output_id) {
      const gpu_target_group copy =
          copy_to_target(*gpu, gpu->gpu_target_texture(images.final_group, 0), view.output_id, width, height);
      if (view.report)
        view.report->texture = gpu->gpu_target_texture(copy, 0);
    }
    offscreen->done = !view.readback || gpu->read_gpu_target(images.final_group, 0, *offscreen->rgba);
    return;
  }

  f.enter(perf::system_id::overlays);
  // The same view at the Viewport's on-screen size (overlays, picking).
  view_2d display_view = f.view;
  display_view.zoom = f.view.zoom * float(height) / float(f.rh);
  display_view.size = {float(width), float(height)};
  composite_image(f, node, images, display_view);
  draw_view_overlays(f, node, scene_key, on_item(display_view));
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
