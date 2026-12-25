// MIT License © 2026 Binary Dice Games
/// @file post_processing.cpp
/// @brief Implements the post-processing chain runtime
///        (spec/34_post_processing/DESIGN.md section 4).
#include "src/imgui/post_processing.hpp"

#include "src/imgui/pipeline_guard.hpp"
#include "src/perf/perf_monitor.hpp"
#include "src/render/gl_gbuffer_shaders.hpp"
#include "src/render/post_builtin_shaders.hpp"
#include "src/render/post_shader_prelude.hpp"

#ifdef GENIE_SDL3_GPU_ENABLED
#include "src/imgui/genie_shaders.hpp"
#endif

#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace bdg::genie {

namespace {

// ── Full-screen draws ───────────────────────────────────────────────────────

struct fullscreen_vertex {
  float x, y, u, v;
};

// The lighting pass's quad: v = 0 is the screen's top row on every backend
// (spec/07_rendering/DESIGN.md "Clip-space orientation").
constexpr fullscreen_vertex kQuad[4] = {
    {-1.0f, -1.0f, 0.0f, 0.0f},
    {1.0f, -1.0f, 1.0f, 0.0f},
    {1.0f, 1.0f, 1.0f, 1.0f},
    {-1.0f, 1.0f, 0.0f, 1.0f},
};
constexpr uint16_t kQuadIndices[6] = {0, 1, 2, 0, 2, 3};

/// @brief Uniform block of the built-in compose/resolve/present passes.
struct builtin_uniforms {
  float u0[4];
  float u1[4];
  float u2[4];
};

uint64_t fnv1a(const void* data, size_t size, uint64_t hash = 1469598103934665603ull) {
  const auto* bytes = static_cast<const uint8_t*>(data);
  for (size_t i = 0; i < size; ++i) {
    hash ^= bytes[i];
    hash *= 1099511628211ull;
  }
  return hash;
}

template <typename T>
uint64_t mix(uint64_t hash, const T& value) {
  return fnv1a(&value, sizeof(value), hash);
}

/// @brief Target roles of one chain state; with an index they make a
///        persistent target id unique to the state.
enum class target_role : uint32_t { compose = 1, pass, resolve, history, feedback, present, reserved };

gpu_pipeline_desc fullscreen_desc() {
  gpu_pipeline_desc desc;
  desc.vertex_shader.stage = gpu_shader_desc::shader_stage::vertex;
  desc.fragment_shader.stage = gpu_shader_desc::shader_stage::fragment;
#ifdef GENIE_SDL3_GPU_ENABLED
  desc.vertex_shader.bytecode = lighting_vert_spv();
#endif
  desc.vertex_shader.glsl_desktop_source = std::string(gl_gbuffer_shaders::kLightingVertSrc);
  desc.vertex_layout = {
      {gpu_vertex_attr::format::float2, static_cast<uint32_t>(offsetof(fullscreen_vertex, x))},
      {gpu_vertex_attr::format::float2, static_cast<uint32_t>(offsetof(fullscreen_vertex, u))},
  };
  desc.vertex_stride = sizeof(fullscreen_vertex);
  desc.color_target_count = 1;
  return desc;
}

enum class builtin_pass { compose, resolve, present, region };

gpu_pipeline_desc builtin_desc(builtin_pass pass, gpu_target_format format, texture_filter filter) {
  gpu_pipeline_desc desc = fullscreen_desc();
  switch (pass) {
    case builtin_pass::compose:
#ifdef GENIE_SDL3_GPU_ENABLED
      desc.fragment_shader.bytecode = post_compose_frag_spv();
#endif
      desc.fragment_shader.glsl_desktop_source = std::string(post_builtin_shaders::kComposeFragSrc);
      desc.fragment_shader.glsl_sampler_names = {"lit_tex"};
      break;
    case builtin_pass::resolve:
#ifdef GENIE_SDL3_GPU_ENABLED
      desc.fragment_shader.bytecode = post_resolve_frag_spv();
#endif
      desc.fragment_shader.glsl_desktop_source = std::string(post_builtin_shaders::kResolveFragSrc);
      desc.fragment_shader.glsl_sampler_names = {"source_tex"};
      break;
    case builtin_pass::present:
#ifdef GENIE_SDL3_GPU_ENABLED
      desc.fragment_shader.bytecode = post_present_frag_spv();
#endif
      desc.fragment_shader.glsl_desktop_source = std::string(post_builtin_shaders::kPresentFragSrc);
      desc.fragment_shader.glsl_sampler_names = {"source_tex", "overlay_tex"};
      break;
    case builtin_pass::region:
#ifdef GENIE_SDL3_GPU_ENABLED
      desc.fragment_shader.bytecode = post_region_frag_spv();
#endif
      desc.fragment_shader.glsl_desktop_source = std::string(post_builtin_shaders::kRegionFragSrc);
      desc.fragment_shader.glsl_sampler_names = {"before_tex", "after_tex", "sight_tex"};
      break;
  }
  desc.fragment_shader.sampler_count = static_cast<uint32_t>(desc.fragment_shader.glsl_sampler_names.size());
  desc.fragment_shader.samplers.assign(desc.fragment_shader.sampler_count, gpu_sampler_state{filter, texture_wrap::Clamp});
  desc.fragment_shader.glsl_uniform_block = "BuiltinPostUniforms";
  desc.fragment_shader.uniform_buffer_size = sizeof(builtin_uniforms);
  desc.target_format = format;
  return desc;
}

gpu_pipeline_desc effect_pass_desc(const post::effect_definition& def, const post::pass_def& pass,
    const post::planned_pass& planned) {
  gpu_pipeline_desc desc = fullscreen_desc();
  desc.fragment_shader.bytecode = pass.fragment_spv;
  desc.fragment_shader.glsl_desktop_source = pass.fragment_glsl;
  desc.fragment_shader.sampler_count = static_cast<uint32_t>(pass.inputs.size());
  for (size_t i = 0; i < pass.inputs.size(); ++i) {
    desc.fragment_shader.glsl_sampler_names.push_back(post::sampler_glsl_name(pass.inputs[i]));
    desc.fragment_shader.samplers.push_back(
        planned.inputs[i].kind == post::input_kind::texture ? planned.inputs[i].sampler : gpu_sampler_state{});
  }
  desc.fragment_shader.glsl_uniform_block = "PostUniforms";
  desc.fragment_shader.uniform_buffer_size = static_cast<uint32_t>(post::uniform_block_size(def.param_decls()));
  desc.target_format = planned.format;
  return desc;
}

// ── Persistent state ────────────────────────────────────────────────────────

struct feedback_state {
  gpu_target_group groups[2] = {nullptr, nullptr};
  int current = 0;  ///< The target written this frame.
  bool valid = false;
};

/// @brief One (Viewport, camera) pair's targets, history and feedback.
struct post_state {
  const deferred_capable_renderer* gpu = nullptr;
  uint64_t key = 0;
  uint64_t signature = 0;
  uint64_t generation = 0;
  uint64_t last_frame = 0;
  std::unordered_set<uint64_t> target_ids;
  // History ring of final outputs: entry `head` is written this frame.
  std::vector<gpu_target_group> history;
  int head = 0;
  int frames_written = 0;
  std::unordered_map<int, feedback_state> feedback; ///< By chain slot.
  bool has_prev_camera = false;
  std::array<float, 4> prev_camera{};
  double prev_time = 0.0;
  post_motion_history motion;
};

std::unordered_map<uint64_t, post_state>& states() {
  static std::unordered_map<uint64_t, post_state> map;
  return map;
}

uint64_t target_id(const post_state& state, target_role role, uint64_t index) {
  uint64_t id = mix(mix(mix(1469598103934665603ull, state.key), static_cast<uint32_t>(role)), index);
  return id ? id : 1;
}

void release_state(deferred_capable_renderer& gpu, post_state& state) {
  for (uint64_t id : state.target_ids)
    gpu.release_gpu_targets(id);
  state.target_ids.clear();
}

uint64_t plan_signature(const post::post_plan& plan, const post_frame_inputs& in) {
  uint64_t hash = mix(mix(1469598103934665603ull, in.viewport_width), in.viewport_height);
  hash = mix(mix(mix(hash, plan.scene_width), plan.scene_height), plan.scene_format);
  hash = mix(hash, plan.history_depth);
  for (const post::planned_pass& p : plan.passes) {
    hash = mix(mix(mix(mix(hash, p.slot_index), p.chain_slot), p.width), p.height);
    hash = mix(mix(hash, p.format), static_cast<const void*>(p.definition.get()));
    hash = mix(hash, static_cast<int>(p.region));
  }
  return hash;
}

float seed_of(uint64_t frame) {
  const double v = std::sin(static_cast<double>(frame % 100000) * 12.9898) * 43758.5453;
  return static_cast<float>(v - std::floor(v));
}

void set_size(float (&out)[4], int w, int h) {
  out[0] = static_cast<float>(w);
  out[1] = static_cast<float>(h);
  out[2] = w > 0 ? 1.0f / static_cast<float>(w) : 0.0f;
  out[3] = h > 0 ? 1.0f / static_cast<float>(h) : 0.0f;
}

} // namespace

