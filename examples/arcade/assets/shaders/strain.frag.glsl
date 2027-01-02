// One monster drawn in many colors: turns the hue of the picture, which keeps its light and dark
// where a tint would multiply them into mud, and turns it white when it is hit.
void main() {
  vec4 c = genie_sprite_albedo(v_uv); // the color is already multiplied by its alpha
  float a = hue * 6.2831853;
  vec3 gray = vec3(0.57735);
  vec3 turned = c.rgb * cos(a) + cross(gray, c.rgb) * sin(a) + gray * dot(gray, c.rgb) * (1.0 - cos(a));
  turned = mix(vec3(dot(turned, vec3(0.299, 0.587, 0.114))), turned, saturation);
  c.rgb = mix(clamp(turned, 0.0, c.a), vec3(c.a), flash);
  genie_finish(c, genie_sprite_normal(v_uv), v_emissive);
}
