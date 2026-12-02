// MIT License (c) 2026 Binary Dice Games
// Built-in effect "bloom", pass "down2" (spec/34_post_processing DESIGN 9).
vec3 blur(sampler2D t, vec2 uv) {
  vec2 px = radius * 1.5 / vec2(textureSize(t, 0));
  vec3 s = vec3(0.0);
  for (int y = -1; y <= 1; ++y)
    for (int x = -1; x <= 1; ++x)
      s += texture(t, uv + vec2(float(x), float(y)) * px).rgb;
  return s / 9.0;
}
void main() { pp_finish(vec4(blur(pass_down1, v_uv), 1.0)); }