namespace {

post_state& state_for(deferred_capable_renderer& gpu, uint64_t state_key) {
  const uint64_t full_key = mix(state_key, static_cast<const void*>(&gpu));
  post_state& state = states()[full_key];
  state.gpu = &gpu;
  state.key = full_key;
  return state;
}

} // namespace

uint64_t reserve_post_target(deferred_capable_renderer& gpu, uint64_t state_key, uint32_t slot) {
  post_state& state = state_for(gpu, state_key);
  const uint64_t id = target_id(state, target_role::reserved, slot);
  state.target_ids.insert(id);
  return id;
}

void reset_post_state(deferred_capable_renderer& gpu, uint64_t state_key) {
  post_state& state = state_for(gpu, state_key);
  post_state fresh;
  fresh.gpu = state.gpu;
  fresh.key = state.key;
  fresh.last_frame = state.last_frame;
  fresh.target_ids = std::move(state.target_ids); // reused
  state = std::move(fresh);
}

void release_post_state(deferred_capable_renderer& gpu, uint64_t state_key) {
  const auto it = states().find(mix(state_key, static_cast<const void*>(&gpu)));
  if (it == states().end())
    return;
  release_state(gpu, it->second);
  states().erase(it);
}

gpu_target_group copy_to_target(
    deferred_capable_renderer& gpu, ImTextureID source, uint64_t target_id, int width, int height) {
  builtin_uniforms u{};
  const gpu_pipeline_id pipeline = try_create_pipeline(
      gpu, builtin_desc(builtin_pass::present, gpu_target_format::RGBA8, texture_filter::Nearest), "copy pass");
  const gpu_target_group group = gpu.begin_gpu_pass({width, height, 1, gpu_target_format::RGBA8, target_id});
  gpu.draw_gpu(pipeline, kQuad, 4, kQuadIndices, 6, {source, source}, &u, sizeof(u));
  gpu.end_gpu_pass();
  return group;
}

