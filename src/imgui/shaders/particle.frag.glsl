#version 450
// MIT License © 2026 Binary Dice Games
//
// Deferred rendering particle pass -- fragment shader
// (spec/07_rendering/DESIGN.md's "Particle pass" section,
// spec/19_particles/DESIGN.md's rendering integration section).
//
// Unlike geometry.frag.glsl, this writes exactly one color target (the
// already-lit composite the lighting pass wrote, loaded not cleared -- see
// gpu_pass_desc::load_existing_color) and never gl_FragDepth: the particle
// pipeline is depth-test-on/depth-write-off (occluded by opaque scene
// geometry via the geometry pass's reused depth attachment,
// gpu_pass_desc::depth_source, but never itself occluding). Particles are
// therefore unlit here -- tint * sampled texture only, no per-pixel scene
// lighting -- the accepted trade-off for real alpha blending after a
// deferred lighting composite (see spec/19_particles/DESIGN.md).
//
// See geometry.vert.glsl's note on unverified set/binding numbers.

layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_color;
// Slice-mapped depth (spec/27_sprite_sorting/DESIGN.md 6.4), so particles
// are occluded by whatever is in front of their emitter.
layout(location = 2) in float v_depth;

layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D albedo_tex;

void main() {
  out_color = v_color * texture(albedo_tex, v_uv);
  gl_FragDepth = v_depth;
}
