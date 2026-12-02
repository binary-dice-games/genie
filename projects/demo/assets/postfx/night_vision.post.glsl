// MIT License (c) 2026 Binary Dice Games
// Built-in effect "night_vision", pass "main" (spec/34_post_processing DESIGN 9).
void main() {
  vec4 c = texture(source, v_uv);
  float l = genie_luma(c.rgb) * gain;
  l += (genie_hash(v_uv * pp_output_size.xy + pp_time.w) - 0.5) * noise;
  vec3 col = vec3(0.1, 1.0, 0.25) * l;
  vec2 d = (v_uv - 0.5) * vec2(pp_output_size.x * pp_output_size.w, 1.0);
  col *= smoothstep(scope, scope - 0.04, length(d));
  pp_finish(vec4(col, 1.0));
}
