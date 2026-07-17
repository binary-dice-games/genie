// MIT License © 2026 Binary Dice Games
/// @file genie_ui_renderer.cpp
/// @brief Implements render_viewport() (DESIGN.md §7.3-7.5).
#include "src/imgui/genie_ui_renderer.hpp"

#ifdef WISH_IMGUI_ENABLED

#include "src/assets/material_asset.hpp"
#include "src/assets/texture_asset.hpp"
#include "src/scene/material_component.hpp"
#include "src/scene/mesh_component.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"

#include <context/file_service.hpp>

#include <imgui.h>

#include <string>
#include <vector>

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

} // namespace

void render_viewport(wish::imgui_renderer& r, const wish::ui_element& node, const wish::context& s) {
  int32_t width = node.get_as<int32_t>("width"_key, 0);
  int32_t height = node.get_as<int32_t>("height"_key, 0);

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

  float camera_x = node.get_as<float>("camera_x"_key, 0.0f);
  float camera_y = node.get_as<float>("camera_y"_key, 0.0f);
  float camera_zoom = node.get_as<float>("camera_zoom"_key, 1.0f);
  if (camera_zoom <= 0.0f)
    camera_zoom = 1.0f;

  float half_w = (float(width) * 0.5f) / camera_zoom;
  float half_h = (float(height) * 0.5f) / camera_zoom;
  rect camera_rect{{camera_x - half_w, camera_y - half_h}, {camera_x + half_w, camera_y + half_h}};

  // World -> screen, top-left origin (matches ImGui's own Y-down convention).
  auto to_screen = [&](vec2 world) {
    return ImVec2(
        (world.x - camera_x) * camera_zoom + float(width) * 0.5f,
        (world.y - camera_y) * camera_zoom + float(height) * 0.5f);
  };

  ImDrawList draw_list(ImGui::GetDrawListSharedData());
  draw_list._ResetForNewFrame();
  draw_list.PushClipRect(ImVec2(0.0f, 0.0f), ImVec2(float(width), float(height)));

  asset_manager* am = gs.asset_manager.get();
  sc->for_each_layer_ordered([&](key_t, layer& lyr) {
    if (!lyr.get_as<bool>("visible"_key, true))
      return;
    if (!am)
      return;

    for (const mesh_cell_ref& cell : lyr.query(camera_rect)) {
      object* obj = cell.obj;
      auto* mesh = dynamic_cast<mesh_component*>(obj->find_component("MeshComponent"_key));
      auto* mat_comp = dynamic_cast<material_component*>(obj->find_component("MaterialComponent"_key));
      if (!mesh || !mat_comp)
        continue;

      material_asset* mat = mat_comp->resolved_material(*am);
      if (!mat)
        continue;

      auto* tex_field = mat->findField<dynamic_ptr>("texture"_key);
      auto* tex = tex_field && *tex_field ? dynamic_cast<texture_asset*>(tex_field->get()) : nullptr;
      if (!tex)
        continue;

      ImTextureID quad_tex = resolve_texture(r, *tex, s);
      if (!quad_tex)
        continue;

      rect local = mesh->local_cell_rect(cell.cell_index);
      transform2d world = obj->world_transform();
      ImVec2 p1 = to_screen(world.apply({local.min.x, local.min.y}));
      ImVec2 p2 = to_screen(world.apply({local.max.x, local.min.y}));
      ImVec2 p3 = to_screen(world.apply({local.max.x, local.max.y}));
      ImVec2 p4 = to_screen(world.apply({local.min.x, local.max.y}));

      // Grid cells share one material texture, subdivided proportionally
      // to their (col, row) position -- see mesh_component::local_cell_rect()'s
      // doc comment for the matching world-space partition.
      int32_t cols = mesh->get_as<int32_t>("grid_cols"_key, 1);
      int32_t rows = mesh->get_as<int32_t>("grid_rows"_key, 1);
      cols = cols > 0 ? cols : 1;
      rows = rows > 0 ? rows : 1;
      int col = cell.cell_index % cols;
      int row = cell.cell_index / cols;
      ImVec2 uv1(float(col) / float(cols), float(row) / float(rows));
      ImVec2 uv3(float(col + 1) / float(cols), float(row + 1) / float(rows));
      ImVec2 uv2(uv3.x, uv1.y);
      ImVec2 uv4(uv1.x, uv3.y);

      float tint_r = mat->get_as<float>("r"_key, 1.0f);
      float tint_g = mat->get_as<float>("g"_key, 1.0f);
      float tint_b = mat->get_as<float>("b"_key, 1.0f);
      float tint_a = mat->get_as<float>("a"_key, 1.0f);
      ImU32 tint = ImGui::ColorConvertFloat4ToU32(ImVec4(tint_r, tint_g, tint_b, tint_a));

      draw_list.AddImageQuad(quad_tex, p1, p2, p3, p4, uv1, uv2, uv3, uv4, tint);
    }
  });

  draw_list.PopClipRect();
  r.flush_draw_list(draw_list, width, height);
  r.end_render_target();

  if (gs.event_manager)
    gs.event_manager->dispatch({"scene_rendered"_key});

  // §7.5's resolved gamma post-process: an SDL_SetTextureColorMod-level
  // approximation (a flat per-channel brightness multiply), applied here as
  // the composite's tint color instead of a literal SDL call, since
  // imgui_renderer's public API has no backend-specific texture handle to
  // call SDL_SetTextureColorMod on -- ImGui::Image()'s tint_col parameter is
  // itself a vertex-color multiply over the sampled texture, the same
  // effect SDL_SetTextureColorMod would have, without genie needing raw SDL
  // access.
  float gamma = node.get_as<float>("gamma"_key, 1.0f);
  ImVec4 tint_col(gamma, gamma, gamma, 1.0f);
  ImGui::ImageWithBg(
      target_tex, ImVec2(float(width), float(height)), ImVec2(0, 0), ImVec2(1, 1), ImVec4(0, 0, 0, 0), tint_col);
}

} // namespace bdg::genie

#endif // WISH_IMGUI_ENABLED
