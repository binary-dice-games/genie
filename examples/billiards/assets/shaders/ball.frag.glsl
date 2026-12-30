// A ball seen from above. `ball_map` is a flat picture wrapped around the sphere;
// `orientation` says how the sphere is turned.

// Turns p by the quaternion q.
vec3 turned(vec4 q, vec3 p) {
  return p + 2.0 * cross(q.xyz, cross(q.xyz, p) + q.w * p);
}

// The color of the ball at `at`, a place in the sprite from -1 to 1.
vec3 skin(vec2 at) {
  float inside = min(dot(at, at), 0.999);
  vec3 p = vec3(at * sqrt(inside / max(dot(at, at), 0.0001)), sqrt(1.0 - inside));
  vec3 s = turned(vec4(-orientation.xyz, orientation.w), p); // the same point on the ball at rest
  return texture(ball_map, vec2(atan(s.x, s.z) / 6.2831853 + 0.5, asin(clamp(s.y, -1.0, 1.0)) / 3.1415927 + 0.5)).rgb;
}

void main() {
  vec2 at = (v_uv - image.xy) / (image.zw - image.xy) * 2.0 - 1.0;
  float pixel = max(fwidth(at.x), 0.0001);
  float away = length(at);
  float cover = clamp((1.0 - away) / pixel, 0.0, 1.0);
  // Four samples in the pixel: the picture is larger than the ball on the screen.
  float d = pixel * 0.25;
  vec3 color = 0.25 * (skin(at + vec2(d, d)) + skin(at + vec2(-d, d)) + skin(at + vec2(d, -d)) + skin(at - vec2(d, d)));
  // The lamp's reflection stays where it is while the ball turns.
  float shine = gloss * (smoothstep(0.30, 0.10, length(at - vec2(-0.36, -0.42))) * 0.75);
  color *= mix(1.0, 0.55, smoothstep(0.55, 1.0, away));
  color = mix(color, vec3(1.0), shine) * (1.0 - dim);
  vec2 bent = at / max(1.0, away);
  genie_finish(vec4(color, cover) * genie_sprite_albedo(v_uv).a, bent * 0.5 + 0.5, v_emissive);
}
