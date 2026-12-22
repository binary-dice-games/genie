// MIT License © 2026 Binary Dice Games
/**
 * @file gl_gbuffer_shaders.hpp
 * @brief Desktop OpenGL 3.3 core GLSL source for the deferred rendering
 *        geometry/lighting pass shaders (spec/07_rendering/DESIGN.md's
 *        "`sdl3_gl_renderer`" section) -- the `sdl3_gl_renderer` counterpart to
 *        `sdl3_gpu_renderer`'s SPIR-V shaders (`src/imgui/shaders/*.glsl`).
 *
 * Hand-ported, not compiled from those -- `sdl3_gl_renderer`
 * compiles this text directly at runtime via `glCompileShader()`/
 * `glLinkProgram()` (no `glslc`/SPIR-V step); `to_gles300()` below derives
 * the GLES 3.0 profile from the same text. Populated into `gpu_shader_desc::
 * glsl_desktop_source` by `geometry_pipeline_desc()`/`lighting_pipeline_desc()`
 * in genie_ui_renderer.cpp, read only by
 * `sdl3_gl_renderer::create_gpu_pipeline()`.
 *
 * Math and vertex/varying layout mirror `src/imgui/shaders/*.glsl` field-for-
 * field; kept in sync by hand with those files -- no automated cross-check
 * exists between the two, per the
 * note in spec/07_rendering/DESIGN.md's "Shaders" section on
 * `gpu_light_uniform`/`gpu_lighting_uniforms`.
 *
 * One deliberate deviation from `src/imgui/shaders/lighting.frag.glsl`: this
 * shader declares its `LightingUniforms` block's `range`/`light_type` pair as
 * separate `float`/`int` scalars (not a single `vec4` with `.y` reinterpreted
 * as a float, as that file's comment describes) -- `gpu_light_uniform::
 * light_type` (genie_ui_renderer.cpp) is written as a raw `int32_t`, so
 * reading it back as a `vec4` component would reinterpret its bit pattern as
 * a (near-zero, subnormal) float instead of the intended 0/1 value. Declaring
 * it as `int` reads the same raw bytes correctly, with identical std140
 * offsets/size (still one 16-byte group: float + int + vec2 padding).
 */
#pragma once

#include <string>
#include <string_view>

namespace bdg::genie::gl_gbuffer_shaders {

// ── geometry pass (geometry.vert.glsl+geometry.frag.glsl) ────────────────────
// See spec/07_rendering/DESIGN.md's "Geometry pass" section.

// Vertex layout matches genie_ui_renderer.cpp's geometry_vertex: location 0 =
// clip-space xy, location 1 = uv + emissive, location 2 = RGBA tint, location 3 = height above
// the sprite base + upright flag, location 4 = normal map sign (-1 mirrored) + clip w.
inline constexpr std::string_view kGeometryVertSrc = R"GLSL(#version 330 core
layout(location = 0) in vec2 in_position;
layout(location = 1) in vec3 in_uv_emissive;
layout(location = 2) in vec4 in_color;
layout(location = 3) in vec2 in_facing;
layout(location = 4) in vec3 in_normal_sign_w;
out vec2 v_uv;
out float v_emissive;
out vec4 v_color;
out vec2 v_facing;
out vec2 v_normal_sign;
flat out float v_normal_turn;
void main() {
  v_uv = in_uv_emissive.xy;
  v_emissive = in_uv_emissive.z;
  v_color = in_color;
  v_normal_sign = sign(in_normal_sign_w.xy);
  v_normal_turn = abs(in_normal_sign_w.x) - 1.0;
  v_facing = vec2((in_facing.x + 64.0) / 512.0, in_facing.y);
  gl_Position = vec4(in_position * in_normal_sign_w.z, 0.0, in_normal_sign_w.z);
}
)GLSL";

