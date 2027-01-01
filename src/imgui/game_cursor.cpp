// MIT License © 2026 Binary Dice Games
/// @file game_cursor.cpp
/// @brief The game's mouse cursor over a game view: given to the window or
///        drawn into the picture (spec/12_input/DESIGN.md "Mouse cursors").
#include "src/imgui/viewport_frame.hpp"
#include "src/perf/memory_report.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#if defined(GENIE_SDL3_GPU_ENABLED) || defined(GENIE_SDL3_GL_ENABLED)

namespace bdg::genie::viewport {

namespace {

/// The textures of the cursor drawn last. Of one renderer.
struct cursor_textures {
  std::shared_ptr<const baked::cursor_data> data;
  std::vector<gpu_dynamic_texture> frames; ///< Null until first drawn.
};

ImTextureID texture_of(deferred_capable_renderer& gpu, const cursor_image& cursor) {
  cursor_textures& kept = gpu.state<cursor_textures>();
  if (kept.data != cursor.data) {
    for (const gpu_dynamic_texture texture : kept.frames)
      if (texture)
        gpu.destroy_dynamic_texture(texture);
    kept.data = cursor.data;
    kept.frames.assign(cursor.data->frames.size(), nullptr);
  }
  gpu_dynamic_texture& texture = kept.frames[cursor.frame];
  if (!texture) {
    texture = gpu.create_dynamic_texture(cursor.data->width, cursor.data->height);
    perf::memory_monitor::instance().label(texture, perf::memory_category::textures, "Mouse cursor");
    gpu.update_dynamic_texture(texture, reinterpret_cast<const uint8_t*>(cursor.data->frames[cursor.frame].data()));
  }
  return gpu.dynamic_texture_handle(texture);
}

/// Whether a quad of @p list reaches into the clip-space @p area.
bool any_quad_in(const geometry_list& list, const rect& area) {
  for (size_t i = 0; i + 4 <= list.vertices.size(); i += 4) {
    const packed_vertex* v = &list.vertices[i];
    const auto [left, right] = std::minmax({v[0].x, v[1].x, v[2].x, v[3].x});
    const auto [top, bottom] = std::minmax({v[0].y, v[1].y, v[2].y, v[3].y});
    if (left < area.max.x && right > area.min.x && top < area.max.y && bottom > area.min.y)
      return true;
  }
  return false;
}

} // namespace

void find_game_cursor(viewport_frame& f) {
  const context& gs = f.gs;
  if (!f.game_view || f.offscreen || !gs.cursor_manager || gs.simulation_now() == context::simulation_state::stopped)
    return;
  // Also while a button is held, which makes the view the active item.
  if (!ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem))
    return;
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const bool over_picture = ImGui::IsMouseHoveringRect(at, ImVec2(at.x + float(f.width), at.y + float(f.height)));
  // The player's window is the game's, all of it.
  if (!over_picture && !gs.owns_window)
    return;
  cursor_image cursor = gs.cursor_manager->image();
  if (!cursor.custom())
    return;
  // A finger has no cursor, and the picture ends where the view does.
  const bool finger = ImGui::GetIO().MouseSource == ImGuiMouseSource_TouchScreen;
  if (cursor.in_picture() && (finger || !over_picture))
    cursor.mode = cursor_mode::system;
  f.cursor = std::move(cursor);
}

void draw_game_cursor(viewport_frame& f) {
  if (!f.cursor || !f.cursor->in_picture())
    return;
  const baked::cursor_data& data = *f.cursor->data;
  const ImVec2 origin = ImGui::GetCursorScreenPos();
  const ImVec2 mouse = ImGui::GetMousePos();
  // As large on screen as the system would draw it, also in a view rendered at
  // another resolution. The pixel that points is the one under the mouse.
  const vec2 scale{float(f.rw) / float(f.width), float(f.rh) / float(f.height)};
  const vec2 min{
      std::floor((mouse.x - origin.x) * scale.x) - float(data.hotspot_x) * scale.x,
      std::floor((mouse.y - origin.y) * scale.y) - float(data.hotspot_y) * scale.y};
  const vec2 max{min.x + float(data.width) * scale.x, min.y + float(data.height) * scale.y};
  const rect area{
      {min.x / float(f.rw) * 2.0f - 1.0f, min.y / float(f.rh) * 2.0f - 1.0f},
      {max.x / float(f.rw) * 2.0f - 1.0f, max.y / float(f.rh) * 2.0f - 1.0f}};

  frame_builder& geometry = f.geometry;
  // Layers drawn after post-processing would cover it.
  geometry.set_overlay(any_quad_in(geometry.overlay, area));
  geometry.set_clip(std::nullopt);
  geometry.set_fade(1.0f);
  geometry.set_filter(std::nullopt); // the texture's own, set below
  if (geometry.recording_aux()) {
    aux_recorder& aux = geometry.aux;
    aux.object_moved = false;
    aux.lv_prev = aux.lv; // no motion blur
    aux.depth = 0.0f;
    aux.mask = color3{0.0f, 0.0f, 0.0f};
  }
  quad_material material;
  material.albedo = texture_of(f.gpu, *f.cursor);
  if (!material.albedo)
    return;
  f.gpu.set_texture_filter(material.albedo, scale.x < 1.0f ? texture_filter::Linear : texture_filter::Nearest);
  const auto corner = [&](float x, float y, float u, float v) {
    return geometry_vertex{x, y, u, v, /*emissive=*/1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
  };
  geometry.append_quad(
      material,
      {corner(area.min.x, area.min.y, 0.0f, 0.0f),
       corner(area.max.x, area.min.y, 1.0f, 0.0f),
       corner(area.max.x, area.max.y, 1.0f, 1.0f),
       corner(area.min.x, area.max.y, 0.0f, 1.0f)});
}

} // namespace bdg::genie::viewport

#endif // GENIE_SDL3_GPU_ENABLED || GENIE_SDL3_GL_ENABLED
