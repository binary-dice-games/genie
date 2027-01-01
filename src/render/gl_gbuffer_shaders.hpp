// MIT License © 2026 Binary Dice Games
/**
 * @file gl_gbuffer_shaders.hpp
 * @brief The `#version 330 core` GLSL of the geometry, lighting and shadow
 *        passes for `sdl3_gl_renderer`, and the GLES 3.0 form of it.
 *
 * The text is not written here: each constant is composed by the build from
 * the body in `src/imgui/shaders/<name>.glsl` that glslc also compiles to
 * SPIR-V for `sdl3_gpu_renderer`, behind the dialect macros of
 * `src/imgui/shaders/dialect.glsl` (spec/66 CLN-6, `cmake/compose_shader.cmake`).
 * Constants: `kGeometryVertSrc`, `kGeometryFragSrc`, `kGeometryFilterFragSrc`,
 * `kLightingVertSrc` (also the vertex stage of every full-screen pass), `kLightingFragSrc`,
 * `kShadowStampVertSrc`, `kShadowStampGroundFragSrc`,
 * `kShadowStampReceiveFragSrc`, `kShadowEraseFragSrc`, `kShadowBlurFragSrc`.
 */
#pragma once

#include "genie_shader_text/geometry.frag.hpp"
#include "genie_shader_text/geometry_filter.frag.hpp"
#include "genie_shader_text/geometry.vert.hpp"
#include "genie_shader_text/lighting.frag.hpp"
#include "genie_shader_text/lighting_ambient.frag.hpp"
#include "genie_shader_text/lighting_lit.frag.hpp"
#include "genie_shader_text/lighting_targets.frag.hpp"
#include "genie_shader_text/lighting.vert.hpp"
#include "genie_shader_text/shadow_blur.frag.hpp"
#include "genie_shader_text/shadow_erase.frag.hpp"
#include "genie_shader_text/shadow_stamp.vert.hpp"
#include "genie_shader_text/shadow_stamp_ground.frag.hpp"
#include "genie_shader_text/shadow_stamp_receive.frag.hpp"

#include <string>
#include <string_view>

namespace bdg::genie::gl_gbuffer_shaders {

// ── GLES 3.0 / WebGL2 profile ────────────────────────────────────────────────

/// @brief Desktop header every shader above starts with.
inline constexpr std::string_view kDesktopVersionLine = "#version 330 core";

/// @brief What `to_gles300()` puts in its place: GLSL ES 3.00 plus the
///        default precisions ES requires (fragment shaders have none for
///        float otherwise).
inline constexpr std::string_view kGles300Header =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "precision highp sampler2D;";

/**
 * @brief Rewrite one of the built-in `#version 330 core` shaders (or any
 *        source starting with that line) into GLSL ES 3.00 for
 *        `sdl3_gl_renderer`'s GLES profile (`GENIE_GL_ES`; the browser
 *        build, spec/20_webassembly/DESIGN.md section 3).
 *
 * Only the version line changes: the shared sources are written in the
 * common subset of GLSL 3.30 core and GLSL ES 3.00 (explicit float
 * literals, no implicit int-to-float conversions).
 *
 * @param desktop_src Shader text starting with `kDesktopVersionLine`.
 * @return The ES source; `desktop_src` unchanged if it doesn't start with
 *         that line (e.g. already ES).
 */
inline std::string to_gles300(std::string_view desktop_src) {
  if (desktop_src.substr(0, kDesktopVersionLine.size()) != kDesktopVersionLine)
    return std::string(desktop_src);
  std::string out(kGles300Header);
  out.append(desktop_src.substr(kDesktopVersionLine.size()));
  return out;
}

} // namespace bdg::genie::gl_gbuffer_shaders
