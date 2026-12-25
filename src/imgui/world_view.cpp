// MIT License © 2026 Binary Dice Games
/// @file world_view.cpp
#include "src/imgui/world_view.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/assets/world_asset.hpp"
#include "src/config/config.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/scene_preview.hpp"
#include "src/editor/world_commands.hpp"
#include "src/imgui/scene_preview_cache.hpp"
#include "src/imgui/thumbnail_generator.hpp"
#include "src/imgui/ui_scale.hpp"
#include "src/render/deferred_renderer.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"

#include <imgui_internal.h> // IsMouseDragPastThreshold()

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;
namespace fs = std::filesystem;

namespace {

constexpr ImU32 kCurrentColor = IM_COL32(255, 196, 64, 255); ///< The edited scene.
constexpr ImU32 kSelectedColor = IM_COL32(96, 163, 214, 255);
constexpr ImU32 kNeighbourColor = IM_COL32(190, 196, 208, 160);
constexpr ImU32 kEmptyFill = IM_COL32(71, 140, 191, 40);
constexpr ImU32 kLabelBack = IM_COL32(20, 22, 26, 190);
constexpr ImU32 kNeighbourTint = IM_COL32(150, 150, 150, 255);
constexpr vec2 kDefaultSceneSize{640.0f, 360.0f};
constexpr const char* kScenePayload = "SceneAsset|"; ///< Of the Assets panel's drags.

ImVec2 to_im(vec2 v) {
  return {v.x, v.y};
}

rect intersection(const rect& a, const rect& b) {
  return {{std::max(a.min.x, b.min.x), std::max(a.min.y, b.min.y)},
      {std::min(a.max.x, b.max.x), std::min(a.max.y, b.max.y)}};
}

/// @brief Whether @p r has an area (rectangles that only touch do not overlap).
bool has_area(const rect& r) {
  return r.min.x < r.max.x && r.min.y < r.max.y;
}

// ── Previews ─────────────────────────────────────────────────────────────────

/// @brief A scene's preview file, checked once a frame.
struct cached_preview {
  int frame = -1;
  std::optional<scene_preview_info> info;
  fs::file_time_type info_time{};
  /// The scene file's time a preview was last asked for: one that cannot be
  /// made is not asked for again until the scene is saved.
  std::optional<fs::file_time_type> requested;
};

/// @brief What @p scene_path's preview shows; nullopt while there is none.
///        Asks for one that is missing or older than the scene.
/// @param picture  When given, receives its image for drawing @p scale screen
///                 pixels to a unit, once one is loaded.
/// @param heading  Which way the scene is looked at.
std::optional<scene_preview_info> preview_of(wish::imgui_renderer& r, const context& gs, const std::string& scene_path,
    std::optional<scene_preview_cache::picture>* picture = nullptr, float scale = 1.0f,
    view_heading heading = view_heading::north) {
  static std::unordered_map<std::string, cached_preview> cache;
  if (scene_path.empty())
    return std::nullopt;
  const fs::path scene_file = gs.resource_dir / scene_path;
  const std::string file = scene_preview_file(scene_file.string(), heading);
  cached_preview& c = cache[file];
  if (const int frame = ImGui::GetFrameCount(); c.frame != frame) {
    c.frame = frame;
    std::error_code ec;
    const auto time = fs::last_write_time(file, ec);
    if (ec) {
      c.info.reset();
      c.info_time = {};
    } else if (time != c.info_time) {
      c.info = read_scene_preview_info(file);
      c.info_time = time;
    }
    const auto scene_time = fs::last_write_time(scene_file, ec);
    if (!ec && (!c.info || time < scene_time) && c.requested != scene_time) {
      c.requested = scene_time;
      thumbnails_of(const_cast<context&>(gs)).request_preview(scene_path, heading);
    }
  }
  auto* gpu = picture && c.info ? dynamic_cast<deferred_capable_renderer*>(&r) : nullptr;
  if (!gpu)
    return c.info;
  if (!gs.scene_previews)
    const_cast<context&>(gs).scene_previews = std::make_shared<scene_preview_cache>();
  scene_preview_cache& textures = *gs.scene_previews;
  textures.set_budget(static_cast<uint64_t>(
      std::max(config::get_as<double>("editor.scene_preview_budget_mb", kDefaultPreviewBudgetMb), 0.0) * 1024.0 * 1024.0));
  *picture = textures.acquire(*gpu, file, c.info_time, *c.info, scale * ImGui::GetIO().DisplayFramebufferScale.x);
  if (textures.busy()) // frames are only drawn while something changes
    const_cast<context&>(gs).dirty.store(wish::kDirtySettleFrames, std::memory_order_release);
  return c.info;
}

/// @brief The part of @p s's preview inside its bounds: where it is, in the
///        scene's own coordinates, and its place in the image.
struct preview_quad {
  ImTextureID texture{};
  rect local{};
  rect uv{};
};

/// @param scale  Screen pixels to a unit.
std::optional<preview_quad> preview_quad_of(
    wish::imgui_renderer& r, const context& gs, const world_definition& world, const world_scene& s, float scale) {
  std::optional<scene_preview_cache::picture> picture;
  const auto info = preview_of(r, gs, s.scene, &picture, scale);
  if (!info || !picture || !picture->texture || info->plane != world.plane || !has_area(picture->area))
    return std::nullopt;
  preview_quad out;
  out.texture = picture->texture;
  out.local = intersection(picture->area, s.local_bounds());
  if (!has_area(out.local))
    return std::nullopt;
  const rect& area = picture->area;
  const vec2 size = area.max - area.min;
  out.uv = {(out.local.min - area.min) / size, (out.local.max - area.min) / size};
  return out;
}

void draw_label(ImDrawList* dl, vec2 at, const std::string& text, ImU32 color) {
  const ImVec2 extent = ImGui::CalcTextSize(text.c_str());
  const float pad = ui_px(3.0f);
  dl->AddRectFilled(to_im(at), {at.x + extent.x + 2.0f * pad, at.y + extent.y + pad}, kLabelBack);
  dl->AddText({at.x + pad, at.y + pad * 0.5f}, color, text.c_str());
}

/// @brief Resource path of the scene @p sc, or "" if it was never saved.
std::string path_of(const context& gs, const scene& sc) {
  if (gs.editor_manager && gs.scene_manager) {
    const key_t active = gs.editor_manager->active_scene();
    if (gs.scene_manager->find(active).get() == &sc)
      if (std::string path = gs.editor_manager->scene_path(active); !path.empty())
        return path;
  }
  return sc.source_path();
}

scene_ptr edited_scene(const context& gs) {
  return gs.editor_manager && gs.scene_manager ? gs.scene_manager->find(gs.editor_manager->active_scene()) : nullptr;
}

// ── The panel's state ────────────────────────────────────────────────────────

enum class drag_kind { none, draw, move, resize, pan };

struct panel_state {
  std::string path;
  int32_t revision = -1;
  world_definition draft; ///< The asset's content plus the gesture under way.
  std::optional<size_t> selected;
  std::string edited; ///< The scene last seen in the editor.

