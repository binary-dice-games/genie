// MIT License (c) 2026 Binary Dice Games
// Built-in effect "thermal", pass "main" (spec/34_post_processing DESIGN 9).
vec3 ramp(float t) {
  t = clamp(t, 0.0, 1.0);
  vec3 a = mix(vec3(0.0, 0.0, 0.15), vec3(0.3, 0.0, 0.6), smoothstep(0.0, 0.25, t));
  a = mix(a, vec3(0.9, 0.1, 0.1), smoothstep(0.25, 0.5, t));
  a = mix(a, vec3(1.0, 0.8, 0.0), smoothstep(0.5, 0.8, t));
  return mix(a, vec3(1.0), smoothstep(0.8, 1.0, t));
}
void main() {
  vec4 c = texture(source, v_uv);
  float heat = genie_luma(genie_light(v_uv)) * light_weight + genie_luma(c.rgb) * (1.0 - light_weight);
  pp_finish(vec4(ramp(heat * gain), c.a));
}
