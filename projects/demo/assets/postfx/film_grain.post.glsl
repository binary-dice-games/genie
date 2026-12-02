// MIT License (c) 2026 Binary Dice Games
// Built-in effect "film_grain", pass "main" (spec/34_post_processing DESIGN 9).
void main() {
  vec4 c = texture(source, v_uv);
  vec2 p = floor(v_uv * pp_output_size.xy / max(size, 1.0));
  float n = genie_hash(p + vec2(pp_misc.z * 91.7, pp_time.w * 0.37)) - 0.5;
  float weight = mix(1.0, 1.0 - genie_luma(c.rgb), luma_response);
  pp_finish(vec4(clamp(c.rgb + n * intensity * weight, 0.0, 1.0), c.a));
}
