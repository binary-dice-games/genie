// MIT License © 2026 Binary Dice Games
/**
 * @file web_gbuffer_shaders.hpp
 * @brief GLSL ES 300 (WebGL2) source for the deferred rendering geometry and
 *        lighting pass shaders (spec/07_rendering/DESIGN.md's
 *        "`web_deferred_renderer`" section) -- the browser-side counterpart to
 *        sdl3_gpu_renderer's SPIR-V shaders (src/imgui/shaders/*.glsl, compiled
 *        via genie_compile_shader_to_header).
 *
 * Unlike the SDL_GPU backend, no build-time compile step is needed here: a
 * WebGL2 program is compiled by the *browser* at runtime from plain GLSL ES
 * 300 source text (`gl.shaderSource()` + `gl.compileShader()`), the same way
 * client.js's existing ordinary-widget shader pair is already embedded as
 * inline template-string constants. These strings are consumed two ways:
 *   - genie_ui_renderer.cpp's geometry_pipeline_desc()/lighting_pipeline_desc()
 *     (only when GENIE_WEB_DEFERRED_ENABLED) populate `gpu_shader_desc::
 *     glsl_es300_source` with them, purely so web_deferred_renderer's
 *     create_gpu_pipeline() can content-hash them into its pipeline cache --
 *     they are never transmitted over the wire (see web_deferred_renderer.cpp's
 *     doc comment: only two fixed pipelines ever exist, so the browser client
 *     (resources/embedded/web_deferred/client.js) simply hardcodes the
 *     identical source directly, selected by wire message type
 *     (GEOMETRY_DRAW vs LIGHTING_DRAW) rather than a transmitted pipeline id).
 *   - resources/embedded/web_deferred/client.js's own copies, which MUST be
 *     kept byte-identical in behavior to these (see that file's header
 *     comment) -- there is no automated cross-check between a C++ string
 *     constant and a separate .js file, so a shader-math change here must be
 *     mirrored there by hand, exactly as spec/07_rendering/DESIGN.md's
 *     "Shaders" section already notes for sdl3_gpu_renderer's
 *     SPIR-V/gpu_light_uniform pairing.
 *
 * Field/varying names deliberately differ from the SPIR-V GLSL sources'
 * (layout-location based) style -- WebGL2 attribute/uniform locations are
 * queried by name via gl.getAttribLocation()/gl.getUniformLocation(),
 * matching resources/embedded/web/client.js's existing convention, not the
 * SPIR-V shaders' explicit layout(location=N)/layout(set=N,binding=M)
 * qualifiers (meaningless for WebGL2, which has no descriptor sets).
 */
#pragma once

#include <string_view>

namespace bdg::genie::web_gbuffer_shaders {

// ── geometry pass (geometry.vert.glsl+geometry.frag.glsl) ────────────────────
// See spec/07_rendering/DESIGN.md's "Geometry pass" section.

// Vertex layout matches genie_ui_renderer.cpp's geometry_vertex: aPos (clip
// space x,y) + aUVDepth (texture u,v, this quad's pose_component base depth).
// aPos is used as-is: WebGL2 shares desktop GL's conventions (Y-up NDC,
// bottom-left texture origin), so to_clip()'s NDC already puts the screen's
// top row at render-target v=0, exactly as on sdl3_gl_renderer
// (spec/07_rendering/DESIGN.md's "Clip-space orientation").
inline constexpr std::string_view kGeometryVertSrc = R"GLSL(#version 300 es
precision highp float;
in vec2 aPos;
in vec4 aUVDepth;
in vec2 aDepthMap;
out vec2 vUV;
out float vBaseDepth;
out float vEmissive;
out float vDepthBias;
out float vDepthScale;
void main() {
  vUV = aUVDepth.xy;
  vBaseDepth = aUVDepth.z;
  vEmissive = aUVDepth.w;
  vDepthBias = aDepthMap.x;
  vDepthScale = aDepthMap.y;
  gl_Position = vec4(aPos, 0.0, 1.0);
}
)GLSL";

