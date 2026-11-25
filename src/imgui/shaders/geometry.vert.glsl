#version 450
// MIT License © 2026 Binary Dice Games
//
// Deferred rendering geometry pass -- vertex shader
// (spec/07_rendering/DESIGN.md's "Geometry pass" section).
//
// Per-quad vertex data is built entirely on the CPU by
// render_viewport_deferred() (src/imgui/genie_ui_renderer.cpp): world ->
// screen -> clip-space (NDC) conversion happens there, the same way the
// forward path's to_screen() lambda already converts world space to screen
// pixels. This shader is therefore a near-passthrough.
//
// NOTE: descriptor set/binding numbers here follow SDL_GPU's documented
// resource-binding convention (samplers/storage resources before uniform
// buffers, per shader stage) as of this writing, but have not been verified
// against a real SDL_GPU build in the environment this was authored in
// (extern/wish's SDL3 submodule was not fully available). Confirm against
// SDL_CreateGPUShader()'s binding documentation once building against real
// SDL3 GPU headers is possible, and adjust set/binding numbers here and in
// sdl3_gpu_renderer.cpp's pipeline creation to match.

layout(location = 0) in vec2 in_position; // clip-space (NDC) x, y
layout(location = 1) in vec3 in_uv_depth; // texture u, v, base depth

layout(location = 0) out vec2 v_uv;
layout(location = 1) out float v_base_depth;

void main() {
  v_uv = in_uv_depth.xy;
  v_base_depth = in_uv_depth.z;
  gl_Position = vec4(in_position, 0.0, 1.0);
}
