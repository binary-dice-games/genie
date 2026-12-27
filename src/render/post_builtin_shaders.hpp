// MIT License © 2026 Binary Dice Games
/**
 * @file post_builtin_shaders.hpp
 * @brief The `#version 330 core` GLSL of the post-processing chain's built-in
 *        passes (compose, region, resolve, present) and the motion/depth/mask
 *        aux pass, for `sdl3_gl_renderer`
 *        (spec/34_post_processing/DESIGN.md section 4). The vertex stage of the
 *        full-screen passes is `gl_gbuffer_shaders::kLightingVertSrc`.
 *
 * As in gl_gbuffer_shaders.hpp, the build composes each constant from the body
 * in `src/imgui/shaders/` that is also compiled to SPIR-V (spec/66 CLN-6):
 * `kComposeFragSrc`, `kRegionFragSrc`, `kResolveFragSrc`, `kPresentFragSrc`,
 * `kAuxVertSrc`, `kAuxFragSrc`.
 */
#pragma once

#include "genie_shader_text/aux_pass.frag.hpp"
#include "genie_shader_text/aux_pass.vert.hpp"
#include "genie_shader_text/post_compose.frag.hpp"
#include "genie_shader_text/post_present.frag.hpp"
#include "genie_shader_text/post_region.frag.hpp"
#include "genie_shader_text/post_resolve.frag.hpp"
