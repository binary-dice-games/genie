// MIT License © 2026 Binary Dice Games
/**
 * @file pipeline_guard.hpp
 * @brief Pipelines for shaders written by users (post effects, sprite
 *        shaders), which may not compile
 *        (spec/62_shader_thumbnails/DESIGN.md section 3.3).
 */
#pragma once

#include "src/render/deferred_renderer.hpp"

#include <string>

namespace bdg::genie {

/**
 * @brief `create_gpu_pipeline()` with both failure styles (null on SDL_GPU,
 *        an exception on GL) turned into null. A failure is logged once and
 *        not tried again. Render thread only.
 *
 * @param label  What failed and what happens instead, for the log.
 * @param error  Set to the compiler's message (or a generic one) on failure,
 *               also when it is remembered from an earlier call.
 */
gpu_pipeline_id try_create_pipeline(deferred_capable_renderer& gpu, const gpu_pipeline_desc& desc,
    const std::string& label, std::string* error = nullptr);

} // namespace bdg::genie
