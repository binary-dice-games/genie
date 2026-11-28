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
// 3-sampler-plus-uniform-block contract every material's geometry draw
// sends (shader_texture_desc's doc comment): v_uv/v_base_depth in, three
// G-buffer color outputs, albedo/normal/depth samplers at set=2 bindings
// 0-2, and this shader's own declared "params" uniform block at set=3
// binding 0 (mirrors lighting.frag.glsl's identical uniform block set/
// binding choice).

layout(location = 0) in vec2 v_uv;
layout(location = 1) in float v_base_depth;
// spec/27_sprite_sorting: the depth test uses the layer's depth slice (or a
// sorted layer's rank depth); see geometry.frag.glsl.
layout(location = 3) in float v_depth_bias;
layout(location = 4) in float v_depth_scale;

layout(location = 0) out vec4 out_albedo;
layout(location = 1) out vec4 out_normal;
layout(location = 2) out vec4 out_depth;

layout(set = 2, binding = 0) uniform sampler2D albedo_tex;
layout(set = 2, binding = 1) uniform sampler2D normal_tex;
layout(set = 2, binding = 2) uniform sampler2D depth_tex;

layout(set = 3, binding = 0) uniform DemoTintUniforms {
  float rim_power; // Matches demo_tint.shader.json's one declared "params" entry, in order.
} u;

void main() {
  vec4 albedo = texture(albedo_tex, v_uv);
  if (albedo.a < 0.001)
    discard;

  vec3 normal = texture(normal_tex, v_uv).xyz;
  float depth_offset = texture(depth_tex, v_uv).r;
  float final_depth = v_base_depth + depth_offset;

  out_albedo = vec4(mix(albedo.rgb, vec3(1.0, 0.0, 1.0), clamp(u.rim_power, 0.0, 1.0)), albedo.a);
  out_normal = vec4(normal, 1.0);
  out_depth = vec4(final_depth, final_depth, final_depth, 1.0);

  gl_FragDepth = v_depth_bias + v_depth_scale * clamp(final_depth, 0.0, 1.0);
}