  vec2 camera{};     ///< Map point at the canvas's middle.
  float zoom = 0.0f; ///< Pixels per unit; 0: frame the world.

  drag_kind drag = drag_kind::none;
  int edges = 0;
  vec2 press{}; ///< Map point the drag started at.
  world_scene start{};
  uint64_t stroke = 0;

  /// A scene put in the world before its content's bounds are known.
  struct waiting_scene {
    std::string scene;
    bool fit = false;
    uint64_t stroke = 0;
  };
  std::optional<waiting_scene> waiting;
};

panel_state& state_for(const context& gs) {
  static std::map<std::string, panel_state> states; // by session
  return states[gs.resource_dir.string()];
}

uint64_t next_stroke_id() {
  static uint64_t counter = 0;
  return 0x3012d0000000ULL + ++counter;
}

/// @brief Run the draft as one command; steps of one @p stroke merge.
void commit(context& gs, panel_state& st, const std::string& label, uint64_t stroke = 0) {
  auto world = load_world(gs, st.path);
  if (!world || !gs.editor_manager || *world->data() == st.draft)
    return;
  gs.editor_manager->execute(
      gs, std::make_unique<edit_world_command>(st.path, *world->data(), st.draft, label), stroke);
  st.revision = world->revision();
}

/// @brief Bounds of @p scene_path's content and its plane: of the scene in
///        the editor if it is that one, else from its preview.
std::optional<scene_preview_info> content_of(wish::imgui_renderer& r, context& gs, const std::string& scene_path) {
  if (auto sc = edited_scene(gs); sc && path_of(gs, *sc) == scene_path) {
    const world_plane plane = scene_plane(*sc);
    if (const auto area = scene_content_bounds(*sc, plane))
      return scene_preview_info{*area, plane};
  }
  return preview_of(r, gs, scene_path);
}

/// @brief Show @p scene_path in the entry @p index, as one undo step.
void assign(wish::imgui_renderer& r, context& gs, panel_state& st, size_t index, const std::string& scene_path,
    bool fit, const std::string& label) {
  assign_world_scene(st.draft, index, scene_path);
  st.waiting.reset();
  const uint64_t stroke = next_stroke_id();
  if (!scene_path.empty()) {
    if (const auto content = content_of(r, gs, scene_path))
      apply_scene_content(st.draft, st.draft.scenes[index], *content, fit);
    else
      st.waiting = panel_state::waiting_scene{scene_path, fit, stroke};
  }
  commit(gs, st, label, stroke);
}

/// @brief Add @p scene_path to the world at @p position, sized to its content.
void add_scene(
    wish::imgui_renderer& r, context& gs, panel_state& st, const std::string& scene_path, vec2 position) {
  world_scene s;
  s.position = snap_to_grid(position, st.draft.grid);
  s.size = kDefaultSceneSize;
  s.scene.clear();
  st.draft.scenes.push_back(s);
  st.selected = st.draft.scenes.size() - 1;
  world_scene named;
  named.scene = scene_path;
  assign(r, gs, st, *st.selected, scene_path, /*fit=*/true, "Add \"" + named.label() + "\" to World");
}

/// @brief Finish placing a scene whose content was not known yet.
void settle_waiting(wish::imgui_renderer& r, context& gs, panel_state& st) {
  if (!st.waiting || st.drag != drag_kind::none)
    return;
  const auto index = st.draft.find(st.waiting->scene);
  if (!index) {
    st.waiting.reset();
    return;
  }
  const auto content = content_of(r, gs, st.waiting->scene);
  if (!content)
    return;
  const auto waiting = *st.waiting;
  st.waiting.reset();
  world_scene& s = st.draft.scenes[*index];
  if (!(s.origin == vec2{}) || (waiting.fit && !(s.size == kDefaultSceneSize)))
    return; // the user placed it meanwhile
  apply_scene_content(st.draft, s, *content, waiting.fit);
  commit(gs, st, "Place \"" + s.label() + "\" in World", waiting.stroke);
}

/// @brief Follow the world picked, edits made elsewhere (undo) and the scene
///        in the editor. @return whether there is a world to show.
bool refresh(context& gs, panel_state& st) {
  auto* em = gs.editor_manager.get();
  auto sc = edited_scene(gs);
  const std::string edited = sc ? path_of(gs, *sc) : std::string{};
  auto world = load_world(gs, em->world_path());
  std::error_code ec;
  if (!world || !fs::exists(gs.resource_dir / em->world_path(), ec)) {
    // None yet, or its file was renamed or deleted: ask once per scene.
    if (st.path.empty() && st.edited == edited && em->world_path().empty())
      return false;
    em->set_world_path({});
    follow_world(gs, edited);
    world = load_world(gs, em->world_path());
    if (!world) {
      em->set_world_path({});
      st = panel_state{};
      st.edited = edited;
      return false;
    }
  }
  const bool other = st.path != em->world_path();
  if (other) {
    st = panel_state{};
    st.path = em->world_path();
  }
  if (const int32_t revision = world->revision(); st.revision != revision) {
    st.revision = revision;
    st.draft = *world->data();
    st.drag = drag_kind::none;
  }
  if (st.selected && *st.selected >= st.draft.scenes.size())
    st.selected.reset();
  if (other || st.edited != edited) {
    st.edited = edited;
    st.selected = st.draft.find(edited);
  }
  return true;
}

// ── The bar and the fields ───────────────────────────────────────────────────

void tooltip(const char* text) {
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayShort))
    ImGui::SetTooltip("%s", text);
}

