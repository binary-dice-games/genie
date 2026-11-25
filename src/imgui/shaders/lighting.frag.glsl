#version 450
// MIT License © 2026 Binary Dice Games
//
// Deferred rendering lighting pass -- fragment shader
// (spec/07_rendering/DESIGN.md's "Lighting pass" section).
//
// Samples the geometry pass's three G-buffers and combines them with the
// scene's light_components (packed into the uniform block below by
// render_viewport_deferred()). The fragment's world position is
// reconstructed from screen UV + the camera uniforms below (the inverse of
// the forward path's to_screen()/render_viewport_deferred()'s equivalent
// world -> screen mapping); its "world Z" is the depth G-buffer's sampled
// value (pose_component base depth + per-pixel depth_texture offset),
// giving point lights a pseudo-3D falloff against genie's 2D scenes.
//
// See geometry.vert.glsl's note on unverified set/binding numbers -- the
// exact layout(set=..., binding=...) values, and the uniform block's
// std140 field alignment (mirrored from gpu_light_uniform/
// gpu_lighting_uniforms in genie_ui_renderer.cpp -- keep both in sync),
// need verification against a real SDL_GPU/shader-compiler build.

#define MAX_LIGHTS 16
#define LIGHT_TYPE_POINT 0
#define LIGHT_TYPE_DIRECTIONAL 1

layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D albedo_tex;
layout(set = 2, binding = 1) uniform sampler2D normal_tex;
layout(set = 2, binding = 2) uniform sampler2D depth_tex;

// One entry's layout mirrors gpu_light_uniform exactly (four vec4-sized
// 16-byte groups, so no implicit std140 padding surprises):
//   pos.xyz = world position (z = the light's own pose depth), pos.w unused
//   dir.xy  = direction (Directional only), dir.zw unused
//   color_intensity.rgb = light color, .a = intensity
//   range_type.x = range, range_type.y = light_type (as a float, cast to int)
struct gpu_light {
  vec4 pos;
  vec4 dir;
  vec4 color_intensity;
  vec4 range_type;
};

layout(set = 3, binding = 0) uniform LightingUniforms {
  vec4 camera; // x, y, zoom, unused
  vec4 viewport_size; // width, height, unused, unused
  ivec4 light_count; // x = count, yzw unused
  gpu_light lights[MAX_LIGHTS];
} u;

void main() {
  vec4 albedo = texture(albedo_tex, v_uv);
  vec3 normal = normalize(texture(normal_tex, v_uv).xyz * 2.0 - 1.0);
  float depth = texture(depth_tex, v_uv).r;

  // Inverse of render_viewport_deferred()'s world -> screen mapping:
  // screen = (world - camera) * zoom + viewport_size * 0.5.
  vec2 screen_px = v_uv * u.viewport_size.xy;
  vec2 world_xy = u.camera.xy + (screen_px - u.viewport_size.xy * 0.5) / u.camera.z;
  vec3 frag_pos = vec3(world_xy, depth);

  vec3 lit = vec3(0.0);
  int count = u.light_count.x;
  for (int i = 0; i < count && i < MAX_LIGHTS; ++i) {
    gpu_light light = u.lights[i];
    int light_type = int(light.range_type.y);

    vec3 light_dir;
    float attenuation = 1.0;
    if (light_type == LIGHT_TYPE_DIRECTIONAL) {
      light_dir = -normalize(vec3(light.dir.xy, 0.0));
    } else {
      vec3 to_light = light.pos.xyz - frag_pos;
      float dist = length(to_light);
      light_dir = dist > 0.0001 ? to_light / dist : vec3(0.0, 0.0, 1.0);
      float range = max(light.range_type.x, 0.0001);
      attenuation = clamp(1.0 - dist / range, 0.0, 1.0);
    }

    float ndotl = max(dot(normal, light_dir), 0.0);
    lit += light.color_intensity.rgb * light.color_intensity.a * ndotl * attenuation;
  }

  out_color = vec4(albedo.rgb * lit, albedo.a);
}