post_motion_history& post_motion_history_of(deferred_capable_renderer& gpu, uint64_t state_key) {
  return state_for(gpu, state_key).motion;
}

post_frame_result run_post_chain(deferred_capable_renderer& gpu, uint64_t state_key, uint64_t generation,
    const post::post_plan& plan, const post_frame_inputs& in, const post_texture_resolver& resolve_texture) {
  post_frame_result result;
  post_state& state = state_for(gpu, state_key);
  state.last_frame = in.frame_index;

  // Any change of shape, size or camera generation is a cut.
  const uint64_t signature = plan_signature(plan, in);
  if (signature != state.signature || generation != state.generation) {
    // Targets are kept (a shape change recreates them); only their contents
    // stop counting as history.
    state.history.clear();
    state.head = 0;
    state.frames_written = 0;
    state.feedback.clear();
    state.has_prev_camera = false;
    state.signature = signature;
    state.generation = generation;
  }

  const ImTextureID black = gpu.create_solid_texture(0, 0, 0, 0);
  const ImTextureID white = gpu.create_solid_texture(255, 255, 255, 255);
  const ImTextureID flat_normal = gpu.create_solid_texture(128, 128, 255, 255);

  auto run_pass = [&](uint64_t id, int w, int h, gpu_target_format format, gpu_pipeline_id pipeline,
                      const std::vector<ImTextureID>& textures, const void* uniforms,
                      size_t uniform_bytes) -> gpu_target_group {
    state.target_ids.insert(id);
    gpu_pass_desc desc{w, h, 1, format, id};
    gpu_target_group group = gpu.begin_gpu_pass(desc);
    gpu.draw_gpu(pipeline, kQuad, 4, kQuadIndices, 6, textures, uniforms, uniform_bytes);
    gpu.end_gpu_pass();
    ++result.passes_run;
    return group;
  };

  // ── Compose: lit over the camera background (DESIGN 6.8) ──────────────────
  gpu_target_group scene_group = nullptr;
  {
    builtin_uniforms u{};
    std::copy(in.background.begin(), in.background.end(), u.u0);
    u.u1[0] = in.clears ? 1.0f : 0.0f;
    gpu_pipeline_id pipeline =
        try_create_pipeline(gpu, builtin_desc(builtin_pass::compose, plan.scene_format, texture_filter::Nearest), "post-processing compose pass");
    scene_group = run_pass(target_id(state, target_role::compose, 0), plan.scene_width, plan.scene_height,
        plan.scene_format, pipeline, {in.lit ? in.lit : black}, &u, sizeof(u));
  }
  const ImTextureID scene_tex = gpu.gpu_target_texture(scene_group, 0);

  // ── History ring (DESIGN 3.6) ──────────────────────────────────────────────
  const int depth = plan.history_depth;
  if (static_cast<int>(state.history.size()) != depth) {
    state.history.assign(static_cast<size_t>(depth), nullptr);
    state.head = 0;
    state.frames_written = 0;
  }
  auto history_texture = [&](int frames_back) -> ImTextureID {
    // frames_back 0 = last frame's output.
    if (depth == 0 || frames_back >= depth || frames_back >= state.frames_written)
      return scene_tex;
    const int index = ((state.head - 1 - frames_back) % depth + depth) % depth;
    gpu_target_group group = state.history[static_cast<size_t>(index)];
    return group ? gpu.gpu_target_texture(group, 0) : scene_tex;
  };

  // ── Frame uniforms shared by every effect pass ──────────────────────────────
  post::frame_uniforms frame{};
  set_size(frame.scene_size, plan.scene_width, plan.scene_height);
  set_size(frame.viewport_size, in.viewport_width, in.viewport_height);
  const double dt = state.prev_time > 0.0 ? std::max(0.0, in.time_seconds - state.prev_time) : 0.0;
  state.prev_time = in.time_seconds;
  frame.time[0] = static_cast<float>(in.time_seconds);
  frame.time[1] = static_cast<float>(in.time_seconds);
  frame.time[2] = static_cast<float>(dt);
  const uint64_t shader_frame = in.shader_frame.value_or(in.frame_index);
  frame.time[3] = static_cast<float>(shader_frame);
  std::copy(in.camera.begin(), in.camera.end(), frame.camera);
  const std::array<float, 4>& prev = state.has_prev_camera ? state.prev_camera : in.camera;
  std::copy(prev.begin(), prev.end(), frame.prev_camera);
  state.prev_camera = in.camera;
  state.has_prev_camera = true;
  std::copy(in.pointer.begin(), in.pointer.end(), frame.pointer);
  frame.misc[1] = depth == 0 || state.frames_written >= depth ? 1.0f : 0.0f;
  frame.misc[2] = seed_of(shader_frame);
  frame.misc[3] = plan.hdr ? 1.0f : 0.0f;
  frame.distance_range[0] = in.distance_range[0];
  frame.distance_range[1] = in.distance_range[1];
  const size_t light_count = std::min(in.lights.size(), static_cast<size_t>(post::kMaxPostLights));
  frame.light_count[0] = static_cast<float>(light_count);
  for (size_t i = 0; i < light_count; ++i) {
    std::memcpy(frame.lights[2 * i], in.lights[i].data(), 4 * sizeof(float));
    std::memcpy(frame.lights[2 * i + 1], in.lights[i].data() + 4, 4 * sizeof(float));
  }

  // ── Chain ──────────────────────────────────────────────────────────────────
  gpu_target_group current_group = scene_group;
  ImTextureID current = scene_tex;
  int current_w = plan.scene_width;
  int current_h = plan.scene_height;
  std::vector<uint8_t> uniform_bytes;

  size_t i = 0;
  ImTextureID before_slot = current; // the last slot's input, for its region
  while (i < plan.passes.size()) {
    const post::planned_pass& first = plan.passes[i];
    if (first.region != post::effect_region::All) {
      // The slot's output inside the region, its input elsewhere (spec/52).
      builtin_uniforms u{};
      u.u0[0] = static_cast<float>(first.region);
      gpu_pipeline_id pipeline =
          try_create_pipeline(gpu, builtin_desc(builtin_pass::region, first.format, texture_filter::Linear), "post-processing region pass");
      if (pipeline) {
        // Without a sight buffer everything counts as seen and explored.
        current_group = run_pass(target_id(state, target_role::pass, i), first.width, first.height, first.format,
            pipeline, {before_slot, current, in.sight ? in.sight : white}, &u, sizeof(u));
        current = gpu.gpu_target_texture(current_group, 0);
      }
      ++i;
      continue;
    }
    before_slot = current;
    if (!first.definition) {
      // The built-in resolve (DESIGN 3.4).
      builtin_uniforms u{};
      u.u0[0] = in.exposure;
      u.u0[1] = static_cast<float>(in.tone);
      std::copy(in.tint.begin(), in.tint.end(), u.u1);
      gpu_pipeline_id pipeline =
          try_create_pipeline(gpu, builtin_desc(builtin_pass::resolve, first.format, texture_filter::Nearest), "post-processing resolve pass");
      current_group = run_pass(target_id(state, target_role::resolve, 0), first.width, first.height, first.format,
          pipeline, {current}, &u, sizeof(u));
      current = gpu.gpu_target_texture(current_group, 0);
      current_w = first.width;
      current_h = first.height;
      ++i;
      continue;
    }

    // One slot: its passes are consecutive, ending at last_in_slot.
    size_t end = i;
    while (end < plan.passes.size() && !plan.passes[end].last_in_slot)
      ++end;
    const post::effect_definition& def = *first.definition;
    perf::attributed_scope perf_scope(
        perf::system_id::post, perf::attribution_kind::post_effect, def.display_name);
    std::vector<gpu_pipeline_id> pipelines;
    bool ok = true;
    for (size_t p = i; p <= end && ok; ++p) {
      const post::planned_pass& planned = plan.passes[p];
      gpu_pipeline_id pipeline = try_create_pipeline(gpu,
          effect_pass_desc(def, def.passes[static_cast<size_t>(planned.pass_index)], planned),
          "post effect \"" + def.display_name + "\" is passed through, its pass \"" +
              def.passes[static_cast<size_t>(planned.pass_index)].name + "\" failed to build",
          &result.error);
      ok = pipeline != nullptr;
      pipelines.push_back(pipeline);
    }
    if (!ok) { // pass-through (DESIGN goal 5)
      ++result.effects_failed;
      i = end + 1;
      continue;
    }

    ++result.effects_run;
    feedback_state* fb = def.feedback ? &state.feedback[first.chain_slot] : nullptr;
    const ImTextureID slot_input = current;
    const int input_w = current_w;
    const int input_h = current_h;
    std::vector<gpu_target_group> pass_groups;
    for (size_t p = i; p <= end; ++p) {
      const post::planned_pass& planned = plan.passes[p];
      std::vector<ImTextureID> textures;
      textures.reserve(planned.inputs.size());
      for (const post::input_binding& b : planned.inputs) {
        ImTextureID tex{};
        switch (b.kind) {
          case post::input_kind::source:
            tex = slot_input;
            break;
          case post::input_kind::scene:
            tex = scene_tex;
            break;
          case post::input_kind::albedo:
            tex = in.albedo ? in.albedo : black;
            break;
          case post::input_kind::normal:
            tex = in.normal ? in.normal : flat_normal;
            break;
          case post::input_kind::light:
            tex = in.light ? in.light : white;
            break;
          case post::input_kind::motion:
          case post::input_kind::depth:
            tex = in.aux_motion ? in.aux_motion : black;
            break;
          case post::input_kind::mask:
            tex = in.aux_mask ? in.aux_mask : black;
            break;
          case post::input_kind::sight:
            tex = in.sight ? in.sight : white;
            break;
          case post::input_kind::history:
            tex = history_texture(b.index);
            break;
          case post::input_kind::feedback:
            tex = fb && fb->valid && fb->groups[1 - fb->current] ? gpu.gpu_target_texture(fb->groups[1 - fb->current], 0)
                                                               : slot_input;
            break;
          case post::input_kind::pass: {
            const size_t index = static_cast<size_t>(b.index);
            tex = index < pass_groups.size() ? gpu.gpu_target_texture(pass_groups[index], 0) : slot_input;
            break;
          }
          case post::input_kind::texture:
            tex = b.texture_path.empty() ? white : resolve_texture(b.texture_path);
            if (!tex)
              tex = white;
            break;
        }
        textures.push_back(tex);
      }

      set_size(frame.output_size, planned.width, planned.height);
      set_size(frame.source_size, input_w, input_h);
      frame.misc[0] = planned.weight;
      uniform_bytes.assign(reinterpret_cast<const uint8_t*>(&frame),
          reinterpret_cast<const uint8_t*>(&frame) + sizeof(frame));
      uniform_bytes.insert(uniform_bytes.end(), planned.param_bytes.begin(), planned.param_bytes.end());

      uint64_t id = target_id(state, target_role::pass, p);
      if (planned.last_in_slot && fb)
        id = target_id(state, target_role::feedback, static_cast<uint64_t>(planned.chain_slot) * 2 +
                static_cast<uint64_t>(fb->current));
      gpu_target_group group = run_pass(id, planned.width, planned.height, planned.format, pipelines[p - i], textures,
          uniform_bytes.data(), uniform_bytes.size());
      pass_groups.push_back(group);
      if (planned.last_in_slot) {
        if (fb)
          fb->groups[fb->current] = group;
        current_group = group;
        current = gpu.gpu_target_texture(group, 0);
        current_w = planned.width;
        current_h = planned.height;
      }
    }
    i = end + 1;
  }

  // Feedback targets flip for next frame.
  for (auto& [slot, fb] : state.feedback) {
    if (fb.groups[fb.current]) {
      fb.valid = true;
      fb.current = 1 - fb.current;
    }
  }

  // ── History: copy the chain output into the ring ───────────────────────────
  if (depth > 0) {
    builtin_uniforms u{};
    gpu_pipeline_id pipeline =
        try_create_pipeline(gpu, builtin_desc(builtin_pass::present, gpu_target_format::RGBA8, texture_filter::Nearest),
            "post-processing history copy pass");
    state.history[static_cast<size_t>(state.head)] =
        run_pass(target_id(state, target_role::history, static_cast<uint64_t>(state.head)), current_w, current_h,
            gpu_target_format::RGBA8, pipeline, {current, current}, &u, sizeof(u));
    state.head = (state.head + 1) % depth;
    state.frames_written = std::min(state.frames_written + 1, depth);
  }

  // ── Present: upscale and/or lay the overlay layers over it (DESIGN 3.7, 3.9)
  const bool resize = current_w != in.viewport_width || current_h != in.viewport_height;
  if (in.overlay_lit || resize) {
    builtin_uniforms u{};
    u.u0[0] = in.overlay_lit ? 1.0f : 0.0f;
    gpu_pipeline_id pipeline = try_create_pipeline(gpu,
        builtin_desc(builtin_pass::present, gpu_target_format::RGBA8,
            in.upscale_nearest ? texture_filter::Nearest : texture_filter::Linear),
        "post-processing present pass");
    const int w = std::max(1, in.viewport_width);
    const int h = std::max(1, in.viewport_height);
    current_group = run_pass(target_id(state, target_role::present, 0), w, h, gpu_target_format::RGBA8, pipeline,
        {current, in.overlay_lit ? in.overlay_lit : current}, &u, sizeof(u));
    current = gpu.gpu_target_texture(current_group, 0);
    current_w = w;
    current_h = h;
  }

  result.group = current_group;
  result.texture = current;
  result.width = current_w;
  result.height = current_h;
  return result;
}

void release_idle_post_states(deferred_capable_renderer& gpu, uint64_t frame_index, uint64_t max_idle_frames) {
  auto& map = states();
  for (auto it = map.begin(); it != map.end();) {
    if (it->second.gpu == &gpu && it->second.last_frame + max_idle_frames < frame_index) {
      release_state(gpu, it->second);
      it = map.erase(it);
    } else {
      ++it;
    }
  }
}

size_t post_state_count() {
  return states().size();
}

namespace {

std::vector<renderer_forget_hook>& forget_hooks() {
  static std::vector<renderer_forget_hook> hooks;
  return hooks;
}

} // namespace

void add_renderer_forget_hook(renderer_forget_hook hook) {
  auto& hooks = forget_hooks();
  if (std::find(hooks.begin(), hooks.end(), hook) == hooks.end())
    hooks.push_back(hook);
}

void forget_post_states(const deferred_capable_renderer* gpu) {
  for (renderer_forget_hook hook : forget_hooks())
    hook(gpu);
  auto& map = states();
  for (auto it = map.begin(); it != map.end();) {
    if (it->second.gpu == gpu)
      it = map.erase(it);
    else
      ++it;
  }
}

} // namespace bdg::genie
