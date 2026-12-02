// MIT License (c) 2026 Binary Dice Games
// Built-in effect "halftone", pass "main" (spec/34_post_processing DESIGN 9).
float dots(vec2 px, float angle, float value) {
  float s = sin(angle), c = cos(angle);
  vec2 r = mat2(c, -s, s, c) * px / dot_size;
  vec2 cell = fract(r) - 0.5;
  float radius = sqrt(clamp(value, 0.0, 1.0)) * 0.7;
  return smoothstep(radius + 0.06, radius - 0.06, length(cell));
}
void main() {
  vec4 src = texture(source, v_uv);
  vec2 px = v_uv * pp_output_size.xy;
  vec3 cmy = 1.0 - src.rgb;
  float c = dots(px, 0.261799, cmy.r);
  float m = dots(px, 1.309, cmy.g);
  float y = dots(px, 0.0, cmy.b);
  vec3 ink = vec3(1.0 - c, 1.0 - m, 1.0 - y);
  pp_finish(vec4(mix(src.rgb, ink, strength), src.a));
}
