// MIT License (c) 2026 Binary Dice Games
// Built-in effect "color_grading", pass "main" (spec/34_post_processing DESIGN 9).
vec3 lut3(vec3 c) {
  float b = c.b * 31.0;
  float s0 = floor(b);
  float s1 = min(s0 + 1.0, 31.0);
  vec2 uv = vec2((c.r * 31.0 + 0.5) / 1024.0, (c.g * 31.0 + 0.5) / 32.0);
  vec3 a = texture(lut, uv + vec2(s0 / 32.0, 0.0)).rgb;
  vec3 z = texture(lut, uv + vec2(s1 / 32.0, 0.0)).rgb;
  return mix(a, z, b - s0);
}
void main() {
  vec4 src = texture(source, v_uv);
  vec3 c = src.rgb;
  c = c * gain + lift * (1.0 - c);
  c = pow(max(c, vec3(0.0)), 1.0 / max(gamma, vec3(0.01)));
  c = (c - 0.5) * contrast + 0.5;
  float l = genie_luma(c);
  c = mix(vec3(l), c, saturation);
  c *= vec3(1.0 + temperature * 0.1, 1.0, 1.0 - temperature * 0.1);
  c = clamp(c, 0.0, 1.0);
  if (lut_strength > 0.0) c = mix(c, lut3(c), lut_strength);
  pp_finish(vec4(c, src.a));
}