/// @brief Continue the row if an item @p width wide still fits, else start
///        a new one.
void flow(float width) {
  const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
  if (ImGui::GetItemRectMax().x + ImGui::GetStyle().ItemSpacing.x + width <= right)
    ImGui::SameLine();
}

float button_width(const char* label) {
  return ImGui::CalcTextSize(label).x + 2.0f * ImGui::GetStyle().FramePadding.x;
}

void draw_world_combo(context& gs, panel_state& st) {
  ImGui::SetNextItemWidth(ui_px(200.0f));
  if (ImGui::BeginCombo("##world", st.path.empty() ? "(no world)" : st.path.c_str())) {
    for (const std::string& path : list_resource_files(gs.resource_dir, ".world"))
      if (ImGui::Selectable(path.c_str(), path == st.path))
        gs.editor_manager->set_world_path(path);
    ImGui::EndCombo();
  }
  tooltip("The world shown here and around the scene in the viewport");
  ImGui::SameLine();
  if (ImGui::Button("New World")) {
    if (const std::string path = create_world(gs); !path.empty()) {
      gs.editor_manager->set_world_path(path);
      if (gs.event_manager) // the Assets panel lists it
        gs.event_manager->send("on_asset_thumbnails_ready"_key, key_t{0U}, nullptr);
    }
  }
  tooltip("Create an empty .world asset (rename it in the Assets panel)");
}

void draw_bar(wish::imgui_renderer& r, context& gs, panel_state& st) {
  draw_world_combo(gs, st);
  flow(button_width("Add Edited Scene"));
  const bool can_add = !st.edited.empty() && !st.draft.find(st.edited);
  ImGui::BeginDisabled(!can_add);
  if (ImGui::Button("Add Edited Scene"))
    add_scene(r, gs, st, st.edited, free_world_position(st.draft));
  ImGui::EndDisabled();
  tooltip("Add the scene open in the editor, sized to its content");
  flow(button_width("Frame All"));
  if (ImGui::Button("Frame All"))
    st.zoom = 0.0f;
  flow(ui_px(90.0f));
  ImGui::SetNextItemWidth(ui_px(90.0f));
  int side = st.draft.plane == world_plane::side ? 1 : 0;
  if (ImGui::Combo("##plane", &side, "Floor\0Side\0")) {
    st.draft.plane = side == 1 ? world_plane::side : world_plane::floor;
    commit(gs, st, "Set World Plane");
  }
  tooltip("What the map shows: the ground (top-down games), or x and height\n"
          "(side-scrollers whose scenes have vertical physics)");
  flow(ui_px(70.0f) + button_width("Snap"));
  ImGui::SetNextItemWidth(ui_px(70.0f));
  ImGui::DragFloat("Snap", &st.draft.grid, 1.0f, 0.0f, 4096.0f, "%.4g", ImGuiSliderFlags_AlwaysClamp);
  if (ImGui::IsItemDeactivatedAfterEdit())
    commit(gs, st, "Set World Grid");
  tooltip("Positions and sizes snap to multiples of this; 0 turns snapping off");
  flow(ImGui::GetFrameHeight() + button_width("Show in Viewport"));
  bool show = gs.editor_manager->show_world();
  if (ImGui::Checkbox("Show in Viewport", &show)) {
    gs.editor_manager->set_show_world(show);
    gs.editor_manager->notify_view_changed();
  }
}

void remove_selected(context& gs, panel_state& st) {
  const std::string label = "Remove \"" + st.draft.scenes[*st.selected].label() + "\" from World";
  st.draft.scenes.erase(st.draft.scenes.begin() + static_cast<std::ptrdiff_t>(*st.selected));
  st.selected.reset();
  commit(gs, st, label);
}

void fit_selected(wish::imgui_renderer& r, context& gs, panel_state& st) {
  world_scene& s = st.draft.scenes[*st.selected];
  const auto content = content_of(r, gs, s.scene);
  if (!content || content->plane != st.draft.plane)
    return;
  fit_world_scene(s, content->area, st.draft.grid);
  commit(gs, st, "Fit \"" + s.label() + "\" to its Content");
}