// Writes the same three G-buffer color targets (albedo, normal, depth-as-
// color) plus gl_FragDepth as geometry.frag.glsl -- see that file's doc
// comment for why overlap is resolved by a real depth test, not draw order.
inline constexpr std::string_view kGeometryFragSrc = R"GLSL(#version 300 es
precision highp float;
in vec2 vUV;
in float vBaseDepth;
in float vEmissive;
in float vDepthBias;
in float vDepthScale;
uniform sampler2D uAlbedo;
uniform sampler2D uNormal;
uniform sampler2D uDepth;
layout(location = 0) out vec4 outAlbedo;
layout(location = 1) out vec4 outNormal;
layout(location = 2) out vec4 outDepth;
void main() {
  vec4 albedo = texture(uAlbedo, vUV);
  if (albedo.a < 0.001)
    discard;
  // uNormal/uDepth are always bound -- render_viewport_deferred() substitutes
  // a shared flat-normal/zero-depth placeholder when a material doesn't set
  // normal_texture/depth_texture, so this shader never branches on presence.
  vec3 normal = texture(uNormal, vUV).xyz;
  float depthOffset = texture(uDepth, vUV).r;
  float finalDepth = vBaseDepth + depthOffset;
  outAlbedo = albedo;
  outNormal = vec4(normal, 1.0 - vEmissive);
  outDepth = vec4(finalDepth, finalDepth, finalDepth, 1.0);
  gl_FragDepth = vDepthBias + vDepthScale * clamp(finalDepth, 0.0, 1.0);
}
)GLSL";

// ── lighting pass (lighting.vert.glsl+lighting.frag.glsl) ────────────────────
// See spec/07_rendering/DESIGN.md's "Lighting pass" section.

// Vertex layout matches genie_ui_renderer.cpp's fullscreen_vertex: aPos
// (clip-space x,y) + aUV (texture u,v). A hardcoded full-screen quad, so no
// per-object data is needed, unlike the geometry pass.
// aPos used as-is, for the same reason as kGeometryVertSrc above.
inline constexpr std::string_view kLightingVertSrc = R"GLSL(#version 300 es
precision highp float;
in vec2 aPos;
in vec2 aUV;
out vec2 vUV;
void main() {
  vUV = aUV;
  gl_Position = vec4(aPos, 0.0, 1.0);
}
)GLSL";

// Samples the geometry pass's three G-buffers and combines them with the
// scene's lights, mirroring lighting.frag.glsl's math field-for-field. Light
// data arrives as four MAX_LIGHTS-length uniform arrays (set once per draw
// by client.js's lighting-draw handler from the raw gpu_lighting_uniforms
// byte blob web_deferred_renderer.cpp forwards verbatim over the wire --
// see web_gbuffer_protocol.hpp) rather than a std140 uniform block, sidestepping
// std140 alignment entirely (flagged as an unverified risk for the SDL_GPU
// backend in spec/07_rendering/DESIGN.md's "Shaders" section; WebGL2 uniform
// arrays have no such alignment concern).
inline constexpr std::string_view kLightingFragSrc = R"GLSL(#version 300 es
precision highp float;
#define MAX_LIGHTS 16
#define LIGHT_TYPE_POINT 0
#define LIGHT_TYPE_DIRECTIONAL 1
#define LIGHT_TYPE_AMBIENT 2

in vec2 vUV;
out vec4 outColor;

uniform sampler2D uAlbedo;
uniform sampler2D uNormal;
uniform sampler2D uDepth;

uniform vec3 uCamera;       // x, y, zoom
uniform vec2 uViewportSize; // width, height
uniform int uLightCount;
uniform vec4 uLightPos[MAX_LIGHTS];            // xyz = world pos (z = pose depth), w unused
uniform vec4 uLightDir[MAX_LIGHTS];             // xy = direction (Directional only)
uniform vec4 uLightColorIntensity[MAX_LIGHTS]; // rgb = color, a = intensity
uniform vec4 uLightRangeType[MAX_LIGHTS];      // x = range, y = type (as float)

