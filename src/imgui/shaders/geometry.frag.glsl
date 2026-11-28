#version 450
// MIT License © 2026 Binary Dice Games
//
// Deferred rendering geometry pass -- fragment shader
// (spec/07_rendering/DESIGN.md's "Geometry pass" section).
//
// Writes three G-buffer color targets (albedo, normal, depth-as-color) and
// the real fragment depth output, so overlapping quads interleave via a
// genuine hardware depth test instead of draw order: final_depth is this
// quad's pose_component base depth (v_base_depth, from the vertex shader)
// plus a per-pixel offset sampled from the material's depth_texture. This
// is the core mechanism the whole deferred pipeline exists for.
//
// See geometry.vert.glsl's note on unverified set/binding numbers.

layout(location = 0) in vec2 v_uv;
layout(location = 1) in float v_base_depth;
layout(location = 2) in float v_emissive;
// spec/27_sprite_sorting/DESIGN.md 6.3: the depth test uses
// bias + scale * clamp(depth, 0, 1) -- the layer's depth slice, or a
// sorted layer's rank depth (scale 0). Lighting reads the unmapped depth.
layout(location = 3) in float v_depth_bias;
layout(location = 4) in float v_depth_scale;

layout(location = 0) out vec4 out_albedo;
layout(location = 1) out vec4 out_normal;
layout(location = 2) out vec4 out_depth;

layout(set = 2, binding = 0) uniform sampler2D albedo_tex;
layout(set = 2, binding = 1) uniform sampler2D normal_tex;
layout(set = 2, binding = 2) uniform sampler2D depth_tex;

void main() {
  vec4 albedo = texture(albedo_tex, v_uv);
  if (albedo.a < 0.001)
    discard;

  // normal_tex/depth_tex are always bound -- render_viewport_deferred()
  // substitutes a shared flat-normal/zero-depth placeholder (via
  // deferred_capable_renderer::create_solid_texture()) when a material
  // doesn't set "normal_texture"/"depth_texture", so this shader never
  // branches on their presence.
  vec3 normal = texture(normal_tex, v_uv).xyz;
  float depth_offset = texture(depth_tex, v_uv).r;
  float final_depth = v_base_depth + depth_offset;

  out_albedo = albedo;
  // Alpha = 1 - emissive ("how lit"): the lighting pass mixes toward plain
  // albedo as it drops. Material shaders writing 1.0 stay fully lit.
  out_normal = vec4(normal, 1.0 - v_emissive);
  out_depth = vec4(final_depth, final_depth, final_depth, 1.0);

  gl_FragDepth = v_depth_bias + v_depth_scale * clamp(final_depth, 0.0, 1.0);
}
