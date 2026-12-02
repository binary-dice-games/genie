// MIT License (c) 2026 Binary Dice Games
// Built-in effect "posterize", pass "main" (spec/34_post_processing DESIGN 9).
void main() {
  vec4 c = texture(source, v_uv);
  vec2 p = v_uv * pp_output_size.xy;
  float d = (genie_hash(floor(p)) - 0.5) * dither;
  vec3 q = floor(c.rgb * levels + 0.5 + d) / levels;
  pp_finish(vec4(clamp(q, 0.0, 1.0), c.a));
}
