// MIT License (c) 2026 Binary Dice Games
// Built-in effect "chromatic_aberration", pass "main" (spec/34_post_processing DESIGN 9).
void main() {
  vec2 d = v_uv - 0.5;
  vec2 o = d * strength * length(d) * 2.0 * pp_source_size.zw;
  vec4 c = texture(source, v_uv);
  pp_finish(vec4(texture(source, v_uv + o).r, c.g, texture(source, v_uv - o).b, c.a));
}
