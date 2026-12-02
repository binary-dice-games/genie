// MIT License (c) 2026 Binary Dice Games
// Built-in effect "camera_motion_blur", pass "main" (spec/34_post_processing DESIGN 9).
void main() {
  vec2 v = (pp_camera.xy - pp_prev_camera.xy) * pp_camera.z * strength;
  vec4 c = texture(source, v_uv);
  if (dot(v, v) < 0.25) { pp_finish(c); return; }
  vec3 sum = vec3(0.0);
  for (int i = 0; i < 8; ++i) {
    float t = float(i) / 7.0 - 0.5;
    sum += texture(source, v_uv + v * t * pp_source_size.zw).rgb;
  }
  pp_finish(vec4(sum / 8.0, c.a));
}