void draw_fields(wish::imgui_renderer& r, context& gs, panel_state& st) {
  if (!st.selected) {
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("Drag on the map to draw a scene's bounds. Double click a scene to edit it. "
                        "Wheel zooms, right drag pans.");
    return;
  }
  const size_t index = *st.selected;
  const std::string scene_path = st.draft.scenes[index].scene;
  ImGui::PushID(static_cast<int>(index));
  // One row at any width: a second one that comes with the selection would
  // move the map under the mouse.
  const float spacing = ImGui::GetStyle().ItemSpacing.x, combo = ui_px(160.0f);
  const float free = ImGui::GetContentRegionAvail().x - combo - 6.0f * spacing - button_width("Open") -
      button_width("Fit") - button_width("Remove");
  const float names = ImGui::CalcTextSize("PositionSizeOrigin").x + 3.0f * spacing;
  const bool named = (free - names) / 3.0f >= ui_px(90.0f);
  const float field_width = std::clamp((named ? free - names : free) / 3.0f, ui_px(70.0f), ui_px(140.0f));
  ImGui::SetNextItemWidth(combo);
  if (ImGui::BeginCombo("##scene", scene_path.empty() ? "(no scene)" : scene_path.c_str())) {
    if (ImGui::Selectable("(no scene)", scene_path.empty()))
      assign(r, gs, st, index, {}, false, "Clear World Scene");
    for (const std::string& path : list_resource_files(gs.resource_dir, ".scene")) {
      const auto used = st.draft.find(path);
      const std::string label = used && *used != index ? path + "  (moves here)" : path;
      if (ImGui::Selectable(label.c_str(), path == scene_path) && path != scene_path)
        assign(r, gs, st, index, path, false, "Set World Scene");
    }
    ImGui::EndCombo();
  }
  tooltip("The scene these bounds are of");
  world_scene& s = st.draft.scenes[index];
  auto drag2 = [&](const char* id, const char* name, vec2& v, float least, const char* help) {
    ImGui::SameLine();
    if (named) {
      ImGui::AlignTextToFramePadding();
      ImGui::TextDisabled("%s", name);
      ImGui::SameLine();
    }
    ImGui::SetNextItemWidth(field_width);
    ImGui::DragFloat2(id, &v.x, std::max(1.0f, st.draft.grid), 0.0f, 0.0f, "%.5g");
    v = {std::max(v.x, least), std::max(v.y, least)};
    if (ImGui::IsItemDeactivatedAfterEdit())
      commit(gs, st, std::string("Set World Scene ") + name);
    tooltip(help);
  };
  constexpr float kAny = -1e9f;
  drag2("##position", "Position", s.position, kAny, "Position: where the top-left corner is in the world");
  drag2("##size", "Size", s.size, kMinWorldSceneSize, "Size of the scene's bounds");
  drag2("##origin", "Origin", s.origin, kAny,
      "Origin: the scene's own coordinates at the top-left corner of its bounds");
  ImGui::SameLine();
  ImGui::BeginDisabled(s.scene.empty());
  if (ImGui::Button("Open"))
    gs.editor_manager->request_open_scene(s.scene);
  tooltip("Edit this scene (or double click it on the map)");
  ImGui::SameLine();
  if (ImGui::Button("Fit"))
    fit_selected(r, gs, st);
  tooltip("Set the bounds to those of everything in the scene");
  ImGui::EndDisabled();
  ImGui::SameLine();
  if (ImGui::Button("Remove"))
    remove_selected(gs, st);
  tooltip("Take this scene out of the world (the scene itself is kept)");
  ImGui::PopID();
}

// ── The map ──────────────────────────────────────────────────────────────────

struct canvas {
  vec2 min{};
  vec2 size{};
  vec2 camera{};
  float zoom = 1.0f;

  vec2 to_screen(vec2 map) const { return (map - camera) * zoom + min + size * 0.5f; }
  vec2 to_map(vec2 screen) const { return (screen - min - size * 0.5f) / zoom + camera; }
};

void frame_world(panel_state& st, vec2 size) {
  st.zoom = 0.5f;
  st.camera = {};
  if (st.draft.scenes.empty())
    return;
  rect all = st.draft.scenes.front().world_bounds();
  for (const world_scene& s : st.draft.scenes) {
    const rect b = s.world_bounds();
    all = {{std::min(all.min.x, b.min.x), std::min(all.min.y, b.min.y)},
        {std::max(all.max.x, b.max.x), std::max(all.max.y, b.max.y)}};
  }
  const vec2 extent = all.max - all.min;
  st.camera = (all.min + all.max) * 0.5f;
  st.zoom = std::clamp(0.85f * std::min(size.x / extent.x, size.y / extent.y), 0.001f, 8.0f);
}

/// @brief The edges of @p r (screen) under @p mouse, 0 if none.
int edges_at(const rect& r, vec2 mouse) {
  // Small rectangles keep a middle to move them by.
  const float reach = ui_px(6.0f);
  const float in_x = std::min(reach, (r.max.x - r.min.x) * 0.25f), in_y = std::min(reach, (r.max.y - r.min.y) * 0.25f);
  if (mouse.x < r.min.x - reach || mouse.x > r.max.x + reach || mouse.y < r.min.y - reach || mouse.y > r.max.y + reach)
    return 0;
  return (mouse.x <= r.min.x + in_x ? world_edge_left : mouse.x >= r.max.x - in_x ? world_edge_right : 0) |
      (mouse.y <= r.min.y + in_y ? world_edge_top : mouse.y >= r.max.y - in_y ? world_edge_bottom : 0);
}

