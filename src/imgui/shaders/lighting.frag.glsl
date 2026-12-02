#version 450
// MIT License © 2026 Binary Dice Games
//
// Deferred rendering lighting pass -- fragment shader
// (spec/07_rendering/DESIGN.md's "Lighting pass" section).
//
// Samples the geometry pass's two G-buffers and combines them with the
// scene's light_components (packed into the uniform block below by
// render_viewport_deferred()). The fragment's world position is
// reconstructed from screen UV + the camera uniforms below (the inverse of
// view_2d's world -> screen mapping). The scene is a plane at z = 0 and
// each light sits at its pose depth above it, giving point lights a
// pseudo-3D falloff (spec/28_unified_deferred_rendering/DESIGN.md 3.4).
//
// The uniform block's std140 layout mirrors gpu_light_uniform/
// gpu_lighting_uniforms in genie_ui_renderer.cpp -- keep both in sync.

#define MAX_LIGHTS 16
#define LIGHT_TYPE_POINT 0
#define LIGHT_TYPE_DIRECTIONAL 1
#define LIGHT_TYPE_AMBIENT 2

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
// Illumination only (the post-processing `light` input, spec/34 DESIGN 3.3);
// discarded when the pass binds a single target.
layout(location = 1) out vec4 out_light;

layout(set = 2, binding = 0) uniform sampler2D albedo_tex;
layout(set = 2, binding = 1) uniform sampler2D normal_tex;

// One entry's layout mirrors gpu_light_uniform exactly (four vec4-sized
// 16-byte groups, so no implicit std140 padding surprises):
//   pos.xyz = world position (z = the light's pose depth: its height
//             above the z = 0 scene plane), pos.w unused
//   dir.xy  = direction * cos(elevation), dir.z = sin(elevation) (Directional only)
//   color_intensity.rgb = light color, .a = intensity
//   range = range, light_type = 0 Point, 1 Directional, 2 Ambient (an int)
// range + light_type are declared as float + int, exactly as C++ writes
// them (gpu_light_uniform::light_type is an int32_t): reading the int's bit
// pattern through a vec4 component made every light a Point light (a
// denormal float truncates to 0). Same std140 layout: one 16-byte group.
struct gpu_light {
  vec4 pos;
  vec4 dir;
  vec4 color_intensity;
  float range;
  int light_type;
  vec2 _pad;
};

layout(set = 3, binding = 0) uniform LightingUniforms {
  vec4 camera; // x, y, zoom, unused
  vec4 viewport_size; // width, height, debug view (1 = normals), unused
  ivec4 light_count; // x = count, yzw unused
  gpu_light lights[MAX_LIGHTS];
} u;

void main() {
  // Both targets were blended "over" a cleared (0,0,0,0) target, so their
  // colour channels hold coverage-weighted values: divide by coverage
  // (spec/28_unified_deferred_rendering/DESIGN.md sections 3.2-3.4).
  vec4 albedo_sample = texture(albedo_tex, v_uv);
  vec4 normal_sample = texture(normal_tex, v_uv);
  float coverage = albedo_sample.a;
  float inv_coverage = coverage > 0.0001 ? 1.0 / coverage : 0.0;
  vec3 albedo = albedo_sample.rgb * inv_coverage;
  vec2 normal_xy = normal_sample.rg * inv_coverage * 2.0 - 1.0;
  vec3 normal = vec3(normal_xy, sqrt(max(0.0, 1.0 - dot(normal_xy, normal_xy))));
  float emissive = clamp(normal_sample.b * inv_coverage, 0.0, 1.0);
  // viewport_size.z = 1: the editor's "Normal Buffer" debug view.
  if (u.viewport_size.z > 0.5 && u.viewport_size.z < 1.5) {
    out_color = vec4(normal * 0.5 + 0.5, coverage);
    out_light = vec4(0.0, 0.0, 0.0, coverage);
    return;
  }
  // viewport_size.z = 2: the "Lighting" debug view -- illumination only, so
  // the surface colour is white and emissive is ignored.
  if (u.viewport_size.z > 1.5) {
    albedo = vec3(1.0);
    emissive = 0.0;
  }

  // Inverse of render_viewport_deferred()'s world -> screen mapping:
  // screen = (world - camera) * zoom + viewport_size * 0.5.
  vec2 screen_px = v_uv * u.viewport_size.xy;
  vec2 world_xy = u.camera.xy + (screen_px - u.viewport_size.xy * 0.5) / u.camera.z;
  vec3 frag_pos = vec3(world_xy, 0.0);

  vec3 lit = vec3(0.0);
  int count = u.light_count.x;
  for (int i = 0; i < count && i < MAX_LIGHTS; ++i) {
    gpu_light light = u.lights[i];
    int light_type = light.light_type;

    if (light_type == LIGHT_TYPE_AMBIENT) {
      lit += light.color_intensity.rgb * light.color_intensity.a;
      continue;
    }

    vec3 light_dir;
    float attenuation = 1.0;
    if (light_type == LIGHT_TYPE_DIRECTIONAL) {
      // dir.xy = travel direction scaled by cos(elevation), dir.z =
      // sin(elevation): elevation 0 is the purely horizontal light of old.
      light_dir = normalize(vec3(-light.dir.xy, light.dir.z));
    } else {
      vec3 to_light = light.pos.xyz - frag_pos;
      float dist = length(to_light);
      light_dir = dist > 0.0001 ? to_light / dist : vec3(0.0, 0.0, 1.0);
      float range = max(light.range, 0.0001);
      attenuation = clamp(1.0 - dist / range, 0.0, 1.0);
    }

    float ndotl = max(dot(normal, light_dir), 0.0);
    lit += light.color_intensity.rgb * light.color_intensity.a * ndotl * attenuation;
  }

  out_color = vec4(mix(albedo * lit, albedo, emissive), coverage);
  out_light = vec4(lit, coverage);
}
