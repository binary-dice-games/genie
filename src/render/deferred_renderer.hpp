// MIT License © 2026 Binary Dice Games
/**
 * @file deferred_renderer.hpp
 * @brief genie::deferred_capable_renderer -- a small, genie-owned interface
 *        for a multi-target GPU render pass, implemented by any renderer
 *        backend capable of deferred rendering (DESIGN.md §12).
 */
#pragma once

#include <imgui.h>

#include <cstdint>
#include <string>
#include <vector>

namespace bdg::genie {

/// @brief Opaque handle to a bound set of color (+ optional depth-stencil)
///        attachments returned by `begin_gpu_pass()`.
using gpu_target_group = void*;

/// @brief Opaque handle to a compiled graphics pipeline returned by
///        `create_gpu_pipeline()`.
using gpu_pipeline_id = void*;

/// @brief One vertex attribute's shape within a `gpu_pipeline_desc`'s vertex
///        layout.
struct gpu_vertex_attr {
  enum class format { float2, float3, float4 } fmt;
  uint32_t offset = 0; ///< Byte offset within one vertex.
};

/// @brief One shader stage's bytecode and resource counts.
struct gpu_shader_desc {
  enum class shader_stage { vertex, fragment } stage = shader_stage::vertex;
  std::vector<uint8_t> bytecode; ///< SPIR-V, for `sdl3_gpu_renderer` (DESIGN.md §12).
  /// GLSL ES 300 source, for `web_deferred_renderer` (DESIGN.md §12.10).
  /// Empty for a backend that doesn't need it (e.g. `sdl3_gpu_renderer`
  /// reads only `bytecode`). A caller building one `gpu_pipeline_desc` for
  /// use across multiple backends -- see `geometry_pipeline_desc()`/
  /// `lighting_pipeline_desc()` in genie_ui_renderer.cpp -- populates
  /// whichever of `bytecode`/`glsl_es300_source` each enabled backend needs;
  /// each backend's `create_gpu_pipeline()` reads only its own field.
  std::string glsl_es300_source;
  std::string entry_point = "main";
  uint32_t sampler_count = 0;        ///< Bound textures this stage reads.
  uint32_t uniform_buffer_size = 0;  ///< Bytes; 0 if this stage has no uniform buffer.
};

/// @brief Describes a graphics pipeline to compile (or fetch from cache) via
///        `create_gpu_pipeline()`.
struct gpu_pipeline_desc {
  gpu_shader_desc vertex_shader;
  gpu_shader_desc fragment_shader;
  std::vector<gpu_vertex_attr> vertex_layout;
  uint32_t vertex_stride = 0;
  int color_target_count = 1;
  bool depth_test = false;
  bool depth_write = false;
};

/// @brief Describes the render targets a `begin_gpu_pass()` call should
///        bind: @p color_count simultaneous color attachments, all
///        @p width x @p height, plus an optional depth-stencil attachment.
struct gpu_pass_desc {
  int width = 0;
  int height = 0;
  int color_count = 1;
  bool depth_stencil = false;
};

/**
 * @brief Implemented by any genie renderer backend capable of a
 * multi-render-target GPU pass (v1: only `sdl3_gpu_renderer`).
 *
 * `render_viewport_deferred()` (`genie_ui_renderer.cpp`) `dynamic_cast`s the
 * `wish::imgui_renderer&` it's given to this interface and treats a null
 * result as "this backend can't do deferred rendering" -- the same
 * safe-no-op contract the forward path already has for a headless
 * renderer.
 *
 * This is genie's own extension seam for a future web/WebGPU deferred
 * backend: that backend would implement this same interface alongside
 * `wish::web_renderer`, with no change to this file or to wish. Nothing here
 * knows about "albedo," "normal," or "light" -- only "N color attachments,"
 * "a compiled pipeline for these bytes/layout," "draw this vertex data." All
 * scene-specific meaning lives entirely in genie's `render_viewport_deferred()`.
 *
 * A wish-level change was deliberately avoided: wish's `renderer`/
 * `imgui_renderer` split is already a generic, publicly-virtual interface
 * with no SDL-specific assumptions (confirmed by inspection -- `web_renderer`
 * implements the same base interface with zero SDL dependency), so this
 * interface -- and the `sdl3_gpu_renderer` backend implementing it -- can
 * live entirely in genie's own tree.
 */
class deferred_capable_renderer {
 public:
  virtual ~deferred_capable_renderer() = default;

  /// @brief Creates/binds @p desc's render targets, returning an opaque
  ///        handle for use with `draw_gpu()`/`gpu_target_texture()`/
  ///        `end_gpu_pass()`. Backends should recreate targets lazily on a
  ///        size change, mirroring `begin_render_target()`'s existing
  ///        recreate-on-resize behavior.
  virtual gpu_target_group begin_gpu_pass(const gpu_pass_desc& desc) = 0;

  /// @brief Ends the pass most recently started by `begin_gpu_pass()`.
  virtual void end_gpu_pass() = 0;

  /// @brief Compiles (or returns an already content-hash-cached) pipeline
  ///        for @p desc -- callers may call this once per frame without
  ///        worrying about recompilation cost; the backend owns the cache,
  ///        mirroring `get_or_load_texture()`'s cache-by-key idiom.
  virtual gpu_pipeline_id create_gpu_pipeline(const gpu_pipeline_desc& desc) = 0;

  /// @brief Uploads @p vertex_data (raw bytes, @p vertex_count vertices of
  ///        @p pipeline's declared stride) and @p indices (@p index_count
  ///        indices), then issues one indexed-triangle-list draw against
  ///        whatever `gpu_target_group` the current `begin_gpu_pass()` call
  ///        has bound, sampling @p textures as the fragment shader's bound
  ///        samplers in declared order, and uploading @p uniform_data /
  ///        @p uniform_bytes into the fragment shader's uniform buffer if
  ///        @p pipeline's `gpu_shader_desc` declared one nonzero.
  virtual void draw_gpu(gpu_pipeline_id pipeline, const void* vertex_data, int vertex_count,
      const uint16_t* indices, int index_count, const std::vector<ImTextureID>& textures,
      const void* uniform_data = nullptr, size_t uniform_bytes = 0) = 0;

  /// @brief Exposes color attachment @p color_index of a prior
  ///        `begin_gpu_pass()`'s @p targets as an ordinary `ImTextureID`,
  ///        unifying with `get_or_load_texture()`'s texture-handle space --
  ///        so a later pass (the lighting pass reading the geometry pass's
  ///        G-buffer) or the final `ImGui::Image()`-style composite never
  ///        needs a second texture-id type.
  virtual ImTextureID gpu_target_texture(gpu_target_group targets, int color_index) = 0;

  /// @brief Returns a cached 1x1 solid-color texture for color
  ///        @p r/@p g/@p b/@p a (each 0-255), creating it on first request.
  ///        Used for the geometry pass's placeholder normal/depth textures
  ///        when a material doesn't set `"normal_texture"`/`"depth_texture"`
  ///        -- deliberately a raw-pixel primitive rather than a file-path
  ///        load like `get_or_load_texture()`, so genie's engine-level
  ///        fallback doesn't depend on a placeholder asset file being
  ///        present in every embedding application's resource directory.
  virtual ImTextureID create_solid_texture(uint8_t r, uint8_t g, uint8_t b, uint8_t a) = 0;
};

} // namespace bdg::genie
