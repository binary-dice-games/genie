// MIT License (c) 2026 Binary Dice Games
// Built-in effect "bloom", pass "down1" (spec/34_post_processing DESIGN 9).
vec3 blur(sampler2D t, vec2 uv) {
  vec2 px = radius / vec2(textureSize(t, 0));
  vec3 s = texture(t, uv).rgb * 0.25;
  s += texture(t, uv + vec2(px.x, 0.0)).rgb * 0.125 + texture(t, uv - vec2(px.x, 0.0)).rgb * 0.125;
  s += texture(t, uv + vec2(0.0, px.y)).rgb * 0.125 + texture(t, uv - vec2(0.0, px.y)).rgb * 0.125;
  s += texture(t, uv + px).rgb * 0.0625 + texture(t, uv - px).rgb * 0.0625;
  s += texture(t, uv + vec2(px.x, -px.y)).rgb * 0.0625 + texture(t, uv + vec2(-px.x, px.y)).rgb * 0.0625;
  return s;
}
void main() { pp_finish(vec4(blur(pass_bright, v_uv), 1.0)); }
