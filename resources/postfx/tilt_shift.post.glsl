// MIT License (c) 2026 Binary Dice Games
// Built-in effect "tilt_shift", pass "main" (spec/34_post_processing DESIGN 9).
void main() {
  float d = abs(v_uv.y - center);
  float blur = clamp((d - band * 0.5) / max(falloff, 1e-3), 0.0, 1.0) * max_blur;
  vec4 c = texture(source, v_uv);
  vec3 sum = c.rgb;
  for (int i = 0; i < 12; ++i) {
    float a = float(i) * 2.39996;
    float r = sqrt((float(i) + 0.5) / 12.0) * blur;
    sum += texture(source, v_uv + vec2(cos(a), sin(a)) * r * pp_source_size.zw).rgb;
  }
  vec3 col = sum / 13.0;
  float l = genie_luma(col);
  pp_finish(vec4(mix(vec3(l), col, 1.0 + saturation_boost), c.a));
}