ImGuiMouseCursor cursor_for(int edges) {
  const bool x = edges & (world_edge_left | world_edge_right), y = edges & (world_edge_top | world_edge_bottom);
  if (x && y)
    return edges == (world_edge_left | world_edge_top) || edges == (world_edge_right | world_edge_bottom)
        ? ImGuiMouseCursor_ResizeNWSE
        : ImGuiMouseCursor_ResizeNESW;
  return x ? ImGuiMouseCursor_ResizeEW : ImGuiMouseCursor_ResizeNS;
}

void draw_map_grid(ImDrawList* dl, const canvas& c, float grid) {
  float step = grid > 0.0f ? grid : 32.0f;
  while (step * c.zoom < ui_px(12.0f))
    step *= 4.0f;
  const vec2 from = c.to_map(c.min), to = c.to_map(c.min + c.size);
  const ImU32 color = IM_COL32(255, 255, 255, 14), axis = IM_COL32(255, 255, 255, 50);
  for (float x = std::floor(from.x / step) * step; x <= to.x; x += step)
    dl->AddLine({c.to_screen({x, 0.0f}).x, c.min.y}, {c.to_screen({x, 0.0f}).x, c.min.y + c.size.y},
        x == 0.0f ? axis : color);
  for (float y = std::floor(from.y / step) * step; y <= to.y; y += step)
    dl->AddLine({c.min.x, c.to_screen({0.0f, y}).y}, {c.min.x + c.size.x, c.to_screen({0.0f, y}).y},
        y == 0.0f ? axis : color);
}

void draw_scenes(wish::imgui_renderer& r, const context& gs, const panel_state& st, ImDrawList* dl, const canvas& c) {
  for (size_t i = 0; i < st.draft.scenes.size(); ++i) {
    const world_scene& s = st.draft.scenes[i];
    const rect b = s.world_bounds();
    const vec2 a = c.to_screen(b.min), z = c.to_screen(b.max);
    if (z.x < c.min.x || z.y < c.min.y || a.x > c.min.x + c.size.x || a.y > c.min.y + c.size.y)
      continue; // off the canvas: do not load its preview either
    dl->AddRectFilled(to_im(a), to_im(z), kEmptyFill);
    if (const auto q = preview_quad_of(r, gs, st.draft, s, c.zoom))
      dl->AddImage(q->texture, to_im(c.to_screen(s.to_world(q->local.min))),
          to_im(c.to_screen(s.to_world(q->local.max))), to_im(q->uv.min), to_im(q->uv.max));
    const bool current = !s.scene.empty() && s.scene == st.edited, selected = st.selected == i;
    const ImU32 color = selected ? kSelectedColor : current ? kCurrentColor : kNeighbourColor;
    dl->AddRect(to_im(a), to_im(z), color, 0.0f, 0, ui_px(selected || current ? 2.0f : 1.0f));
    std::error_code ec;
    const bool missing = !s.scene.empty() && !fs::exists(gs.resource_dir / s.scene, ec);
    const auto info = preview_of(r, gs, s.scene);
    const char* problem = missing ? " (missing)"
        : !info || info->plane == st.draft.plane ? ""
        : info->plane == world_plane::side ? " (needs a Side world)" : " (needs a Floor world)";
    dl->PushClipRect(to_im(a), to_im(z), true);
    draw_label(dl, a, s.label() + problem,
        missing ? IM_COL32(255, 110, 90, 255) : current ? kCurrentColor : IM_COL32(230, 232, 236, 255));
    dl->PopClipRect();
  }
}

/// @brief Mouse input on the map; the canvas item is the last ImGui item.
void drive_map(wish::imgui_renderer& r, context& gs, panel_state& st, canvas& c) {
  const ImGuiIO& io = ImGui::GetIO();
  const bool hovered = ImGui::IsItemHovered();
  const vec2 mouse{io.MousePos.x, io.MousePos.y};
  const vec2 map = c.to_map(mouse);

  if (hovered && io.MouseWheel != 0.0f) {
    st.zoom = std::clamp(st.zoom * std::pow(1.15f, io.MouseWheel), 0.001f, 32.0f);
    c.zoom = st.zoom;
    st.camera += map - c.to_map(mouse); // what is under the cursor stays there
    c.camera = st.camera;
  }

  const int over = hovered && st.selected
      ? edges_at({c.to_screen(st.draft.scenes[*st.selected].world_bounds().min),
                     c.to_screen(st.draft.scenes[*st.selected].world_bounds().max)}, mouse)
      : 0;
  if (st.drag == drag_kind::resize || (st.drag == drag_kind::none && over))
    ImGui::SetMouseCursor(cursor_for(st.drag == drag_kind::resize ? st.edges : over));

  if (st.drag == drag_kind::none && hovered) {
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
      st.press = map;
      if (over) {
        st.drag = drag_kind::resize;
        st.edges = over;
      } else if (st.selected = st.draft.at(map); st.selected) {
        st.drag = drag_kind::move;
      } else {
        st.drag = drag_kind::draw;
      }
      if (st.selected) {
        st.start = st.draft.scenes[*st.selected];
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
          st.drag = drag_kind::none;
          if (!st.start.scene.empty())
            gs.editor_manager->request_open_scene(st.start.scene);
        }
      }
    } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) || ImGui::IsMouseClicked(ImGuiMouseButton_Middle)) {
      st.drag = drag_kind::pan;
    }
  }

  const bool left_down = ImGui::IsMouseDown(ImGuiMouseButton_Left);
  const bool dragged = ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Left);
  const float grid = io.KeyAlt ? 0.0f : st.draft.grid;
  switch (st.drag) {
  case drag_kind::none:
    break;
  case drag_kind::pan: {
    const auto button = ImGui::IsMouseDown(ImGuiMouseButton_Middle) ? ImGuiMouseButton_Middle : ImGuiMouseButton_Right;
    if (ImGui::IsMouseDragPastThreshold(button))
      st.camera -= vec2{io.MouseDelta.x, io.MouseDelta.y} / st.zoom;
    if (!ImGui::IsMouseDown(button)) {
      st.drag = drag_kind::none;
      if (hovered && ImGui::IsMouseReleased(ImGuiMouseButton_Right) &&
          !ImGui::IsMouseDragPastThreshold(ImGuiMouseButton_Right)) {
        st.selected = st.draft.at(map);
        st.press = map;
        ImGui::OpenPopup("##map_menu");
      }
    }
    break;
  }
  case drag_kind::move:
    if (dragged)
      st.draft.scenes[*st.selected].position = snap_to_grid(st.start.position + map - st.press, grid);
    if (!left_down) {
      st.drag = drag_kind::none;
      commit(gs, st, "Move \"" + st.start.label() + "\" in World");
    }
    break;
  case drag_kind::resize:
    if (dragged) {
      st.draft.scenes[*st.selected] = st.start;
      resize_world_scene(st.draft.scenes[*st.selected], st.edges, snap_to_grid(map, grid));
    }
    if (!left_down) {
      st.drag = drag_kind::none;
      commit(gs, st, "Resize \"" + st.start.label() + "\"");
    }
    break;
  case drag_kind::draw: {
    const world_scene drawn = world_scene_between(st.press, map, grid);
    if (dragged)
      ImGui::GetWindowDrawList()->AddRect(to_im(c.to_screen(drawn.position)),
          to_im(c.to_screen(drawn.position + drawn.size)), kSelectedColor, 0.0f, 0, ui_px(2.0f));
    if (!left_down) {
      st.drag = drag_kind::none;
      if (dragged) {
        st.draft.scenes.push_back(drawn);
        st.selected = st.draft.scenes.size() - 1;
        commit(gs, st, "Draw Scene Bounds");
      }
    }
    break;
  }
  }
  (void)r;
}