// Writes the same three blended G-buffer color targets as geometry.frag.glsl:
// albedo = (rgb, coverage), normal = (x, y, emissive, coverage). No depth
// output: draw order decides overlap
// (spec/28_unified_deferred_rendering/DESIGN.md sections 3.2-3.3).
inline constexpr std::string_view kGeometryFragSrc = R"GLSL(#version 330 core
in vec2 v_uv;
in float v_emissive;
in vec4 v_color;
in vec2 v_facing;
in vec2 v_normal_sign;
flat in float v_normal_turn;
uniform sampler2D uAlbedo;
uniform sampler2D uNormal;
layout(location = 0) out vec4 out_albedo;
layout(location = 1) out vec4 out_normal;
layout(location = 2) out vec4 out_facing;
void main() {
  vec4 albedo = v_color * texture(uAlbedo, v_uv);
  if (albedo.a < 0.001)
    discard;
  // uNormal is always bound -- render_viewport_deferred() substitutes a
  // shared flat-normal placeholder when an image has no normal page.
  vec2 normal_xy = texture(uNormal, v_uv).xy - 0.5;
  int normal_turn = int(v_normal_turn + 0.5); // bit 0: swap, bit 1: eighth of a turn
  if (normal_turn == 1 || normal_turn == 3)
    normal_xy = normal_xy.yx;
  normal_xy *= v_normal_sign;
  if (normal_turn >= 2)
    normal_xy = vec2(normal_xy.x - normal_xy.y, normal_xy.x + normal_xy.y) * 0.70710678;
  normal_xy += 0.5;
  out_albedo = albedo;
  out_normal = vec4(normal_xy, v_emissive, albedo.a);
  // Height split over R (coarse) and B (remainder): see geometry.frag.glsl.
  float height_scaled = clamp(v_facing.x, 0.0, 1.0) * 255.0;
  float height_coarse = floor(height_scaled);
  // v_facing.y above 1.5: a card judged at its own occluder, carrying the
  // column offset (+2) where the fine height goes (see the lighting shader).
  out_facing = v_facing.y > 1.5
      ? vec4(floor(height_scaled + 0.5) / 255.0, 254.0 / 255.0, v_facing.y - 2.0, albedo.a)
      : vec4(height_coarse / 255.0, v_facing.y, height_scaled - height_coarse, albedo.a);
}
)GLSL";

// ── lighting pass (lighting.vert.glsl+lighting.frag.glsl) ────────────────────
// See spec/07_rendering/DESIGN.md's "Lighting pass" section.

// Vertex layout matches genie_ui_renderer.cpp's fullscreen_vertex: location 0
// = clip-space xy, location 1 = uv. A hardcoded full-screen quad.
inline constexpr std::string_view kLightingVertSrc = R"GLSL(#version 330 core
layout(location = 0) in vec2 in_position;
layout(location = 1) in vec2 in_uv;
out vec2 v_uv;
void main() {
  v_uv = in_uv;
  gl_Position = vec4(in_position, 0.0, 1.0);
}
)GLSL";

// Samples the geometry pass's two G-buffers and combines them with the
// scene's lights, mirroring lighting.frag.glsl's math field-for-field. The
// LightingUniforms block's layout matches gpu_lighting_uniforms/
// gpu_light_uniform (genie_ui_renderer.cpp) byte-for-byte -- see this file's
// header comment on the range/light_type deviation from the SPIR-V version.
inline constexpr std::string_view kLightingFragSrc = R"GLSL(#version 330 core
#define MAX_LIGHTS 16
#define LIGHT_TYPE_POINT 0
#define LIGHT_TYPE_DIRECTIONAL 1
#define LIGHT_TYPE_AMBIENT 2

in vec2 v_uv;
layout(location = 0) out vec4 out_color;
layout(location = 1) out vec4 out_light;
// The `sight` buffer (spec/52_visibility/DESIGN.md 3.6): visible, explored,
// recency, illuminated. Discarded unless the pass binds a third target.
layout(location = 2) out vec4 out_sight;

uniform sampler2D uAlbedo;
uniform sampler2D uNormal;
uniform sampler2D uShadow; // shadow mask, one channel per shadow light (spec/33)
uniform sampler2D uFacing; // encoded height above the sprite base, upright (spec/33)
uniform sampler2D uOcclusion; // light occlusion map, one row per occluded light (spec/50)
#define OCC_TEX uOcclusion
// Ground window of the vision map: red explored, green recency.
uniform sampler2D uSight;

