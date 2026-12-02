// MIT License (c) 2026 Binary Dice Games
// Built-in effect "lens_flare", pass "main" (spec/34_post_processing DESIGN 9).
void main() {
  vec4 c = texture(source, v_uv);
  vec3 add = vec3(0.0);
  int count = int(pp_light_count.x);
  float aspect = pp_output_size.x * pp_output_size.w;
  for (int li = 0; li < PP_MAX_LIGHTS; ++li) {
    if (li >= count) break;
    vec4 l0 = pp_lights[2 * li];
    if (l0.w > 0.5) continue; // point lights only
    vec3 lc = pp_lights[2 * li + 1].rgb;
    vec2 axis = vec2(0.5) - l0.xy;
    for (int g = 1; g <= 4; ++g) {
      if (float(g) > ghosts) break;
      vec2 p = l0.xy + axis * (float(g) * 0.55);
      vec2 d = (v_uv - p) * vec2(aspect, 1.0);
      add += lc * smoothstep(0.035, 0.0, length(d)) * 0.15 / float(g);
    }
    vec2 h = (v_uv - l0.xy) * vec2(aspect, 1.0);
    add += lc * halo * smoothstep(0.012, 0.0, abs(length(h) - 0.12));
  }
  pp_finish(vec4(c.rgb + add * intensity, c.a));
}