void draw_map_menu(wish::imgui_renderer& r, context& gs, panel_state& st) {
  if (!ImGui::BeginPopup("##map_menu"))
    return;
  if (st.selected) {
    const world_scene s = st.draft.scenes[*st.selected];
    if (ImGui::MenuItem("Open Scene", nullptr, false, !s.scene.empty()))
      gs.editor_manager->request_open_scene(s.scene);
    if (ImGui::MenuItem("Fit to Content", nullptr, false, !s.scene.empty()))
      fit_selected(r, gs, st);
    if (ImGui::MenuItem("Remove from World"))
      remove_selected(gs, st);
  } else {
    if (ImGui::BeginMenu("Add Scene")) {
      for (const std::string& path : list_resource_files(gs.resource_dir, ".scene"))
        if (!st.draft.find(path) && ImGui::MenuItem(path.c_str()))
          add_scene(r, gs, st, path, st.press);
      ImGui::EndMenu();
    }
    if (ImGui::MenuItem("Frame All"))
      st.zoom = 0.0f;
  }
  ImGui::EndPopup();
}

/// @brief A scene dragged from the Assets panel: onto bounds without a scene
///        it is assigned to them, elsewhere it is added.
void accept_scene_drop(wish::imgui_renderer& r, context& gs, panel_state& st, const canvas& c) {
  if (!ImGui::BeginDragDropTarget())
    return;
  const ImGuiPayload* peek = ImGui::GetDragDropPayload();
  const std::string text = peek && peek->IsDataType("GenieAsset") && peek->Data
      ? std::string(static_cast<const char*>(peek->Data), static_cast<size_t>(peek->DataSize))
      : std::string{};
  if (text.rfind(kScenePayload, 0) == 0 && ImGui::AcceptDragDropPayload("GenieAsset")) {
    const std::string path{text.substr(std::string(kScenePayload).size()).c_str()};
    const vec2 map = c.to_map({ImGui::GetMousePos().x, ImGui::GetMousePos().y});
    if (const auto known = st.draft.find(path)) {
      st.selected = known;
    } else if (const auto at = st.draft.at(map); at && st.draft.scenes[*at].scene.empty()) {
      st.selected = at;
      assign(r, gs, st, *at, path, false, "Set World Scene");
    } else {
      add_scene(r, gs, st, path, map);
    }
  }
  ImGui::EndDragDropTarget();
}

void draw_map(wish::imgui_renderer& r, context& gs, panel_state& st) {
  const ImVec2 avail = ImGui::GetContentRegionAvail();
  if (avail.x < 8.0f || avail.y < 8.0f)
    return;
  const ImVec2 at = ImGui::GetCursorScreenPos();
  if (st.zoom <= 0.0f)
    frame_world(st, {avail.x, avail.y});
  canvas c{{at.x, at.y}, {avail.x, avail.y}, st.camera, st.zoom};
  ImGui::InvisibleButton("##map", avail,
      ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight | ImGuiButtonFlags_MouseButtonMiddle);
  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(at, {at.x + avail.x, at.y + avail.y}, true);
  dl->AddRectFilled(at, {at.x + avail.x, at.y + avail.y}, IM_COL32(24, 26, 31, 255));
  draw_map_grid(dl, c, st.draft.grid);
  draw_scenes(r, gs, st, dl, c);
  drive_map(r, gs, st, c);
  dl->PopClipRect();
  accept_scene_drop(r, gs, st, c);
  draw_map_menu(r, gs, st);
}

} // namespace

