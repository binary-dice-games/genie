#version 450
// MIT License © 2026 Binary Dice Games
//
// Demo material shader (spec/03_assets/DESIGN.md's "Material shaders" section):
// a minimal custom geometry-pass fragment shader proving the per-material
// shader system actually drives rendering, not just compiles. Mixes the sampled
// albedo toward magenta by "rim_power" (declared in demo_tint.shader.json's
// "params", authored on whichever material assigns this shader) -- a visually
// obvious, easy-to-screenshot difference from the built-in geometry shader's
// untouched albedo passthrough.
//
// Interface must match geometry.vert.glsl's varyings and the fixed
// 2-sampler-plus-uniform-block contract every material's geometry draw
// sends (shader_texture_desc's doc comment,
// spec/28_unified_deferred_rendering/DESIGN.md section 3.7): v_uv/
// v_emissive/v_color in, two blended G-buffer colour outputs (albedo =
// rgb + coverage, normal = x, y, emissive, coverage), no depth output,
// albedo/normal samplers at set=2 bindings 0-1, and this shader's own
// declared "params" uniform block at set=3 binding 0.

layout(location = 0) in vec2 v_uv;
layout(location = 1) in float v_emissive;
layout(location = 2) in vec4 v_color;

layout(location = 0) out vec4 out_albedo;
layout(location = 1) out vec4 out_normal;

layout(set = 2, binding = 0) uniform sampler2D albedo_tex;
layout(set = 2, binding = 1) uniform sampler2D normal_tex;

layout(set = 3, binding = 0) uniform DemoTintUniforms {
  float rim_power; // Matches demo_tint.shader.json's one declared "params" entry, in order.
} u;

void main() {
  vec4 albedo = v_color * texture(albedo_tex, v_uv);
  if (albedo.a < 0.001)
    discard;

  vec2 normal_xy = texture(normal_tex, v_uv).xy;

  out_albedo = vec4(mix(albedo.rgb, vec3(1.0, 0.0, 1.0), clamp(u.rim_power, 0.0, 1.0)), albedo.a);
  // Packed as (normal.x, normal.y, emissive, coverage) --
  // spec/28_unified_deferred_rendering/DESIGN.md section 3.2.
  out_normal = vec4(normal_xy, v_emissive, albedo.a);
}
