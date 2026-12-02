// MIT License (c) 2026 Binary Dice Games
// Built-in effect "toon_ink", pass "main" (spec/34_post_processing DESIGN 9).
void main() {
  vec4 c = texture(source, v_uv);
  vec2 o = pp_source_size.zw * thickness;
  float l = genie_luma(c.rgb);
  float edge = 0.0;
  edge += abs(genie_luma(texture(source, v_uv + vec2(o.x, 0.0)).rgb) - l);
  edge += abs(genie_luma(texture(source, v_uv + vec2(0.0, o.y)).rgb) - l);
  vec3 n = genie_normal(v_uv);
  edge += (1.0 - dot(n, genie_normal(v_uv + vec2(o.x, 0.0)))) * normal_weight;
  edge += (1.0 - dot(n, genie_normal(v_uv + vec2(0.0, o.y)))) * normal_weight;
  float ink = smoothstep(threshold, threshold * 2.0, edge);
  pp_finish(vec4(mix(c.rgb, ink_color, ink), c.a));
}
