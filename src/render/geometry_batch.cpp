// MIT License © 2026 Binary Dice Games
/**
 * @file geometry_batch.cpp
 * @brief Implementation of geometry_batch.hpp.
 */
#include "src/render/geometry_batch.hpp"
#include "src/perf/perf_monitor.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <iterator>

#ifdef WISH_IMGUI_ENABLED

#if defined(GENIE_SDL3_GPU_ENABLED) || defined(GENIE_SDL3_GL_ENABLED)

namespace bdg::genie::viewport {

static_assert(sizeof(geometry_vertex) == 14 * sizeof(float), "mirrors the vertex layout in the geometry shaders");
static_assert(sizeof(packed_vertex) == 28, "mirrors the vertex layout in the geometry shaders");
static_assert(sizeof(aux_vertex) == 16, "mirrors the aux stream layout");
static_assert(sizeof(geometry_uniforms) == kTextStyles * 2 * 16, "std140: two vec4 arrays");

namespace {

// packed_vertex::data1 (geometry.vert.glsl decodes the same bits).
constexpr uint32_t kTextBit = 1u << 3, kFlatNormalBit = 1u << 4, kNegXBit = 1u << 5, kNegYBit = 1u << 6;
constexpr uint32_t kTurnShift = 7, kStyleShift = 9, kScaleShift = 15, kOffsetShift = 17;
/// Height steps per unit and the lowest height stored.
constexpr float kHeightSteps = 16.0f, kHeightOrigin = -1024.0f;
/// uv steps per unit: a power of two, so the texel boundaries of a
/// power-of-two page are stored exactly.
constexpr float kUvSteps = 32768.0f;
constexpr float kRight = 253.0f / 255.0f, kLeft = 252.0f / 255.0f;

uint32_t unorm(float value, float steps) {
  return static_cast<uint32_t>(std::clamp(value, 0.0f, 1.0f) * steps + 0.5f);
}

uint8_t unorm8(float value) {
  return static_cast<uint8_t>(unorm(value, 255.0f));
}

/// @brief Records the aux vertices of the quad @p verts
///        (spec/34_post_processing/DESIGN.md section 3.5).
void append_aux_quad(const aux_recorder& aux, const geometry_vertex (&verts)[4], std::vector<aux_vertex>& out) {
  const vec2 size = aux.lv.size;
  for (const geometry_vertex& v : verts) {
    float vx = 0.0f;
    float vy = 0.0f;
    if (aux.track_motion && aux.has_prev) {
      // Clip -> this layer's world, back through last frame's transform and
      // camera, -> last frame's clip.
      const vec2 world = aux.lv.to_world(
          {(v.x * 0.5f + 0.5f) * size.x + aux.lv.origin.x, (v.y * 0.5f + 0.5f) * size.y + aux.lv.origin.y});
      const vec2 prev_world = aux.object_moved ? aux.now_to_prev.apply(world) : world;
      const vec2 prev_clip = aux.lv_prev.to_clip(prev_world);
      vx = (v.x - prev_clip.x) * 0.5f * size.x;
      vy = (v.y - prev_clip.y) * 0.5f * size.y;
    }
    out.push_back({vx, vy, aux.depth, unorm8(aux.mask.r), unorm8(aux.mask.g), unorm8(aux.mask.b), 0});
  }
}

/// @brief The part of the view (clip space, area 4) a quad covers.
double view_coverage(const geometry_vertex (&v)[4]) {
  double area = 0.0;
  float min_x = v[0].x, max_x = v[0].x, min_y = v[0].y, max_y = v[0].y;
  for (int i = 0; i < 4; ++i) {
    const geometry_vertex& a = v[i];
    const geometry_vertex& b = v[(i + 1) % 4];
    area += static_cast<double>(a.x) * b.y - static_cast<double>(b.x) * a.y;
    min_x = std::min(min_x, a.x);
    max_x = std::max(max_x, a.x);
    min_y = std::min(min_y, a.y);
    max_y = std::max(max_y, a.y);
  }
  const double w = max_x - min_x, h = max_y - min_y;
  if (w <= 0.0 || h <= 0.0)
    return 0.0;
  // Only the visible share of the quad's bounding box counts.
  const double in_w = std::max(0.0f, std::min(max_x, 1.0f) - std::max(min_x, -1.0f));
  const double in_h = std::max(0.0f, std::min(max_y, 1.0f) - std::max(min_y, -1.0f));
  return std::abs(area) * 0.5 / 4.0 * (in_w * in_h) / (w * h);
}

bool contains(std::span<const ImTextureID> textures, ImTextureID texture) {
  return std::ranges::find(textures, texture) != textures.end();
}

bool same_rect(const rect& a, const rect& b) {
  return a.min.x == b.min.x && a.min.y == b.min.y && a.max.x == b.max.x && a.max.y == b.max.y;
}

} // namespace

std::optional<int> facing_code(vec3 normal) {
  const float across = std::hypot(normal.x, normal.y);
  if (across < 0.3f)
    return std::nullopt;
  constexpr float kTurn = 6.28318530717958648f;
  const int step = static_cast<int>(std::lround(std::atan2(normal.x, normal.y) / kTurn * 64.0f)) & 63;
  return across > 0.75f ? step : step + 64;
}

packed_vertex pack_vertex(const geometry_vertex& v, const vertex_material& material) {
  packed_vertex out;
  out.x = v.x;
  out.y = v.y;
  out.w = v.w;
  out.u = static_cast<uint16_t>(unorm(v.u, kUvSteps));
  out.v = static_cast<uint16_t>(unorm(v.v, kUvSteps));
  // A tint above 1 (a flash) is stored halved until it fits.
  const float largest = std::max({v.r, v.g, v.b, v.a});
  const uint32_t scale = largest <= 1.0f ? 0 : largest <= 2.0f ? 1 : largest <= 4.0f ? 2 : 3;
  const float inverse = 1.0f / static_cast<float>(1u << scale);
  out.r = unorm8(v.r * inverse);
  out.g = unorm8(v.g * inverse);
  out.b = unorm8(v.b * inverse);
  out.a = unorm8(v.a * inverse);

  const float steps = std::clamp((v.height - kHeightOrigin) * kHeightSteps, 0.0f, 65535.0f);
  out.data0 = static_cast<uint32_t>(steps + 0.5f) | uint32_t{unorm8(v.emissive)} << 16 |
      (material.albedo_slot & 15u) << 24 | (material.normal_slot & 15u) << 28;

  // `upright` is 0, 1, an isometric wall's code, 2 + (128 + dx / 2) / 255, or
  // `kFacingBase` + a facing_code() of a block's face.
  uint32_t kind = v.upright == 0.0f ? 0u : 1u, offset = 0;
  if (v.upright >= kFacingBase - 0.5f) {
    kind = 5;
    offset = static_cast<uint32_t>(v.upright - kFacingBase + 0.5f) & 127u;
  } else if (v.upright >= 1.5f) {
    kind = 2;
    offset = static_cast<uint32_t>(std::clamp((v.upright - 2.0f) * 255.0f * 128.0f, 0.0f, 32767.0f) + 0.5f);
  } else if (std::abs(v.upright - kRight) < 0.001f) {
    kind = 3;
  } else if (std::abs(v.upright - kLeft) < 0.001f) {
    kind = 4;
  }
  const uint32_t sampling =
      static_cast<uint32_t>(material.sampling.filter) | std::min<uint32_t>(material.sampling.mip_levels, 7u) << 2;
  const uint32_t turn = static_cast<uint32_t>(std::clamp(std::abs(v.normal_x) - 1.0f, 0.0f, 3.0f) + 0.5f);
  out.data1 = kind | (material.text ? kTextBit : 0u) | (material.flat_normal ? kFlatNormalBit : 0u) |
      (v.normal_x < 0.0f ? kNegXBit : 0u) | (v.normal_y < 0.0f ? kNegYBit : 0u) | turn << kTurnShift |
      (material.text ? material.style & 63u : sampling) << kStyleShift | scale << kScaleShift | offset << kOffsetShift;
  return out;
}

geometry_vertex unpack_vertex(const packed_vertex& v, vertex_material* material) {
  geometry_vertex out{};
  out.x = v.x;
  out.y = v.y;
  out.w = v.w;
  out.u = static_cast<float>(v.u) / kUvSteps;
  out.v = static_cast<float>(v.v) / kUvSteps;
  const float scale = static_cast<float>(1u << (v.data1 >> kScaleShift & 3u));
  out.r = static_cast<float>(v.r) / 255.0f * scale;
  out.g = static_cast<float>(v.g) / 255.0f * scale;
  out.b = static_cast<float>(v.b) / 255.0f * scale;
  out.a = static_cast<float>(v.a) / 255.0f * scale;
  out.height = static_cast<float>(v.data0 & 65535u) / kHeightSteps + kHeightOrigin;
  out.emissive = static_cast<float>(v.data0 >> 16 & 255u) / 255.0f;
  const uint32_t kind = v.data1 & 7u;
  out.upright = kind == 0 ? 0.0f
      : kind == 1        ? 1.0f
      : kind == 2        ? 2.0f + static_cast<float>(v.data1 >> kOffsetShift) / (128.0f * 255.0f)
      : kind == 3        ? kRight
      : kind == 5        ? kFacingBase + static_cast<float>(v.data1 >> kOffsetShift & 127u)
                         : kLeft;
  const float magnitude = 1.0f + static_cast<float>(v.data1 >> kTurnShift & 3u);
  out.normal_x = v.data1 & kNegXBit ? -magnitude : magnitude;
  out.normal_y = v.data1 & kNegYBit ? -magnitude : magnitude;
  if (material) {
    material->albedo_slot = v.data0 >> 24 & 15u;
    material->normal_slot = v.data0 >> 28 & 15u;
    material->flat_normal = (v.data1 & kFlatNormalBit) != 0;
    material->text = (v.data1 & kTextBit) != 0;
    const uint32_t bits = v.data1 >> kStyleShift & 63u;
    material->style = material->text ? bits : 0;
    material->sampling = {};
    if (!material->text)
      material->sampling = {static_cast<texture_filter>(bits & 3u), static_cast<uint8_t>(bits >> 2)};
  }
  return out;
}

void geometry_list::clear() {
  vertices.clear();
  aux.clear();
  runs.clear();
  textures.clear();
  samplers.clear();
  uniforms.clear();
  styles.clear();
  scissors.clear();
}

bool geometry_list::unlit() const {
  if (runs.empty())
    return false;
  for (const geometry_run& run : runs) {
    if (!run.builtin)
      return false;
    for (size_t i = size_t{run.first_quad} * 4; i < (size_t{run.first_quad} + run.quad_count) * 4; ++i)
      if ((vertices[i].data0 >> 16 & 255u) != 255u)
        return false;
  }
  return true;
}

void frame_builder::begin(
    gpu_pipeline_id geometry, ImTextureID white, int texture_slots, const deferred_capable_renderer* textures,
    gpu_pipeline_id filter_pipeline) {
  white_ = white;
  main.clear();
  overlay.clear();
  main.fill = white;
  overlay.fill = white;
  main.filter_pipeline = filter_pipeline;
  overlay.filter_pipeline = filter_pipeline;
  current_ = &main;
  geometry_pipeline_ = geometry;
  texture_slots_ = std::min(texture_slots, kTextureSlots);
  clip_.reset();
  fade_ = 1.0f;
  filter_.reset();
  textures_ = textures;
  sampled_ = {};
  sampling_ = {};
  record_aux_ = false;
  aux = {};
  stats = nullptr;
  cut.reset();
  volumes = nullptr;
  edges = {};
  form_shading = false;
  solid_map = nullptr;
}

texture_sampling frame_builder::sampling_for(ImTextureID albedo, bool text) {
  if (textures_ && albedo != sampled_) {
    sampled_ = albedo;
    sampling_ = textures_->sampling_of(albedo);
  }
  texture_sampling out = sampling_;
  if (filter_ && !text)
    out.filter = *filter_;
  return out;
}

/// @brief The run @p material's next quad joins (the last one, or a new one),
///        with the material's textures and style in it; @p slots receives
///        where they are.
geometry_run& frame_builder::run_for(const quad_material& material, vertex_material& slots) {
  geometry_list& list = *current_;
  const sprite_program* program = material.program;
  const gpu_pipeline_id pipeline = program ? program->pipeline : geometry_pipeline_;
  slots = {};
  slots.text = !program && material.text;
  slots.flat_normal = !program && (slots.text || !material.normal);
  const texture_sampling sampling = sampling_for(material.albedo, slots.text);
  if (!slots.text)
    slots.sampling = sampling;
  const ImTextureID normal = slots.flat_normal ? ImTextureID{} : material.normal;

  bool same_shader = false, same_textures = false, joins = false;
  if (!list.runs.empty()) {
    const geometry_run& last = list.runs.back();
    same_shader = last.pipeline == pipeline && last.builtin == !program;
    const std::span<const ImTextureID> table = list.textures_of(last);
    if (!same_shader) {
      // Nothing else can match.
    } else if (program) {
      same_textures = std::ranges::equal(table, program->textures);
    } else if (texture_slots_ > 1) {
      int added = contains(table, material.albedo) ? 0 : 1;
      if (normal && normal != material.albedo && !contains(table, normal))
        ++added;
      same_textures = static_cast<int>(table.size()) + added <= texture_slots_;
    } else {
      const ImTextureID pair[2] = {material.albedo, normal};
      same_textures = std::ranges::equal(table, std::span(pair, normal ? 2u : 1u));
    }
    bool same_params = true;
    if (program)
      same_params = last.filter == slots.sampling.filter &&
          std::ranges::equal(list.uniforms_of(last), program->uniforms);
    else if (slots.text && last.style_count >= static_cast<uint32_t>(kTextStyles))
      same_params = std::ranges::find(list.styles_of(last), *material.text) != list.styles_of(last).end();
    const bool same_scissor =
        last.scissor < 0 ? !clip_ : clip_ && same_rect(list.scissors[static_cast<size_t>(last.scissor)], *clip_);
    joins = same_shader && same_textures && same_params && same_scissor;
    // Why this quad cannot join the run before it.
    if (stats && !joins) {
      perf::count(!same_shader        ? perf::counter_id::breaks_shader
              : !same_textures        ? perf::counter_id::breaks_texture
                                      : perf::counter_id::breaks_params,
          1);
    }
  }

  if (!joins) {
    geometry_run run;
    run.pipeline = pipeline;
    run.builtin = !program;
    run.first_quad = static_cast<uint32_t>(list.vertices.size() / 4);
    run.first_texture = static_cast<uint32_t>(list.textures.size());
    run.first_uniform = static_cast<uint32_t>(list.uniforms.size());
    run.first_style = static_cast<uint32_t>(list.styles.size());
    if (program) {
      run.filter = slots.sampling.filter;
      list.textures.insert(list.textures.end(), program->textures.begin(), program->textures.end());
      // Of its albedo and normal. It may read them without the helpers, so
      // mipmaps are always on.
      list.samplers.resize(list.textures.size(),
          sampling.filter == texture_filter::Nearest
              ? gpu_sampler_state{texture_filter::Nearest}
              : gpu_sampler_state{texture_filter::Linear, texture_wrap::Clamp, /*mipmaps=*/true});
      run.texture_count = static_cast<uint32_t>(program->textures.size());
      list.uniforms.insert(list.uniforms.end(), program->uniforms.begin(), program->uniforms.end());
      run.uniform_size = static_cast<uint32_t>(program->uniforms.size());
    }
    if (clip_) {
      if (list.scissors.empty() || !same_rect(list.scissors.back(), *clip_))
        list.scissors.push_back(*clip_);
      run.scissor = static_cast<int32_t>(list.scissors.size()) - 1;
    }
    list.runs.push_back(run);
  }

  geometry_run& run = list.runs.back();
  if (!program) {
    const bool nearest = sampling.filter == texture_filter::Nearest;
    const bool mipmaps = !slots.text && !nearest && sampling.mip_levels > 0;
    const gpu_sampler_state sampler{
        nearest ? texture_filter::Nearest : texture_filter::Linear, texture_wrap::Clamp, mipmaps};
    run.filters = run.filters || mipmaps || (!slots.text && sampling.filter == texture_filter::PixelArt);
    // Only the last run grows, so its table stays at the end of the list.
    auto slot_of = [&](ImTextureID texture) {
      const std::span<const ImTextureID> table = list.textures_of(run);
      const auto found = std::ranges::find(table, texture);
      if (found != table.end()) {
        const auto slot = static_cast<uint32_t>(found - table.begin());
        gpu_sampler_state& shared = list.samplers[run.first_texture + slot];
        if (shared.filter != sampler.filter) {
          shared.filter = texture_filter::Linear;
          run.filters = true; // which reads a texel's centre for nearest quads
        }
        shared.mipmaps = shared.mipmaps || mipmaps;
        return slot;
      }
      list.textures.push_back(texture);
      list.samplers.push_back(sampler);
      return run.texture_count++;
    };
    slots.albedo_slot = slot_of(material.albedo);
    slots.normal_slot = normal ? slot_of(normal) : 0;
    if (slots.text) {
      const std::span<const text_style> styles = list.styles_of(run);
      const auto found = std::ranges::find(styles, *material.text);
      if (found != styles.end()) {
        slots.style = static_cast<uint32_t>(found - styles.begin());
      } else {
        slots.style = run.style_count++;
        list.styles.push_back(*material.text);
      }
    }
  }
  return run;
}

void frame_builder::append_quad(const quad_material& material, const geometry_vertex (&source)[4]) {
  geometry_vertex verts[4] = {source[0], source[1], source[2], source[3]};
  if (fade_ < 1.0f) {
    for (geometry_vertex& vert : verts)
      vert.a *= fade_;
  }
  std::copy(std::begin(verts), std::end(verts), std::begin(last_));

  geometry_list& list = *current_;
  vertex_material slots;
  geometry_run& run = run_for(material, slots);
  if (stats) {
    ++stats->quads;
    stats->overdraw += view_coverage(verts);
    if (material.program) {
      for (ImTextureID texture : material.program->textures)
        stats->textures.insert((uint64_t)texture);
    } else {
      stats->textures.insert((uint64_t)material.albedo);
      if (!slots.flat_normal)
        stats->textures.insert((uint64_t)material.normal);
    }
  }
  ++run.quad_count;
  for (const geometry_vertex& vert : verts)
    list.vertices.push_back(pack_vertex(vert, slots));
  if (recording_aux())
    append_aux_quad(aux, verts, list.aux);
}

namespace {

/// @brief Sets the scissor of @p run when it differs from @p current.
void apply_scissor(deferred_capable_renderer& gpu, const geometry_list& list, const geometry_run& run,
    std::optional<rect>& current) {
  const std::optional<rect> scissor = list.scissor_of(run);
  if (scissor.has_value() != current.has_value() || (scissor && !same_rect(*scissor, *current))) {
    gpu.set_gpu_scissor(scissor);
    current = scissor;
  }
}

/// @brief Every sampler of a 16-slot pipeline: @p bound, then @p fill.
std::array<ImTextureID, kTextureSlots> all_slots(std::span<const ImTextureID> bound, ImTextureID fill) {
  std::array<ImTextureID, kTextureSlots> out;
  out.fill(fill);
  std::copy_n(bound.begin(), std::min(bound.size(), out.size()), out.begin());
  return out;
}

} // namespace

geometry_buffer draw_geometry(deferred_capable_renderer& gpu, const geometry_list& list) {
  if (list.runs.empty())
    return {};
  const geometry_buffer vertices = gpu.upload_geometry(std::as_bytes(std::span(list.vertices)));
  if (!vertices)
    return {};
  std::optional<rect> scissor;
  geometry_uniforms uniforms{};
  for (const geometry_run& run : list.runs) {
    apply_scissor(gpu, list, run, scissor);
    quad_batch batch;
    batch.pipeline = run.pipeline;
    batch.vertices = vertices;
    batch.first_quad = run.first_quad;
    batch.quad_count = run.quad_count;
    std::array<ImTextureID, kTextureSlots> slots;
    std::array<gpu_sampler_state, kTextureSlots> samplers;
    if (run.builtin) {
      slots = all_slots(list.textures_of(run), list.fill);
      batch.textures = slots;
      samplers.fill({texture_filter::Nearest});
      std::ranges::copy(list.samplers_of(run), samplers.begin());
      batch.samplers = samplers;
      if (run.filters && list.filter_pipeline)
        batch.pipeline = list.filter_pipeline;
      size_t at = 0;
      for (const text_style& style : list.styles_of(run)) {
        std::copy_n(style.outline_color, 4, uniforms.outline_color[at]);
        uniforms.text_params[at][0] = style.sdf;
        uniforms.text_params[at][1] = style.outline_width;
        ++at;
      }
      batch.uniforms = {reinterpret_cast<const uint8_t*>(&uniforms), sizeof(uniforms)};
    } else {
      batch.textures = list.textures_of(run);
      batch.samplers = list.samplers_of(run).first(std::min<size_t>(run.texture_count, 2));
      batch.uniforms = list.uniforms_of(run);
    }
    gpu.draw_quads(batch);
  }
  if (scissor)
    gpu.set_gpu_scissor(std::nullopt);
  return vertices;
}

size_t draw_aux_geometry(deferred_capable_renderer& gpu, gpu_pipeline_id pipeline, const geometry_list& list,
    geometry_buffer vertices) {
  if (!vertices || list.aux.size() != list.vertices.size())
    return 0;
  const geometry_buffer stream = gpu.upload_geometry(std::as_bytes(std::span(list.aux)));
  if (!stream)
    return 0;
  std::optional<rect> scissor;
  for (const geometry_run& run : list.runs) {
    apply_scissor(gpu, list, run, scissor);
    const std::array<ImTextureID, kTextureSlots> slots = all_slots(list.textures_of(run), list.fill);
    gpu.draw_quads({pipeline, vertices, stream, run.first_quad, run.quad_count, slots, {}});
  }
  if (scissor)
    gpu.set_gpu_scissor(std::nullopt);
  return list.runs.size();
}

} // namespace bdg::genie::viewport

#endif // GENIE_SDL3_GPU_ENABLED || GENIE_SDL3_GL_ENABLED

#endif // WISH_IMGUI_ENABLED
