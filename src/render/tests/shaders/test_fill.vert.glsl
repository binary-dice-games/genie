#version 450
// MIT License © 2026 Binary Dice Games
// Test-only pass-through vertex shader (src/render/tests): clip position and
// uv, Y negated like src/imgui/shaders/lighting.vert.glsl.
layout(location = 0) in vec2 in_position;
layout(location = 1) in vec2 in_uv;
layout(location = 0) out vec2 v_uv;
void main() {
  v_uv = in_uv;
  gl_Position = vec4(in_position.x, -in_position.y, 0.0, 1.0);
}
