#version 450
// MIT License © 2026 Binary Dice Games
// Test-only fragment shader: samples binding 0 at v_uv + params.xy and
// scales the result by params.z.
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
layout(set = 2, binding = 0) uniform sampler2D source_tex;
layout(set = 3, binding = 0) uniform TestUniforms {
  vec4 color;
  vec4 params;
};
void main() { out_color = texture(source_tex, v_uv + params.xy) * params.z; }
