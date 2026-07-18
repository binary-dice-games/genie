// MIT License © 2026 Binary Dice Games
/// @file genie_ui_renderer.cpp
/// @brief Implements render_viewport() (DESIGN.md §7.3-7.5).
#include "src/imgui/genie_ui_renderer.hpp"

#ifdef WISH_IMGUI_ENABLED

#include "src/assets/material_asset.hpp"
#include "src/assets/texture_asset.hpp"
#include "src/render/deferred_renderer.hpp"
#include "src/scene/material_component.hpp"
#include "src/scene/mesh_component.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"

#include <context/file_service.hpp>

#include <imgui.h>

#include <cstdint>
#include <cstddef>
#include <string>
#include <vector>

#ifdef GENIE_SDL3_GPU_ENABLED
#include "src/imgui/genie_shaders.hpp"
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

#ifdef GENIE_SDL3_GPU_ENABLED

constexpr int kMaxLights = 16;

// Deferred geometry pass vertex: clip-space (NDC) position, texture uv, and
// this quad's base depth (pose_component::"depth" -- the geometry
// fragment shader adds a per-pixel offset sampled from the material's
// depth_texture, DESIGN.md §12).
struct geometry_vertex {
  float x, y;
  float u, v, depth;
};

// Deferred lighting pass vertex: a hardcoded full-screen quad needs only
// clip-space position and uv, no per-object data.
struct fullscreen_vertex {
  float x, y, u, v;
};