// Mirrors gpu_sight_viewer (sight_pass.hpp).
struct sight_viewer {
  vec4 pos;    // floor xy, range, near radius
  vec4 facing; // unit xy, cos(half fov), requires light
  vec4 occ;    // row + 1 (0 = none), softness, reach, light threshold
};

struct GpuLight {
  vec4 pos;             // xyz = world pos (z = height above the z = 0 plane), w = shadow channel (-1 none)
  vec4 dir;              // xy = direction * cos(elevation), z = sin(elevation), w = shadow strength
  vec4 color_intensity; // rgb = color, a = intensity
  float range;
  int light_type;       // 0 = Point, 1 = Directional, 2 = Ambient
  vec2 cone;            // Point: 1 + cos(half outer angle), 1 + cos(half inner angle); x == 0: no cone
  vec4 occ;             // row + 1 (0 = not occluded), strength, source size, reach
  vec4 occ_a;           // directional: frame origin.xy, travel.xy
  vec4 occ_b;           // directional: s_min, s_max
};

layout(std140) uniform LightingUniforms {
  vec4 camera;         // x, y, zoom, ground perspective strength (0 = none)
  vec4 viewport_size;  // width, height, debug view (1 = normals), occlusion bias
  ivec4 light_count;   // x = count, y = occlusion row length, z = occlusion taps
  vec4 ground;         // x = screen height of a unit of ground depth (spec/61; 1 = none)
  GpuLight lights[MAX_LIGHTS];
  ivec4 sight_info;  // x = write sight, y = viewers, z = has map, w = taps
  vec4 sight_window; // ground origin.xy, size.xy
  sight_viewer viewers[4];
};


// ---- Light occlusion (spec/50_light_occlusion/DESIGN.md 3.4) ----------------
// One row of the occlusion map per occluded light; texel = (enter, exit) of
// the first solid along that ray, 16 bits each, normalised by the light's reach.
vec2 occ_fetch(int row, int col, float reach) {
  vec4 t = floor(texelFetch(OCC_TEX, ivec2(col, row), 0) * 255.0 + 0.5);
  float e = t.r * 256.0 + t.g;
  float x = t.b * 256.0 + t.a;
  return vec2(e >= 65535.0 ? 1.0e9 : e / 65534.0 * reach, x >= 65535.0 ? 1.0e9 : x / 65534.0 * reach);
}

// Lit (1) or occluded (0) at fractional ray index f, blending the two nearest rays.
float occ_tap(int row, float f, float dist, float bias, float reach, int n, bool wrap_rays) {
  float fl = floor(f);
  float w = f - fl;
  int k0;
  int k1;
  if (wrap_rays) {
    float nf = float(n);
    k0 = int(fl - nf * floor(fl / nf));
    k1 = k0 + 1 >= n ? 0 : k0 + 1;
  } else {
    k0 = clamp(int(fl), 0, n - 1);
    k1 = clamp(int(fl) + 1, 0, n - 1);
  }
  float v0 = dist <= occ_fetch(row, k0, reach).y + bias ? 1.0 : 0.0;
  float v1 = dist <= occ_fetch(row, k1, reach).y + bias ? 1.0 : 0.0;
  return mix(v0, v1, w);
}

