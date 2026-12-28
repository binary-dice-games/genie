// MIT License © 2026 Binary Dice Games
//
// Shadow pass -- vertex shader shared by the ground stamp, receiver stamp and
// erase fragment shaders (spec/33_2d_shadows/DESIGN.md section 3.3). Mirrors
// shadow_pass.cpp's shadow_vertex.

layout(location = 0) in vec3 in_position; // clip-space (NDC) x, y; z = clip w (ground depth factor under
                                          // perspective, else 1)
layout(location = 1) in vec2 in_caster_uv; // caster silhouette (or erased sprite) uv
layout(location = 2) in vec2 in_local; // receiver-local coordinates, 0..1 inside the receiver quad
layout(location = 3) in vec4 in_rect; // receiver uv rect (u0, v0, u1, v1)
layout(location = 4) in vec4 in_color; // one-hot light channel * fade; an erase: a = opacity
layout(location = 5) in uint in_slots; // texture slots: caster or erased sprite (4) | receiver (4)

VARYING(0) out vec2 v_caster_uv;
VARYING(1) out vec2 v_local;
VARYING(2) flat out vec4 v_rect;
VARYING(3) out vec4 v_color;
VARYING(4) flat out uint v_slots;

void main() {
  v_caster_uv = in_caster_uv;
  v_local = in_local;
  v_rect = in_rect;
  v_color = in_color;
  v_slots = in_slots;
  gl_Position = vec4(in_position.x * in_position.z, CLIP_Y(in_position.y * in_position.z), 0.0, in_position.z);
}
