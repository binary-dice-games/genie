// MIT License (c) 2026 Binary Dice Games
// Built-in effect "outline", pass "main" (spec/34_post_processing DESIGN 9).
void main() {
  vec4 c = texture(source, v_uv);
  vec3 here = genie_mask(v_uv);
  vec3 around = vec3(0.0);
  for (int i = 0; i < 8; ++i) {
    float a = float(i) * 0.785398;
    around = max(around, genie_mask(v_uv + vec2(cos(a), sin(a)) * width * pp_source_size.zw));
  }
  vec3 edge = clamp(around - here, 0.0, 1.0);
  vec3 col = c.rgb;
  col = mix(col, color_red.rgb, edge.r * color_red.a);
  col = mix(col, color_green.rgb, edge.g * color_green.a);
  col = mix(col, color_blue.rgb, edge.b * color_blue.a);
  pp_finish(vec4(col, max(c.a, max(edge.r, max(edge.g, edge.b)))));
}