// a = (row + 1, strength, source size, reach); fa = (origin, travel) and
// fb = (s_min, s_max) for a directional light. Returns 1 lit .. 0 occluded.
float occ_visibility(vec4 a, vec4 fa, vec4 fb, bool directional, vec2 light_pos, vec2 ground, int n, float bias, int taps) {
  int row = int(a.x + 0.5) - 1;
  float reach = max(a.w, 1.0);
  float nf = float(n);
  float f;
  float dist;
  float per_sample;
  if (directional) {
    vec2 perp = vec2(-fa.w, fa.z);
    vec2 q = ground - fa.xy;
    float width = max(fb.y - fb.x, 0.0001);
    f = (dot(q, perp) - fb.x) / width * nf - 0.5;
    if (f < -0.5 || f > nf - 0.5)
      return 1.0;
    dist = dot(q, fa.zw);
    per_sample = width / nf;
  } else {
    vec2 d = ground - light_pos;
    dist = length(d);
    if (dist < 0.0001)
      return 1.0;
    f = atan(d.y, d.x) / 6.28318530718 * nf - 0.5;
    per_sample = max(dist * 6.28318530718 / nf, 0.0001);
  }
  float soft = a.z;
  if (soft <= 0.0 || taps <= 1)
    return occ_tap(row, f, dist, bias, reach, n, !directional);
  // Blocker search: how far behind the occluder is this point?
  float search = directional ? clamp(soft * dist / 100.0 / per_sample, 1.0, 24.0)
                             : clamp(soft / per_sample, 1.0, 24.0);
  float blocker_sum = 0.0;
  float blockers = 0.0;
  for (int i = 0; i < 5; ++i) {
    float fi = f + (float(i) - 2.0) * 0.5 * search;
    float fl = floor(fi + 0.5);
    int k;
    if (directional) {
      k = clamp(int(fl), 0, n - 1);
    } else {
      k = int(fl - nf * floor(fl / nf));
    }
    vec2 ee = occ_fetch(row, k, reach);
    if (dist > ee.y + bias) {
      blocker_sum += ee.x;
      blockers += 1.0;
    }
  }
  if (blockers < 0.5)
    return occ_tap(row, f, dist, bias, reach, n, !directional);
  float blocker = blocker_sum / blockers;
  float pen = directional ? soft * max(dist - blocker, 0.0) / 100.0
                          : soft * max(dist - blocker, 0.0) / max(blocker, 1.0);
  float half_w = clamp(pen / per_sample * 0.5, 0.0, 48.0);
  if (half_w < 0.5)
    return occ_tap(row, f, dist, bias, reach, n, !directional);
  float sum = 0.0;
  for (int i = 0; i < 13; ++i) {
    if (i >= taps)
      break;
    float t = taps > 1 ? float(i) / float(taps - 1) * 2.0 - 1.0 : 0.0;
    sum += occ_tap(row, f + t * half_w, dist, bias, reach, n, !directional);
  }
  return sum / float(taps);
}

// Bilinear sample of the ground window, independent of the sampler state.
vec2 window_sample(vec2 uv) {
  ivec2 size = textureSize(uSight, 0);
  vec2 p = clamp(uv * vec2(size) - 0.5, vec2(0.0), vec2(size - 1));
  ivec2 a = ivec2(floor(p));
  ivec2 b = min(a + 1, size - 1);
  vec2 f = p - vec2(a);
  vec2 top = mix(texelFetch(uSight, a, 0).rg, texelFetch(uSight, ivec2(b.x, a.y), 0).rg, f.x);
  vec2 bottom = mix(texelFetch(uSight, ivec2(a.x, b.y), 0).rg, texelFetch(uSight, b, 0).rg, f.x);
  return mix(top, bottom, f.y);
}

vec4 sight_value(vec2 ground, float illumination) {
  float seen = 0.0;
  for (int i = 0; i < sight_info.y && i < 4; ++i) {
    sight_viewer v = viewers[i];
    vec2 d = ground - v.pos.xy;
    float dist = length(d);
    if (dist > v.pos.z)
      continue;
    if (v.facing.z > -1.0 && dist > max(v.pos.w, 0.0001) && dot(d, v.facing.xy) / dist < v.facing.z - 0.00001)
      continue;
    if (v.facing.w > 0.5 && illumination < v.occ.w)
      continue;
    float s = 1.0;
    if (v.occ.x > 0.5 && light_count.y > 0)
      s = occ_visibility(vec4(v.occ.x, 1.0, v.occ.y, v.occ.z), vec4(0.0), vec4(0.0), false, v.pos.xy, ground,
          light_count.y, viewport_size.w, sight_info.w);
    seen = max(seen, s);
  }
  vec2 memory = sight_info.z != 0 ? window_sample((ground - sight_window.xy) / sight_window.zw) : vec2(seen);
  return vec4(seen, max(memory.x, seen), max(memory.y, seen), clamp(illumination, 0.0, 1.0));
}