// Mirrors lighting.frag.glsl's `gpu_light` struct field-for-field. Packed as
// four 16-byte (4-float) groups throughout so std140 uniform-block layout
// rules can't introduce implicit padding surprises -- verify against the
// actual shader compiler once buildable (see lighting.frag.glsl's note).
struct gpu_light_uniform {
  float pos_x, pos_y, pos_z, _pad0;
  float dir_x, dir_y, _pad1, _pad2;
  float color_r, color_g, color_b, intensity;
  float range;
  int32_t light_type; // 0 = Point, 1 = Directional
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

gpu_pipeline_desc geometry_pipeline_desc() {
  gpu_pipeline_desc desc;
  desc.vertex_shader.stage = gpu_shader_desc::shader_stage::vertex;
  desc.vertex_shader.bytecode = geometry_vert_spv();
  desc.fragment_shader.stage = gpu_shader_desc::shader_stage::fragment;
  desc.fragment_shader.bytecode = geometry_frag_spv();
  desc.fragment_shader.sampler_count = 3; // albedo, normal, depth
  desc.vertex_layout = {
      {gpu_vertex_attr::format::float2, static_cast<uint32_t>(offsetof(geometry_vertex, x))},
      {gpu_vertex_attr::format::float3, static_cast<uint32_t>(offsetof(geometry_vertex, u))},
  };
  desc.vertex_stride = sizeof(geometry_vertex);
  desc.color_target_count = 3;
  desc.depth_test = true;
  desc.depth_write = true;
  return desc;
}

gpu_pipeline_desc lighting_pipeline_desc() {
  gpu_pipeline_desc desc;
  desc.vertex_shader.stage = gpu_shader_desc::shader_stage::vertex;
  desc.vertex_shader.bytecode = lighting_vert_spv();
  desc.fragment_shader.stage = gpu_shader_desc::shader_stage::fragment;
  desc.fragment_shader.bytecode = lighting_frag_spv();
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

#endif // GENIE_SDL3_GPU_ENABLED

} // namespace

void render_viewport(wish::imgui_renderer& r, const wish::ui_element& node, const wish::context& s) {
  auto mode = node.get_as<key_t>("render_mode"_key, "Forward"_key);
  if (mode.id == "Deferred"_key.id) {
    render_viewport_deferred(r, node, s);
    return;
  }
  render_viewport_forward(r, node, s);
}

void render_viewport_forward(wish::imgui_renderer& r, const wish::ui_element& node, const wish::context& s) {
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

#ifdef GENIE_SDL3_GPU_ENABLED

void render_viewport_deferred(wish::imgui_renderer& r, const wish::ui_element& node, const wish::context& s) {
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

  auto* gpu = dynamic_cast<deferred_capable_renderer*>(&r);
  if (!gpu) {
    reserve();
    return;
  }

  gpu_target_group gbuffer = gpu->begin_gpu_pass(gpu_pass_desc{width, height, /*color_count=*/3, /*depth_stencil=*/true});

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

  // World -> screen pixels (same convention as render_viewport_forward's
  // to_screen()) -> clip space (NDC in [-1,1], Y flipped since screen space
  // is Y-down but this shader pipeline's clip space follows the standard
  // Y-up GL/Vulkan convention). Verify against the real SDL_GPU backend's
  // actual clip-space convention once buildable -- see geometry.vert.glsl's
  // note.
  auto to_clip = [&](vec2 world) {
    float sx = (world.x - camera_x) * camera_zoom + float(width) * 0.5f;
    float sy = (world.y - camera_y) * camera_zoom + float(height) * 0.5f;
    return ImVec2(sx / float(width) * 2.0f - 1.0f, 1.0f - sy / float(height) * 2.0f);
  };

  gpu_pipeline_id geom_pipeline = gpu->create_gpu_pipeline(geometry_pipeline_desc());
  ImTextureID flat_normal = gpu->create_solid_texture(128, 128, 255, 255);
  ImTextureID zero_depth = gpu->create_solid_texture(0, 0, 0, 255);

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

      ImTextureID albedo_tex = resolve_texture(r, *tex, s);
      if (!albedo_tex)
        continue;

      auto* normal_field = mat->findField<dynamic_ptr>("normal_texture"_key);
      auto* normal_asset = normal_field && *normal_field ? dynamic_cast<texture_asset*>(normal_field->get()) : nullptr;
      ImTextureID normal_tex = normal_asset ? resolve_texture(r, *normal_asset, s) : ImTextureID{};
      if (!normal_tex)
        normal_tex = flat_normal;

      auto* depth_field = mat->findField<dynamic_ptr>("depth_texture"_key);
      auto* depth_asset = depth_field && *depth_field ? dynamic_cast<texture_asset*>(depth_field->get()) : nullptr;
      ImTextureID depth_tex = depth_asset ? resolve_texture(r, *depth_asset, s) : ImTextureID{};
      if (!depth_tex)
        depth_tex = zero_depth;

      component* pose_comp = obj->find_component("PoseComponent"_key);
      float base_depth = pose_comp ? pose_comp->get_as<float>("depth"_key, 0.0f) : 0.0f;

      rect local = mesh->local_cell_rect(cell.cell_index);
      transform2d world = obj->world_transform();
      ImVec2 c1 = to_clip(world.apply({local.min.x, local.min.y}));
      ImVec2 c2 = to_clip(world.apply({local.max.x, local.min.y}));
      ImVec2 c3 = to_clip(world.apply({local.max.x, local.max.y}));
      ImVec2 c4 = to_clip(world.apply({local.min.x, local.max.y}));

      // Same grid-cell UV partition as render_viewport_forward.
      int32_t cols = mesh->get_as<int32_t>("grid_cols"_key, 1);
      int32_t rows = mesh->get_as<int32_t>("grid_rows"_key, 1);
      cols = cols > 0 ? cols : 1;
      rows = rows > 0 ? rows : 1;
      int col = cell.cell_index % cols;
      int row = cell.cell_index / cols;
      float u0 = float(col) / float(cols);
      float v0 = float(row) / float(rows);
      float u1 = float(col + 1) / float(cols);
      float v1 = float(row + 1) / float(rows);

      geometry_vertex verts[4] = {
          {c1.x, c1.y, u0, v0, base_depth},
          {c2.x, c2.y, u1, v0, base_depth},
          {c3.x, c3.y, u1, v1, base_depth},
          {c4.x, c4.y, u0, v1, base_depth},
      };
      static constexpr uint16_t kQuadIndices[6] = {0, 1, 2, 0, 2, 3};
      gpu->draw_gpu(geom_pipeline, verts, 4, kQuadIndices, 6, {albedo_tex, normal_tex, depth_tex});
    }
  });

  gpu->end_gpu_pass();

  gpu_target_group lit_targets =
      gpu->begin_gpu_pass(gpu_pass_desc{width, height, /*color_count=*/1, /*depth_stencil=*/false});

  gpu_lighting_uniforms uniforms{};
  uniforms.camera_x = camera_x;
  uniforms.camera_y = camera_y;
  uniforms.camera_zoom = camera_zoom;
  uniforms.viewport_width = float(width);
  uniforms.viewport_height = float(height);
  uniforms.light_count = 0;

  sc->for_each_layer_ordered([&](key_t, layer& lyr) {
    if (!lyr.get_as<bool>("visible"_key, true))
      return;
    lyr.for_each_descendant([&](object& obj) {
      if (uniforms.light_count >= kMaxLights)
        return;
      component* light = obj.find_component("LightComponent"_key);
      if (!light)
        return;

      transform2d world = obj.world_transform();
      component* pose_comp = obj.find_component("PoseComponent"_key);
      float depth = pose_comp ? pose_comp->get_as<float>("depth"_key, 0.0f) : 0.0f;

      auto light_type = light->get_as<key_t>("light_type"_key, "Point"_key);
      bool directional = light_type.id == "Directional"_key.id;
      vec2 dir{0.0f, -1.0f};
      if (directional)
        dir = world.apply_vector({0.0f, -1.0f});

      gpu_light_uniform& u = uniforms.lights[uniforms.light_count];
      u.pos_x = world.tx;
      u.pos_y = world.ty;
      u.pos_z = depth;
      u.dir_x = dir.x;
      u.dir_y = dir.y;
      u.color_r = light->get_as<float>("color_r"_key, 1.0f);
      u.color_g = light->get_as<float>("color_g"_key, 1.0f);
      u.color_b = light->get_as<float>("color_b"_key, 1.0f);
      u.intensity = light->get_as<float>("intensity"_key, 1.0f);
      u.range = light->get_as<float>("range"_key, 200.0f);
      u.light_type = directional ? 1 : 0;
      ++uniforms.light_count;
    });
  });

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

  if (gs.event_manager)
    gs.event_manager->dispatch({"scene_rendered"_key});

  ImTextureID lit_tex = gpu->gpu_target_texture(lit_targets, 0);
  float gamma = node.get_as<float>("gamma"_key, 1.0f);
  ImVec4 tint_col(gamma, gamma, gamma, 1.0f);
  ImGui::ImageWithBg(
      lit_tex, ImVec2(float(width), float(height)), ImVec2(0, 0), ImVec2(1, 1), ImVec4(0, 0, 0, 0), tint_col);
}

#else // !GENIE_SDL3_GPU_ENABLED

// Without GENIE_SDL3_GPU_ENABLED, no backend can ever implement
// deferred_capable_renderer (sdl3_gpu_renderer isn't compiled in), so this
// reproduces the same reserve-space no-op contract directly rather than
// pulling in genie_shaders.hpp -- keeps glslc off the default build's
// dependency list entirely (DESIGN.md §12).
void render_viewport_deferred(wish::imgui_renderer&, const wish::ui_element& node, const wish::context&) {
  int32_t width = node.get_as<int32_t>("width"_key, 0);
  int32_t height = node.get_as<int32_t>("height"_key, 0);
  if (width > 0 && height > 0)
    ImGui::Dummy(ImVec2(float(width), float(height)));
}

#endif // GENIE_SDL3_GPU_ENABLED

} // namespace bdg::genie

#endif // WISH_IMGUI_ENABLED
