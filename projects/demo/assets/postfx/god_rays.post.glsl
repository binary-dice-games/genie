// MIT License (c) 2026 Binary Dice Games
// Built-in effect "god_rays", pass "main" (spec/34_post_processing DESIGN 9).
void main() {
  vec4 c = texture(source, v_uv);
  vec3 rays = vec3(0.0);
  int count = int(pp_light_count.x);
  for (int li = 0; li < PP_MAX_LIGHTS; ++li) {
    if (li >= count) break;
    vec4 l0 = pp_lights[2 * li];
    if (l0.w > 1.5) continue; // ambient
    vec2 dir = (v_uv - l0.xy) / 24.0;
    vec2 uv = v_uv;
    float w = 1.0;
    vec3 acc = vec3(0.0);
    for (int i = 0; i < 24; ++i) {
      uv -= dir;
      vec3 s = texture(source, uv).rgb * genie_light(uv);
      acc += max(s - threshold, 0.0) * w;
      w *= decay;
    }
    rays += acc / 24.0 * pp_lights[2 * li + 1].rgb;
  }
  pp_finish(vec4(c.rgb + rays * intensity, c.a));
}