void main() {
  out_sight = vec4(0.0);
  // Both targets were blended "over" a cleared (0,0,0,0) target, so their
  // colour channels hold coverage-weighted values: divide by coverage
  // (spec/28_unified_deferred_rendering/DESIGN.md sections 3.2-3.4).
  vec4 albedo_sample = texture(uAlbedo, v_uv);
  vec4 normal_sample = texture(uNormal, v_uv);
  float coverage = albedo_sample.a;
  float inv_coverage = coverage > 0.0001 ? 1.0 / coverage : 0.0;
  vec3 albedo = albedo_sample.rgb * inv_coverage;
  vec2 normal_xy = normal_sample.rg * inv_coverage * 2.0 - 1.0;
  vec3 normal = vec3(normal_xy, sqrt(max(0.0, 1.0 - dot(normal_xy, normal_xy))));
  float emissive = clamp(normal_sample.b * inv_coverage, 0.0, 1.0);
  // viewport_size.z = 1: the editor's "Normal Buffer" debug view.
  if (viewport_size.z > 0.5 && viewport_size.z < 1.5) {
    out_color = vec4(normal * 0.5 + 0.5, coverage);
    out_light = vec4(0.0, 0.0, 0.0, coverage);
    return;
  }
  // viewport_size.z = 2: the "Lighting" debug view (illumination only).
  if (viewport_size.z > 1.5) {
    albedo = vec3(1.0);
    emissive = 0.0;
  }

  // Inverse of render_viewport_deferred()'s world -> screen mapping:
  // screen = (world - camera) * zoom + viewport_size * 0.5.
  vec2 screen_px = v_uv * viewport_size.xy;
  // With ground perspective (camera.w = strength, spec/49_fake_perspective)
  // the mapping is the plane homography; k is its depth slope per world unit.
  vec2 sp = (screen_px - viewport_size.xy * 0.5) / camera.z;
  float persp_k = camera.w * 2.0 / viewport_size.y * camera.z;
  float ground_w = 1.0 / max(1.0 + persp_k * sp.y, 0.02);
  // An isometric view foreshortens the ground's depth (spec/61_isometric_view).
  float squash = max(ground.x, 0.01);
  vec2 world_xy = camera.xy + vec2(sp.x, sp.y / squash) * ground_w;

  vec4 shadow_mask = texture(uShadow, v_uv);
  // viewport_size.z = 3: the "Shadow Buffer" debug view (the mask itself).
  if (viewport_size.z > 2.5 && viewport_size.z < 3.5) {
    out_color = vec4(max(shadow_mask.rgb, vec3(shadow_mask.a)), 1.0);
    out_light = vec4(0.0, 0.0, 0.0, 1.0);
    return;
  }
  // Where the sprite at this pixel stands: an upright card shows the side
  // facing down the screen, so a light farther up than its base is behind it.
  vec4 facing = texture(uFacing, v_uv);
  float inv_facing = facing.a > 0.0001 ? 1.0 / facing.a : 0.0;
  float upright = clamp(facing.g * inv_facing, 0.0, 1.0);
  // g = 254/255: an upright card judged at its own occluder; b then holds the
  // column's offset from that x, in 2 unit steps, instead of fine height.
  bool offset_card = abs(facing.g * inv_facing * 255.0 - 254.0) < 0.5;
  float column_offset = offset_card ? (facing.b * inv_facing * 255.0 - 128.0) * 2.0 : 0.0;
  float height_enc = (facing.r + (offset_card ? 0.0 : facing.b / 255.0)) * inv_facing;
  float height = height_enc * 512.0 - 64.0;
  // g = 253/255 or 252/255: a wall of an isometric view facing down-right or
  // down-left; every other upright surface faces down the screen.
  float facing_code = facing.g * inv_facing * 255.0;
  vec2 front = abs(facing_code - 253.0) < 0.5 ? vec2(0.70710678, 0.70710678)
      : abs(facing_code - 252.0) < 0.5 ? vec2(-0.70710678, 0.70710678) : vec2(0.0, 1.0);
  float base_y = world_xy.y + height;
  if ((persp_k != 0.0 || squash < 1.0) && upright > 0.5) {
    // An upright pixel stands on a ground base point; its screen offset above
    // the base is height scaled by the ground scale there. Solve for the base.
    float base_sy = (sp.y + height) / max(1.0 - persp_k * height, 0.02);
    float base_w = 1.0 / max(1.0 + persp_k * base_sy, 0.02);
    base_y = camera.y + base_sy * base_w / squash;
    world_xy = vec2(camera.x + sp.x * base_w, base_y - height);
  }
  vec3 frag_pos = vec3(world_xy, 0.0);
  vec3 lit = vec3(0.0);
  float occlusion_debug = 1.0;
  float illumination = 0.0;
  vec2 ground_point = upright > 0.5 ? vec2(world_xy.x - column_offset, base_y) : world_xy;
  int count = light_count.x;
  for (int i = 0; i < count && i < MAX_LIGHTS; ++i) {
    GpuLight light = lights[i];

    if (light.light_type == LIGHT_TYPE_AMBIENT) {
      lit += light.color_intensity.rgb * light.color_intensity.a;
      illumination += dot(light.color_intensity.rgb, vec3(0.2126, 0.7152, 0.0722)) * light.color_intensity.a;
      continue;
    }

    vec3 light_dir;
    float attenuation = 1.0;
    if (light.light_type == LIGHT_TYPE_DIRECTIONAL) {
      light_dir = normalize(vec3(-light.dir.xy, light.dir.z));
    } else {
      vec3 to_light = light.pos.xyz - frag_pos;
      float dist = length(to_light);
      light_dir = dist > 0.0001 ? to_light / dist : vec3(0.0, 0.0, 1.0);
      float range = max(light.range, 0.0001);
      float inner = clamp(light.dir.z, 0.0, range);
      attenuation = 1.0 - clamp((dist - inner) / max(range - inner, 0.0001), 0.0, 1.0);
      if (light.cone.x > 0.0001) {
        vec2 away = frag_pos.xy - light.pos.xy;
        float away_length = length(away);
        float c = away_length > 0.0001 ? dot(away / away_length, light.dir.xy) + 1.0 : 2.0;
        attenuation *= clamp((c - light.cone.x) / max(light.cone.y - light.cone.x, 0.0001), 0.0, 1.0);
      }
    }

    float visibility = 1.0;
    float reached = 1.0; // by the occluders
    if (light.pos.w > -0.5) {
      int ch = int(light.pos.w + 0.5);
      float m = ch == 0 ? shadow_mask.r : (ch == 1 ? shadow_mask.g : (ch == 2 ? shadow_mask.b : shadow_mask.a));
      visibility = 1.0 - clamp(light.dir.w, 0.0, 1.0) * m;
    }
    if (light.occ.x > 0.5 && light_count.y > 0) {
      vec2 ground = ground_point;
      float ov = occ_visibility(light.occ, light.occ_a, light.occ_b, light.light_type == LIGHT_TYPE_DIRECTIONAL,
          light.pos.xy, ground, light_count.y, viewport_size.w, light_count.z);
      visibility *= 1.0 - clamp(light.occ.y, 0.0, 1.0) * (1.0 - ov);
      occlusion_debug *= 1.0 - clamp(light.occ.y, 0.0, 1.0) * (1.0 - ov);
      reached = 1.0 - clamp(light.occ.y, 0.0, 1.0) * (1.0 - ov);
    }
    // Illumination level (spec/52 3.3): no normals, facing or height shadows.
    float level = dot(light.color_intensity.rgb, vec3(0.2126, 0.7152, 0.0722)) * light.color_intensity.a * reached;
    if (light.light_type != LIGHT_TYPE_DIRECTIONAL) {
      vec2 away = ground_point - light.pos.xy;
      float range = max(light.range, 0.0001);
      float inner = clamp(light.dir.z, 0.0, range);
      float dist = length(vec3(away, light.pos.z));
      level *= 1.0 - clamp((dist - inner) / max(range - inner, 0.0001), 0.0, 1.0);
      if (light.cone.x > 0.0001) {
        float away_length = length(away);
        float c = away_length > 0.0001 ? dot(away / away_length, light.dir.xy) + 1.0 : 2.0;
        level *= clamp((c - light.cone.x) / max(light.cone.y - light.cone.x, 0.0001), 0.0, 1.0);
      }
    }
    illumination += level;
    // Direction the light travels along the floor to reach the sprite's base;
    // along its front (down the screen) means it arrives from behind.
    vec2 travel = light.light_type == LIGHT_TYPE_DIRECTIONAL ? light.dir.xy : vec2(world_xy.x, base_y) - light.pos.xy;
    float travel_length = length(travel);
    if (travel_length > 0.0001)
      visibility *= 1.0 - upright * smoothstep(0.0, 0.4, dot(travel, front) / travel_length);
    float ndotl = max(dot(normal, light_dir), 0.0);
    lit += light.color_intensity.rgb * light.color_intensity.a * ndotl * attenuation * visibility;
  }

  if (sight_info.x != 0)
    out_sight = sight_value(ground_point, illumination);
  // viewport_size.z = 5: the "Sight" debug view (red visible, green explored,
  // blue illuminated).
  if (viewport_size.z > 4.5) {
    out_color = vec4(out_sight.r, out_sight.g, out_sight.a, 1.0);
    out_light = vec4(0.0, 0.0, 0.0, 1.0);
    return;
  }
  // viewport_size.z = 4: the "Occlusion" debug view (1 = every light reaches, 0 = blocked).
  if (viewport_size.z > 3.5) {
    out_color = vec4(vec3(occlusion_debug), 1.0);
    out_light = vec4(0.0, 0.0, 0.0, 1.0);
    return;
  }
  out_color = vec4(mix(albedo * lit, albedo, emissive), coverage);
  out_light = vec4(lit, coverage);
}
)GLSL";