void register_world_editor_element() {
  auto proto = dynamic_ptr{"WorldEditor"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("World Editor"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Lays out a world's scenes on a map (the World panel)."));
  dynamic::addClass("wish"_key, std::move(proto), "Element"_key,
      dynamic::make_factory<wish::ui_element>("wish"_key, "WorldEditor"_key));
}

void render_world_editor(wish::imgui_renderer& r, const wish::ui_element&, const wish::context& s) {
  auto& gs = const_cast<context&>(static_cast<const context&>(s));
  if (!gs.editor_manager || !gs.asset_manager)
    return;
  panel_state& st = state_for(gs);
  if (!refresh(gs, st)) {
    draw_world_combo(gs, st);
    ImGui::TextWrapped("A world is a map of scenes. Create one, then draw the bounds of its scenes on the map.");
    return;
  }
  settle_waiting(r, gs, st);
  draw_bar(r, gs, st);
  draw_fields(r, gs, st);
  draw_map(r, gs, st);
}

void register_world_preview_element() {
  auto proto = dynamic_ptr{"WorldPreview"_rkey, {}};
  proto->addField("asset"_rkey,
      field{std::string{}, attr<DisplayName>("Asset"), attr<Description>("Path of the world shown."),
          attr<Category>("Data")});
  proto->addField("height"_rkey,
      field{240.0f, attr<DisplayName>("Height"), attr<Description>("Height of the map in pixels."),
          attr<Category>("Layout")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("World Preview"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("The map of a world, to look at (Inspector)."));
  dynamic::addClass("wish"_key, std::move(proto), "Element"_key,
      dynamic::make_factory<wish::ui_element>("wish"_key, "WorldPreview"_key));
}

void render_world_preview(wish::imgui_renderer& r, const wish::ui_element& node, const wish::context& s) {
  auto& gs = const_cast<context&>(static_cast<const context&>(s));
  panel_state st;
  st.path = node.get_as<std::string>("asset"_key, std::string{});
  const auto world = gs.asset_manager ? load_world(gs, st.path) : nullptr;
  if (!world) {
    ImGui::TextWrapped("This world cannot be read.");
    return;
  }
  st.draft = *world->data();
  if (st.draft.scenes.empty()) {
    ImGui::TextWrapped("This world has no scenes. Lay them out in the World panel.");
    return;
  }
  if (const auto sc = edited_scene(gs))
    st.edited = path_of(gs, *sc);
  const vec2 size{std::max(ImGui::GetContentRegionAvail().x, 32.0f),
      std::max(node.get_as<float>("height"_key, 240.0f), 32.0f)};
  const ImVec2 at = ImGui::GetCursorScreenPos(), end{at.x + size.x, at.y + size.y};
  ImGui::InvisibleButton("##world_preview", to_im(size));
  if (!ImGui::IsItemVisible())
    return;
  frame_world(st, size);
  const canvas c{{at.x, at.y}, size, st.camera, st.zoom};
  if (ImGui::IsItemHovered()) {
    const ImVec2 mouse = ImGui::GetMousePos();
    if (const auto over = st.draft.at(c.to_map({mouse.x, mouse.y})))
      ImGui::SetTooltip("%s", st.draft.scenes[*over].label().c_str()); // labels are cut off when small
  }
  ImDrawList* dl = ImGui::GetWindowDrawList();
  dl->PushClipRect(at, end, true);
  dl->AddRectFilled(at, end, IM_COL32(24, 26, 31, 255));
  draw_map_grid(dl, c, st.draft.grid);
  draw_scenes(r, gs, st, dl, c);
  dl->PopClipRect();
}

// ── The Scene view ───────────────────────────────────────────────────────────

namespace {

using quad = std::array<ImVec2, 4>;

/// @brief The edited world as a Scene view of one of its scenes shows it.
struct world_in_view {
  std::shared_ptr<const world_definition> world;
  size_t current = 0; ///< The scene in the view.
  view_2d view;

  /// @brief A point of the scene's map plane on screen.
  vec2 project(vec2 p) const {
    if (world->plane == world_plane::floor)
      return view.to_screen(p);
    const vec2 base{p.x, view.camera.y};
    return view.to_screen_raised(base, {p.x, base.y + p.y});
  }

  quad corners(const rect& b) const {
    return {to_im(project(b.min)), to_im(project({b.max.x, b.min.y})), to_im(project(b.max)),
        to_im(project({b.min.x, b.max.y}))};
  }

  bool on_screen(const quad& q) const {
    rect box{{q[0].x, q[0].y}, {q[0].x, q[0].y}};
    for (const ImVec2& p : q)
      box = {{std::min(box.min.x, p.x), std::min(box.min.y, p.y)}, {std::max(box.max.x, p.x), std::max(box.max.y, p.y)}};
    return has_area(intersection(box, {view.origin, view.origin + view.size}));
  }

  /// @brief What to add to @p other's coordinates to get the scene's.
  vec2 shift(const world_scene& other) const {
    return world->scenes[current].to_local(other.to_world({}));
  }

  rect bounds(const world_scene& other) const {
    const rect b = other.local_bounds();
    return {b.min + shift(other), b.max + shift(other)};
  }
};

std::optional<world_in_view> world_around(const context& gs, const scene& sc, const view_2d& view) {
  if (!gs.editor_manager)
    return std::nullopt;
  const auto asset = load_world(const_cast<context&>(gs), gs.editor_manager->world_path());
  if (!asset)
    return std::nullopt;
  const auto world = asset->data();
  const auto index = world->find(path_of(gs, sc));
  // From above only the floor shows, and from the side only what stands; from
  // its ends a side world is edge on.
  const bool side = world->plane == world_plane::side;
  if (!index || side != (view.pitch == view_pitch::side) ||
      (side && view.heading != view_heading::north && view.heading != view_heading::south))
    return std::nullopt;
  return world_in_view{world, *index, view};
}

/// @brief The part of the convex polygon @p points inside @p r.
std::vector<vec2> clip_polygon(std::vector<vec2> points, const rect& r) {
  auto cut = [&](auto inside_by) { // signed distance inside one edge
    std::vector<vec2> out;
    for (size_t i = 0; i < points.size(); ++i) {
      const vec2 a = points[i], b = points[(i + 1) % points.size()];
      const float da = inside_by(a), db = inside_by(b);
      if (da >= 0.0f)
        out.push_back(a);
      if ((da >= 0.0f) != (db >= 0.0f))
        out.push_back(a + (b - a) * (da / (da - db)));
    }
    points = std::move(out);
  };
  cut([&](vec2 p) { return p.x - r.min.x; });
  cut([&](vec2 p) { return r.max.x - p.x; });
  cut([&](vec2 p) { return p.y - r.min.y; });
  cut([&](vec2 p) { return r.max.y - p.y; });
  return points;
}

/// @brief Draws @p picture, taken looking the way the view does, over the
///        bounds of @p other.
void draw_picture(ImDrawList* dl, const world_in_view& w, const world_scene& other,
    const scene_preview_cache::picture& picture) {
  // The tilt of a 3D view is not affine: split the picture up.
  const int cells = w.view.perspective != 0.0f ? 16 : 1;
  const rect local = other.local_bounds();
  const vec2 step = (local.max - local.min) / static_cast<float>(cells), shift = w.shift(other);
  const vec2 size = picture.area.max - picture.area.min;
  const world_plane plane = w.world->plane;
  for (int y = 0; y < cells; ++y)
    for (int x = 0; x < cells; ++x) {
      const vec2 a = local.min + vec2{step.x * static_cast<float>(x), step.y * static_cast<float>(y)}, b = a + step;
      std::vector<vec2> points;
      for (const vec2 p : {a, vec2{b.x, a.y}, b, vec2{a.x, b.y}})
        points.push_back(to_scene_preview(p, plane, w.view.heading));
      points = clip_polygon(std::move(points), picture.area);
      auto at = [&](size_t i) { return to_im(w.project(from_scene_preview(points[i], plane, w.view.heading) + shift)); };
      auto uv = [&](size_t i) { return to_im((points[i] - picture.area.min) / size); };
      for (size_t i = 1; i + 1 < points.size(); i += 2) { // a fan, two triangles at a time
        const size_t last = std::min(i + 2, points.size() - 1);
        dl->AddImageQuad(picture.texture, at(0), at(i), at(i + 1), at(last), uv(0), uv(i), uv(i + 1), uv(last),
            kNeighbourTint);
      }
    }
}

} // namespace

void render_world_neighbours(
    wish::imgui_renderer& r, const wish::context& s, const scene& sc, const view_2d& view, bool behind, ImDrawList* dl) {
  const auto& gs = static_cast<const context&>(s);
  const auto w = world_around(gs, sc, view);
  if (!w)
    return;
  dl->PushClipRect(to_im(view.origin), to_im(view.origin + view.size), true);
  for (size_t i = 0; i < w->world->scenes.size(); ++i) {
    const world_scene& other = w->world->scenes[i];
    if (i == w->current || !w->on_screen(w->corners(w->bounds(other))))
      continue;
    // Beside the scene, a neighbour covers what sticks out of the scene's
    // bounds; one laid over the scene must not hide it.
    if (behind != has_area(intersection(w->bounds(other), w->world->scenes[w->current].local_bounds())))
      continue;
    std::optional<scene_preview_cache::picture> picture;
    const auto info = preview_of(r, gs, other.scene, &picture, view.zoom * (1.0f + view.perspective), view.heading);
    if (info && picture && picture->texture && info->plane == w->world->plane && has_area(picture->area))
      draw_picture(dl, *w, other, *picture);
  }
  dl->PopClipRect();
}

void render_world_bounds(const wish::context& s, const scene& sc, const view_2d& view, ImDrawList* dl) {
  const auto w = world_around(static_cast<const context&>(s), sc, view);
  if (!w)
    return;
  const vec2 lo = view.origin, hi = view.origin + view.size;
  dl->PushClipRect(to_im(lo), to_im(hi), true);
  for (size_t i = 0; i < w->world->scenes.size(); ++i) {
    const world_scene& other = w->world->scenes[i];
    const quad q = w->corners(w->bounds(other));
    if (i == w->current || !w->on_screen(q))
      continue;
    dl->AddPolyline(q.data(), 4, kNeighbourColor, ImDrawFlags_Closed, ui_px(1.0f));
    // At the corner that is top left in this view: the top one of a diamond.
    const ImVec2 at = *std::min_element(q.begin(), q.end(), [](const ImVec2& a, const ImVec2& b) {
      return std::abs(a.y - b.y) > 0.5f ? a.y < b.y : a.x < b.x;
    });
    draw_label(dl, {std::clamp(at.x, lo.x, hi.x), std::clamp(at.y, lo.y, hi.y)}, other.label(), kNeighbourColor);
  }
  const quad own = w->corners(w->world->scenes[w->current].local_bounds());
  dl->AddPolyline(own.data(), 4, kCurrentColor, ImDrawFlags_Closed, ui_px(2.0f));
  dl->PopClipRect();
}

} // namespace bdg::genie
