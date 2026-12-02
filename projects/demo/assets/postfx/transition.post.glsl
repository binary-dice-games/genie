// MIT License (c) 2026 Binary Dice Games
// Built-in effect "transition", pass "main" (spec/34_post_processing DESIGN 9).
void main() {
  vec4 c = texture(source, v_uv);
  float p = clamp(progress, 0.0, 1.0);
  float k = 0.0;
  if (mode < 0.5) {
    k = p;
  } else if (mode < 1.5) {
    vec2 dir = vec2(cos(angle), sin(angle));
    float x = dot(v_uv - 0.5, dir) + 0.5;
    k = smoothstep(x - softness, x, p * (1.0 + softness));
  } else if (mode < 2.5) {
    vec2 cuv = genie_world_to_uv(center);
    vec2 d = (v_uv - cuv) * vec2(pp_output_size.x * pp_output_size.w, 1.0);
    float r = (1.0 - p) * 1.5;
    k = smoothstep(r - softness, r, length(d));
  } else if (mode < 3.5) {
    k = step(genie_noise(v_uv * pp_output_size.xy / 6.0), p);
  } else {
    k = step(genie_hash(floor(v_uv * pp_output_size.xy / 8.0)), p);
  }
  pp_finish(vec4(mix(c.rgb, color, k), mix(c.a, 1.0, k)));
}