// ── shadow pass (shadow_*.glsl, spec/33_2d_shadows/DESIGN.md) ─────────────────

// Vertex layout matches genie_ui_renderer.cpp's shadow_vertex: location 0 =
// clip-space xy, 1 = caster uv, 2 = receiver-local xy, 3 = receiver uv rect,
// 4 = one-hot light channel * fade.
inline constexpr std::string_view kShadowStampVertSrc = R"GLSL(#version 330 core
layout(location = 0) in vec2 in_position;
layout(location = 1) in vec2 in_caster_uv;
layout(location = 2) in vec2 in_local;
layout(location = 3) in vec4 in_rect;
layout(location = 4) in vec4 in_color;
layout(location = 5) in vec2 in_w;
out vec2 v_caster_uv;
out vec2 v_local;
flat out vec4 v_rect;
out vec4 v_color;
void main() {
  v_caster_uv = in_caster_uv;
  v_local = in_local;
  v_rect = in_rect;
  v_color = in_color;
  gl_Position = vec4(in_position * in_w.x, 0.0, in_w.x);
}
)GLSL";

// Sampler naming: the GL backend binds samplers by the fixed names uAlbedo,
// uNormal, uShadow in that order, so the shadow shaders reuse them:
// uAlbedo = caster / sprite / mask texture, uNormal = receiver texture.
inline constexpr std::string_view kShadowStampGroundFragSrc = R"GLSL(#version 330 core
in vec2 v_caster_uv;
in vec2 v_local;
flat in vec4 v_rect;
in vec4 v_color;
out vec4 out_color;
uniform sampler2D uAlbedo;
void main() {
  float a = texture(uAlbedo, v_caster_uv).a;
  out_color = v_color * a;
}
)GLSL";