void main() {
  vec4 albedo = texture(uAlbedo, vUV);
  vec4 normalSample = texture(uNormal, vUV);
  vec3 normal = normalize(normalSample.xyz * 2.0 - 1.0);
  float emissive = clamp(1.0 - normalSample.a, 0.0, 1.0);
  float depth = texture(uDepth, vUV).r;

  // Inverse of render_viewport_deferred()'s world -> screen mapping:
  // screen = (world - camera) * zoom + viewportSize * 0.5.
  vec2 screenPx = vUV * uViewportSize;
  vec2 worldXY = uCamera.xy + (screenPx - uViewportSize * 0.5) / uCamera.z;
  vec3 fragPos = vec3(worldXY, depth);

  vec3 lit = vec3(0.0);
  for (int i = 0; i < MAX_LIGHTS; ++i) {
    if (i >= uLightCount)
      break;
    int lightType = int(uLightRangeType[i].y);

    if (lightType == LIGHT_TYPE_AMBIENT) {

      lit += uLightColorIntensity[i].rgb * uLightColorIntensity[i].a;

      continue;

    }

    vec3 lightDir;
    float attenuation = 1.0;
    if (lightType == LIGHT_TYPE_DIRECTIONAL) {
      lightDir = normalize(vec3(-uLightDir[i].xy, uLightDir[i].z));
    } else {
      vec3 toLight = uLightPos[i].xyz - fragPos;
      float dist = length(toLight);
      lightDir = dist > 0.0001 ? toLight / dist : vec3(0.0, 0.0, 1.0);
      float range = max(uLightRangeType[i].x, 0.0001);
      attenuation = clamp(1.0 - dist / range, 0.0, 1.0);
    }

    float ndotl = max(dot(normal, lightDir), 0.0);
    lit += uLightColorIntensity[i].rgb * uLightColorIntensity[i].a * ndotl * attenuation;
  }

  outColor = vec4(mix(albedo.rgb * lit, albedo.rgb, emissive), albedo.a);
}
)GLSL";

// ── particle pass (particle.vert.glsl+particle.frag.glsl) ────────────────────
// See spec/07_rendering/DESIGN.md's "Particle pass" section.
//
// Content unused for actual compilation server-side -- client.js's own
// PARTICLE_VERTEX/FRAGMENT_SHADER_SRC constants are what the browser
// actually compiles (see that file's header comment) -- kept here only for
// content-hash/documentation parity with the geometry/lighting constants
// above, matching this header's own stated purpose.

// Vertex layout matches genie_ui_renderer.cpp's particle_vertex: aPos
// (clip-space x,y) + aUVDepth (texture u,v, slice-mapped depth written as
// gl_FragDepth) + aColor (per-particle RGBA tint).
// aPos used as-is, for the same reason as kGeometryVertSrc above.
inline constexpr std::string_view kParticleVertSrc = R"GLSL(#version 300 es
precision highp float;
in vec2 aPos;
in vec3 aUVDepth;
in vec4 aColor;
out vec2 vUV;
out vec4 vColor;
out float vDepth;
void main() {
  vUV = aUVDepth.xy;
  vColor = aColor;
  vDepth = aUVDepth.z;
  gl_Position = vec4(aPos, 0.0, 1.0);
}
)GLSL";

// Unlit: tint * sampled texture, no per-pixel scene lighting -- the
// accepted trade-off for real alpha blending after the deferred lighting
// composite (see spec/19_particles/DESIGN.md's rendering integration section).
inline constexpr std::string_view kParticleFragSrc = R"GLSL(#version 300 es
precision mediump float;
in vec2 vUV;
in vec4 vColor;
in highp float vDepth;
uniform sampler2D uAlbedo;
out vec4 outColor;
void main() {
  outColor = vColor * texture(uAlbedo, vUV);
  gl_FragDepth = vDepth;
}
)GLSL";

} // namespace bdg::genie::web_gbuffer_shaders
