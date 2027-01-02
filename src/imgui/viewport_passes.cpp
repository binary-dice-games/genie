// MIT License © 2026 Binary Dice Games
/// @file viewport_passes.cpp
#include "src/imgui/viewport_frame.hpp"

#include "src/events/event_manager.hpp"
#include "src/imgui/pipeline_library.hpp"
#include "src/render/fullscreen_quad.hpp"
#include "src/render/viewport_pipelines.hpp"

#include <context/file_service.hpp>
#include <imgui.h>

#include <algorithm>
#include <cstddef>
#include <utility>

#if defined(GENIE_SDL3_GPU_ENABLED) || defined(GENIE_SDL3_GL_ENABLED)

namespace bdg::genie::viewport {

using namespace bdg::bison;

namespace {

/// The six textures the lighting pass reads.
struct lighting_inputs {
  ImTextureID albedo{}, normal{}, shadow_mask{}, facing{}, occlusion{}, sight_window{};
};

void draw_lighting(deferred_capable_renderer& gpu, const gpu_lighting_uniforms& uniforms, const lighting_inputs& in,
    gpu_target_format format, int targets) {
  const lighting_variant variant = lighting_variant_for(uniforms, targets);
  const gpu_pipeline_id pipeline = pipeline_library::builtin(gpu,
      pipeline_key(pipeline_kind::lighting,
          {static_cast<uint64_t>(format), static_cast<uint64_t>(targets), static_cast<uint64_t>(variant)}),
      [&] { return lighting_pipeline_desc(format, targets, variant); });
  gpu.draw_gpu(pipeline, kFullscreenQuad, 4, kFullscreenIndices, 6,
      {in.albedo, in.normal, in.shadow_mask, in.facing, in.occlusion, in.sight_window}, &uniforms, sizeof(uniforms));
}

/// The aux pass: the main list's runs again, with motion/depth/mask (spec/34
/// DESIGN 3.5).
gpu_target_group draw_aux_pass(viewport_frame& f, geometry_buffer geometry) {
  f.motion->transforms = std::move(f.transforms);
  f.motion->base_prev = f.view;
  f.motion->has_prev = true;
  gpu_pass_desc desc{f.rw, f.rh, /*color_count=*/2};
  desc.target_id = reserve_post_target(f.gpu, f.state_key, kPostTargetAux);
  const gpu_target_group targets = f.gpu.begin_gpu_pass(desc);
  f.count_pass(static_cast<double>(draw_aux_geometry(f.gpu,
      pipeline_library::builtin(f.gpu, pipeline_key(pipeline_kind::aux), aux_pipeline_desc), f.geometry.main,
      geometry)));
  f.gpu.end_gpu_pass();
  return targets;
}

/// The mask the lighting pass samples (spec/33_2d_shadows/DESIGN.md). Without
/// a shadow light it is a cached 1x1 zero texture (no shadow, no extra pass).
ImTextureID draw_shadow_mask(viewport_frame& f) {
  const ImTextureID none = f.gpu.create_solid_texture(0, 0, 0, 0);
  if (f.lights.shadows.empty())
    return none;
  shadow_pass_params sp;
  sp.width = f.rw;
  sp.height = f.rh;
  sp.scale = f.settings.shadow_scale;
  sp.zoom = f.view.zoom;
  sp.quality = f.settings.shadows;
  sp.max_casters = f.settings.shadow_max_casters;
  sp.texture_slots = f.settings.batch_textures;
  f.enter(perf::system_id::shadows);
  const shadow_pass_result result = render_shadow_pass(f.gpu, f.shadow_layers, f.lights.shadows, sp);
  f.count(perf::counter_id::render_passes, result.passes);
  f.count(perf::counter_id::draw_calls, result.draws);
  return result.rendered ? result.mask : none;
}

/// Layers drawn after post-processing: their own G-buffer and lighting pass,
/// laid over the chain's result by its present pass (spec/34 DESIGN 3.9).
void draw_overlay_layers(viewport_frame& f, lighting_inputs lighting, post_frame_inputs& post) {
  gpu_pass_desc desc{f.rw, f.rh, /*color_count=*/3};
  desc.target_id = reserve_post_target(f.gpu, f.state_key, kPostTargetOverlayGbuffer);
  const gpu_target_group gbuffer = f.gpu.begin_gpu_pass(desc);
  draw_geometry(f.gpu, f.geometry.overlay);
  f.gpu.end_gpu_pass();
  f.count_pass(static_cast<double>(f.geometry.overlay.runs.size()));
  // A HUD with nothing lit in it needs no lighting pass: its albedo is the
  // image, with colours weighted by coverage.
  post.overlay_premultiplied = f.geometry.overlay.unlit();
  if (post.overlay_premultiplied) {
    post.overlay_lit = f.gpu.gpu_target_texture(gbuffer, 0);
    return;
  }
  gpu_pass_desc lit_desc{f.rw, f.rh, /*color_count=*/1};
  lit_desc.target_id = reserve_post_target(f.gpu, f.state_key, kPostTargetOverlayLit);
  const gpu_target_group lit = f.gpu.begin_gpu_pass(lit_desc);
  lighting.albedo = f.gpu.gpu_target_texture(gbuffer, 0);
  lighting.normal = f.gpu.gpu_target_texture(gbuffer, 1);
  lighting.facing = f.gpu.gpu_target_texture(gbuffer, 2);
  lighting.shadow_mask = f.gpu.create_solid_texture(0, 0, 0, 0);
  draw_lighting(f.gpu, f.lights.uniforms, lighting, gpu_target_format::RGBA8, 1);
  f.gpu.end_gpu_pass();
  f.count_pass(1);
  post.overlay_lit = f.gpu.gpu_target_texture(lit, 0);
}

/// The camera, pointer, light and time inputs of the chain.
void fill_post_inputs(const viewport_frame& f, post_frame_inputs& in) {
  const game_camera& cam = f.camera;
  in.clears = cam.clears;
  in.background = {cam.background.x, cam.background.y, cam.background.z, cam.background.w};
  in.exposure = cam.exposure;
  in.tint = {cam.filter_gamma.x, cam.filter_gamma.y, cam.filter_gamma.z};
  in.tone = cam.component ? cam.component->tone_mapper() : post::tonemapper::None;
  in.viewport_width = f.width;
  in.viewport_height = f.height;
  in.upscale_nearest = !f.limited && (!cam.component || cam.component->upscale_nearest());
  const vec2 at = f.view.camera;
  const float zoom = f.view.zoom;
  in.camera = {at.x, at.y, zoom, cam.component ? cam.component->orthographic_size() : 360.0f};
  if (cam.component) {
    const vec2 range = cam.component->distance_range();
    in.distance_range = {range.x, range.y};
  }
  const ImVec2 origin = ImGui::GetCursorScreenPos();
  const ImVec2 mouse = ImGui::GetMousePos();
  if (ImGui::IsMousePosValid()) {
    const float u = (mouse.x - origin.x) / float(f.width);
    const float v = (mouse.y - origin.y) / float(f.height);
    const float buttons = (ImGui::IsMouseDown(0) ? 1.0f : 0.0f) + (ImGui::IsMouseDown(1) ? 2.0f : 0.0f) +
        (ImGui::IsMouseDown(2) ? 4.0f : 0.0f);
    const bool inside = u >= 0.0f && v >= 0.0f && u <= 1.0f && v <= 1.0f;
    in.pointer = {u, v, buttons, inside ? 1.0f : 0.0f};
  }
  const gpu_lighting_uniforms& uniforms = f.lights.uniforms;
  for (int32_t i = 0; i < uniforms.light_count; ++i) {
    const gpu_light_uniform& l = uniforms.lights[i];
    in.lights.push_back({(l.pos_x - at.x) * zoom / float(f.rw) + 0.5f, (l.pos_y - at.y) * zoom / float(f.rh) + 0.5f,
        l.range * zoom / float(f.rh), static_cast<float>(l.light_type), l.color_r * l.intensity,
        l.color_g * l.intensity, l.color_b * l.intensity, 0.0f});
  }
  in.time_seconds = f.time();
  in.frame_index = f.gpu.frames_presented();
  if (f.offscreen && f.offscreen->view->fixed_inputs) {
    const offscreen_inputs& fixed = *f.offscreen->view->fixed_inputs;
    in.time_seconds = fixed.time;
    in.shader_frame = fixed.frame;
    in.pointer = fixed.pointer;
  }
}

/// The post-processing chain (spec/34_post_processing/DESIGN.md section 4).
post_frame_result draw_post_chain(viewport_frame& f, const post_frame_inputs& in) {
  const auto resolve_texture = [&](const std::string& path) -> ImTextureID {
    const auto full = wish::file_service::resolve_or_fetch(
        path, f.s.resource_dir, f.s.allow_absolute_paths, f.s.allow_url_fetch, image_extensions());
    return full.empty() ? ImTextureID{}
                        : f.r.get_or_load_texture(full.string(), f.s.resource_dir, &f.s.embedded_crc32s);
  };
  const post_frame_result post =
      run_post_chain(f.gpu, f.state_key, f.post_generation, *f.plan, in, resolve_texture);
  release_idle_post_states(f.gpu, in.frame_index);
  f.count(perf::counter_id::post_passes, post.passes_run);
  f.count(perf::counter_id::render_passes, post.passes_run);
  f.count(perf::counter_id::draw_calls, post.passes_run);
  if (f.offscreen && f.offscreen->view->report) {
    offscreen_report& report = *f.offscreen->view->report;
    report.effects_run = post.effects_run;
    report.effects_failed = post.effects_failed;
    if (post.effects_failed > 0)
      report.error = post.error;
  }
  return post;
}

} // namespace

viewport_images run_viewport_passes(viewport_frame& f) {
  deferred_capable_renderer& gpu = f.gpu;
  const post::post_plan& plan = *f.plan;
  const auto notify = [&](key_t event) {
    if (f.gs.event_manager && !f.offscreen)
      f.gs.event_manager->dispatch({event});
  };

  // Three G-buffer targets (albedo, normal, facing), no depth attachment
  // (spec/28_unified_deferred_rendering/DESIGN.md section 3.2). One upload,
  // then one draw call per run, in order.
  f.enter(perf::system_id::geometry_pass);
  f.count_pass(static_cast<double>(f.geometry.main.runs.size()));
  gpu_pass_desc gbuffer_desc{f.rw, f.rh, /*color_count=*/3};
  gbuffer_desc.slot = f.target_slot;
  const gpu_target_group gbuffer = gpu.begin_gpu_pass(gbuffer_desc);
  const geometry_buffer geometry = draw_geometry(gpu, f.geometry.main);
  gpu.end_gpu_pass();

  const gpu_target_group aux = f.motion ? draw_aux_pass(f, geometry) : nullptr;

  lighting_inputs lighting;
  lighting.shadow_mask = draw_shadow_mask(f);

  f.enter(perf::system_id::lighting);
  f.count_pass(1);
  const gpu_target_format lit_format = plan.runs ? plan.scene_format : gpu_target_format::RGBA8;
  // Targets: lit, illumination (`light` input), sight.
  const int lit_count = f.lights.uniforms.sight.enabled ? 3 : plan.runs && plan.needs_light ? 2 : 1;
  gpu_pass_desc lit_desc{f.rw, f.rh, lit_count, lit_format};
  lit_desc.slot = f.target_slot;
  // With a chain the lit target is the state's own: a 2-target shape-keyed
  // group would be the G-buffer's.
  if (plan.runs)
    lit_desc.target_id = reserve_post_target(gpu, f.state_key, kPostTargetLit);
  const gpu_target_group lit = gpu.begin_gpu_pass(lit_desc);
  lighting.albedo = gpu.gpu_target_texture(gbuffer, 0);
  lighting.normal = gpu.gpu_target_texture(gbuffer, 1);
  lighting.facing = gpu.gpu_target_texture(gbuffer, 2);
  // The occlusion map, or an all-"no hit" texel when no light is occluded.
  lighting.occlusion = f.lights.occlusion ? f.lights.occlusion : gpu.create_solid_texture(255, 255, 255, 255);
  lighting.sight_window = f.lights.sight_window ? f.lights.sight_window : gpu.create_solid_texture(0, 0, 0, 0);
  draw_lighting(gpu, f.lights.uniforms, lighting, lit_format, lit_count);
  gpu.end_gpu_pass();
  notify("scene_rendered"_key);

  viewport_images out;
  out.final_group = lit;
  out.image = gpu.gpu_target_texture(lit, 0);
  out.albedo = lighting.albedo;
  if (!plan.runs)
    return out;

  post_frame_inputs in;
  if (!f.geometry.overlay.runs.empty())
    draw_overlay_layers(f, lighting, in);
  f.enter(perf::system_id::post);
  in.lit = out.image;
  in.albedo = lighting.albedo;
  in.normal = lighting.normal;
  if (lit_count >= 2)
    in.light = gpu.gpu_target_texture(lit, 1);
  if (lit_count == 3)
    in.sight = gpu.gpu_target_texture(lit, 2);
  if (aux) {
    in.aux_motion = gpu.gpu_target_texture(aux, 0);
    in.aux_mask = gpu.gpu_target_texture(aux, 1);
  }
  fill_post_inputs(f, in);
  const post_frame_result post = draw_post_chain(f, in);
  out.final_group = post.group;
  out.image = post.texture;
  notify("post_processed"_key);
  return out;
}

} // namespace bdg::genie::viewport

#endif // GENIE_SDL3_GPU_ENABLED || GENIE_SDL3_GL_ENABLED
