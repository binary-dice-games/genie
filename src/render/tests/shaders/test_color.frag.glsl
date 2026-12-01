#version 450
// MIT License © 2026 Binary Dice Games
// Test-only fragment shader: writes the uniform colour (may exceed 1).
layout(location = 0) in vec2 v_uv;
layout(location = 0) out vec4 out_color;
layout(set = 3, binding = 0) uniform TestUniforms {
  vec4 color;
  vec4 params;
};
void main() { out_color = color; }
