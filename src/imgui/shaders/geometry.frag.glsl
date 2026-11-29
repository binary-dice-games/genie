#version 450
// MIT License © 2026 Binary Dice Games
//
// Deferred rendering geometry pass -- fragment shader
// (spec/07_rendering/DESIGN.md's "Geometry pass" section).
//
// Writes the two G-buffer targets (albedo, normal). There is no depth
// output: quads are submitted in sort order and later ones cover earlier
// ones (spec/28_unified_deferred_rendering/DESIGN.md).
//
// Descriptor set/binding numbers follow SDL_GPU's resource-binding
// convention (samplers at set 2, uniform buffers at set 3, per stage).

layout(location = 0) in vec2 v_uv;
layout(location = 1) in float v_emissive;
layout(location = 2) in vec4 v_color;

layout(location = 0) out vec4 out_albedo;
layout(location = 1) out vec4 out_normal;

layout(set = 2, binding = 0) uniform sampler2D albedo_tex;
layout(set = 2, binding = 1) uniform sampler2D normal_tex;

void main() {
  vec4 albedo = v_color * texture(albedo_tex, v_uv);
  if (albedo.a < 0.001)
    discard;

  // normal_tex is always bound -- render_viewport_deferred() substitutes a
  // shared flat-normal placeholder when an image has no normal page, so
  // this shader never branches on its presence.
  vec3 normal = texture(normal_tex, v_uv).xyz;

  out_albedo = albedo;
  // Alpha = 1 - emissive ("how lit"): the lighting pass mixes toward plain
  // albedo as it drops.
  out_normal = vec4(normal, 1.0 - v_emissive);
}
