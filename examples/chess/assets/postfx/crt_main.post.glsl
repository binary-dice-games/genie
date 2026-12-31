// MIT License (c) 2026 Binary Dice Games
// Built-in effect "crt", pass "main" (spec/34_post_processing DESIGN 9).
vec2 curve(vec2 uv) {
  vec2 c = uv * 2.0 - 1.0;
  c *= 1.0 + curvature * dot(c.yx, c.yx);
  return c * 0.5 + 0.5;
}
vec3 mask_rgb(vec2 px) {
  if (mask_type < 0.5) return vec3(1.0);
  float m = 1.0 - mask_strength;
  vec3 col = vec3(m);
  if (mask_type < 1.5) { // aperture grille: vertical RGB stripes
    int i = int(mod(px.x, 3.0));
    if (i == 0) col.r = 1.0; else if (i == 1) col.g = 1.0; else col.b = 1.0;
  } else if (mask_type < 2.5) { // slot mask: stripes, offset every other cell
    float x = px.x + (mod(floor(px.y / 3.0), 2.0) > 0.5 ? 1.5 : 0.0);
    int i = int(mod(x, 3.0));
    if (i == 0) col.r = 1.0; else if (i == 1) col.g = 1.0; else col.b = 1.0;
    if (mod(px.y, 3.0) < 1.0) col *= m;
  } else { // shadow mask: dot triads
    int i = int(mod(px.x + mod(px.y, 2.0) * 1.5, 3.0));
    if (i == 0) col.r = 1.0; else if (i == 1) col.g = 1.0; else col.b = 1.0;
  }
  return col;
}
void main() {
  vec2 uv = curve(v_uv);
  if (uv.x < 0.0 || uv.y < 0.0 || uv.x > 1.0 || uv.y > 1.0) { pp_finish(vec4(0.0, 0.0, 0.0, 1.0)); return; }
  // Rolling band and flicker.
  float roll = rolling_band * smoothstep(0.08, 0.0, abs(fract(uv.y - pp_time.x * 0.15) - 0.5));
  vec3 c = texture(source, uv).rgb;
  c += texture(pass_glow, uv).rgb * glow;
  if (monochrome > 0.5) c = vec3(genie_luma(c));
  c *= phosphor;
  // Scanlines and mask repeat after a whole number of output pixels and do not
  // follow the curve of the glass: anything else beats with the pixels and shows
  // as large rings (moire). A picture with too few pixels for them shows their
  // average instead, so it keeps its brightness.
  vec2 px = floor(v_uv * pp_output_size.xy);
  float lines = scanlines > 0.0 ? scanlines : pp_source_size.y;
  float period = max(2.0, floor(pp_output_size.y / lines + 0.5));
  float scan = 1.0 - scanline_strength * (0.5 - 0.5 * cos(mod(px.y, period) / period * 6.28318));
  float fine = smoothstep(480.0, 720.0, pp_output_size.y);
  scan = mix(1.0 - 0.5 * scanline_strength, scan, fine);
  vec3 mask = mix(vec3(mask_type < 0.5 ? 1.0 : 1.0 - mask_strength * 2.0 / 3.0), mask_rgb(px), fine);
  c *= scan * mask * brightness;
  c *= 1.0 - flicker * genie_hash(vec2(pp_time.w, 3.7));
  c += roll;
  // Edge darkening.
  vec2 e = uv * (1.0 - uv.yx);
  c *= pow(clamp(e.x * e.y * 16.0, 0.0, 1.0), vignette);
  // Phosphor persistence: the previous frame fades.
  vec3 prev = texture(feedback, v_uv).rgb;
  c = max(c, prev * persistence);
  pp_finish(vec4(c, 1.0));
}
