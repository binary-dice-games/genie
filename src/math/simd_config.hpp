// MIT License © 2026 Binary Dice Games
/**
 * @file simd_config.hpp
 * @brief Shared SIMD availability detection for the batch functions in
 *        vec2.hpp / rect.hpp / transform2d.hpp.
 */
#pragma once

// SSE2 is part of the x86-64 baseline ABI (both GCC/Clang via __SSE2__ and
// MSVC via _M_X64/_M_AMD64), so this is available with no extra build
// flags on every desktop target genie ships to. Other targets (ARM, wasm,
// 32-bit x86 without /arch:SSE2) fall back to plain scalar loops at
// compile time — there is no runtime CPU dispatch. Define
// GENIE_MATH_FORCE_SCALAR to exercise that fallback path from an x86-64
// build (see genie_math_tests_scalar_fallback).
#if !defined(GENIE_MATH_FORCE_SCALAR) &&                                     \
    (defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64))
#define GENIE_MATH_SSE2 1
#include <emmintrin.h>
#endif
