#version 450
// MIT License © 2026 Binary Dice Games
//
// Deferred rendering particle pass -- fragment shader
// (spec/07_rendering/DESIGN.md's "Particle pass" section,
// spec/19_particles/DESIGN.md's rendering integration section).
//
// Writes one color target (the already-lit composite the lighting pass
// wrote, loaded not cleared -- see gpu_pass_desc::load_existing_color),
// alpha-blended, unlit: tint * sampled texture.
//
// Descriptor set/binding numbers follow SDL_GPU's resource-binding
// convention (samplers at set 2, uniform buffers at set 3, per stage).

layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_color;

layout(location = 0) out vec4 out_color;

layout(set = 2, binding = 0) uniform sampler2D albedo_tex;

void main() {
  out_color = v_color * texture(albedo_tex, v_uv);
}
