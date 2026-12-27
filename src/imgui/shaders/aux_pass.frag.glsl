// MIT License © 2026 Binary Dice Games
//
// Post-processing aux pass -- fragment shader (spec/34_post_processing/DESIGN.md
// section 3.5): coverage from the quad's albedo texel times its tint alpha,
// blended "over" like the G-buffer. Target 0 = (velocity encoded 0.5 + v/128,
// depth, coverage), target 1 = (mask rgb, coverage).

VARYING(0) in vec3 v_uv_alpha;
VARYING(1) in vec3 v_motion;
VARYING(2) in vec3 v_mask;
VARYING(3) flat in uint v_slot;

layout(location = 0) out vec4 out_motion;
layout(location = 1) out vec4 out_mask;

SAMPLER(0) uniform sampler2D tex0;
SAMPLER(1) uniform sampler2D tex1;
SAMPLER(2) uniform sampler2D tex2;
SAMPLER(3) uniform sampler2D tex3;
SAMPLER(4) uniform sampler2D tex4;
SAMPLER(5) uniform sampler2D tex5;
SAMPLER(6) uniform sampler2D tex6;
SAMPLER(7) uniform sampler2D tex7;
SAMPLER(8) uniform sampler2D tex8;
SAMPLER(9) uniform sampler2D tex9;
SAMPLER(10) uniform sampler2D tex10;
SAMPLER(11) uniform sampler2D tex11;
SAMPLER(12) uniform sampler2D tex12;
SAMPLER(13) uniform sampler2D tex13;
SAMPLER(14) uniform sampler2D tex14;
SAMPLER(15) uniform sampler2D tex15;

// GLSL 3.30 and ES 3.00 cannot index samplers with a varying, so the slot is
// switched on. Every texture has one mip level, and derivatives are undefined
// inside the branches: sample level 0.
vec4 slot_texel(uint slot, vec2 uv) {
  switch (slot) {
    case 0u:
      return textureLod(tex0, uv, 0.0);
    case 1u:
      return textureLod(tex1, uv, 0.0);
    case 2u:
      return textureLod(tex2, uv, 0.0);
    case 3u:
      return textureLod(tex3, uv, 0.0);
    case 4u:
      return textureLod(tex4, uv, 0.0);
    case 5u:
      return textureLod(tex5, uv, 0.0);
    case 6u:
      return textureLod(tex6, uv, 0.0);
    case 7u:
      return textureLod(tex7, uv, 0.0);
    case 8u:
      return textureLod(tex8, uv, 0.0);
    case 9u:
      return textureLod(tex9, uv, 0.0);
    case 10u:
      return textureLod(tex10, uv, 0.0);
    case 11u:
      return textureLod(tex11, uv, 0.0);
    case 12u:
      return textureLod(tex12, uv, 0.0);
    case 13u:
      return textureLod(tex13, uv, 0.0);
    case 14u:
      return textureLod(tex14, uv, 0.0);
    default:
      return textureLod(tex15, uv, 0.0);
  }
}

void main() {
  float a = slot_texel(v_slot, v_uv_alpha.xy).a * v_uv_alpha.z;
  if (a < 0.001)
    discard;
  vec2 velocity = clamp(0.5 + v_motion.xy / 128.0, 0.0, 1.0);
  out_motion = vec4(velocity, clamp(v_motion.z, 0.0, 1.0), a);
  out_mask = vec4(clamp(v_mask, 0.0, 1.0), a);
}
