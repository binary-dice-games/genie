#version 450
// MIT License © 2026 Binary Dice Games
//
// Deferred rendering geometry pass -- fragment shader
// (spec/07_rendering/DESIGN.md's "Geometry pass" section).
//
// Writes the three G-buffer targets, blended over what is already there
// (spec/28_unified_deferred_rendering/DESIGN.md sections 3.2-3.3):
//   albedo = (albedo.rgb, coverage)
//   normal = (normal.x, normal.y as stored in the [0,1] normal map, emissive,
//             coverage)
//   facing = (encoded height above the sprite base, upright, 0, coverage)
// There is no depth output: quads are submitted in sort order and later
// ones cover earlier ones.
//
// Descriptor set/binding numbers follow SDL_GPU's resource-binding
// convention (samplers at set 2, uniform buffers at set 3, per stage).

layout(location = 0) in vec2 v_uv;
layout(location = 1) in float v_emissive;
layout(location = 2) in vec4 v_color;
layout(location = 3) in vec2 v_facing;

layout(location = 0) out vec4 out_albedo;
layout(location = 1) out vec4 out_normal;
layout(location = 2) out vec4 out_facing;

layout(set = 2, binding = 0) uniform sampler2D albedo_tex;
layout(set = 2, binding = 1) uniform sampler2D normal_tex;

void main() {
  vec4 albedo = v_color * texture(albedo_tex, v_uv);
  if (albedo.a < 0.001)
    discard;

  // normal_tex is always bound -- render_viewport_deferred() substitutes a
  // shared flat-normal placeholder when an image has no normal page, so
  // this shader never branches on its presence.
  vec2 normal_xy = texture(normal_tex, v_uv).xy;

  out_albedo = albedo;
  // Emissive in B, so alpha can carry coverage for the blend; the lighting
  // pass rebuilds normal z.
  out_normal = vec4(normal_xy, v_emissive, albedo.a);
  out_facing = vec4(v_facing, 0.0, albedo.a);
}