inline constexpr std::string_view kShadowStampReceiveFragSrc = R"GLSL(#version 330 core
in vec2 v_caster_uv;
in vec2 v_local;
flat in vec4 v_rect;
in vec4 v_color;
out vec4 out_color;
uniform sampler2D uAlbedo;
uniform sampler2D uNormal;
void main() {
  float a = texture(uAlbedo, v_caster_uv).a;
  bool inside = v_local.x >= 0.0 && v_local.x <= 1.0 && v_local.y >= 0.0 && v_local.y <= 1.0;
  vec2 ruv = mix(v_rect.xy, v_rect.zw, clamp(v_local, 0.0, 1.0));
  float r = inside ? texture(uNormal, ruv).a : 0.0;
  out_color = v_color * (a * r);
}
)GLSL";

inline constexpr std::string_view kShadowEraseFragSrc = R"GLSL(#version 330 core
in vec2 v_caster_uv;
in vec2 v_local;
flat in vec4 v_rect;
in vec4 v_color;
out vec4 out_color;
uniform sampler2D uAlbedo;
void main() {
  out_color = vec4(0.0, 0.0, 0.0, texture(uAlbedo, v_caster_uv).a);
}
)GLSL";

// Uses the fullscreen vertex shader (kLightingVertSrc). Its uniform block is
// named ShaderUniforms; sdl3_gl_renderer binds it like LightingUniforms.
inline constexpr std::string_view kShadowBlurFragSrc = R"GLSL(#version 330 core
in vec2 v_uv;
out vec4 out_color;
uniform sampler2D uAlbedo;
layout(std140) uniform ShaderUniforms {
  vec4 step_uv;
  vec4 radius_px;
};
void main() {
  vec4 sum = vec4(0.0);
  float wsum = 0.0;
  for (int k = -4; k <= 4; ++k) {
    float fk = float(k);
    float w = exp(-0.125 * fk * fk);
    wsum += w;
    vec4 r = radius_px * 0.25 * fk;
    sum.r += w * texture(uAlbedo, v_uv + step_uv.xy * r.r).r;
    sum.g += w * texture(uAlbedo, v_uv + step_uv.xy * r.g).g;
    sum.b += w * texture(uAlbedo, v_uv + step_uv.xy * r.b).b;
    sum.a += w * texture(uAlbedo, v_uv + step_uv.xy * r.a).a;
  }
  out_color = sum / wsum;
}
)GLSL";

// ── GLES 3.0 / WebGL2 profile ────────────────────────────────────────────────

/// @brief Desktop header every shader above starts with.
inline constexpr std::string_view kDesktopVersionLine = "#version 330 core";

/// @brief What `to_gles300()` puts in its place: GLSL ES 3.00 plus the
///        default precisions ES requires (fragment shaders have none for
///        float otherwise).
inline constexpr std::string_view kGles300Header =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "precision highp sampler2D;";

/**
 * @brief Rewrite one of the `#version 330 core` shaders above (or any
 *        source starting with that line) into GLSL ES 3.00 for
 *        `sdl3_gl_renderer`'s GLES profile (`GENIE_GL_ES`; the browser
 *        build, spec/20_webassembly/DESIGN.md section 3).
 *
 * Only the version line changes: the shared sources are written in the
 * common subset of GLSL 3.30 core and GLSL ES 3.00 (explicit float
 * literals, no implicit int-to-float conversions), so one hand-maintained
 * copy serves both profiles.
 *
 * @param desktop_src Shader text starting with `kDesktopVersionLine`.
 * @return The ES source; `desktop_src` unchanged if it doesn't start with
 *         that line (e.g. already ES).
 */
inline std::string to_gles300(std::string_view desktop_src) {
  if (desktop_src.substr(0, kDesktopVersionLine.size()) != kDesktopVersionLine)
    return std::string(desktop_src);
  std::string out(kGles300Header);
  out.append(desktop_src.substr(kDesktopVersionLine.size()));
  return out;
}

} // namespace bdg::genie::gl_gbuffer_shaders
