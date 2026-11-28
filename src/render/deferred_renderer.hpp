// MIT License © 2026 Binary Dice Games
/**
 * @file deferred_renderer.hpp
 * @brief genie::deferred_capable_renderer -- a small, genie-owned interface
 *        for a multi-target GPU render pass, implemented by any renderer
 *        backend capable of deferred rendering (spec/07_rendering/DESIGN.md's
 *        "`deferred_capable_renderer`" section).
 */
#pragma once

#include <imgui.h>

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>
#include <unordered_set>

namespace bdg::genie {

/// @brief Opaque handle to a bound set of color (+ optional depth-stencil)
///        attachments returned by `begin_gpu_pass()`.
using gpu_target_group = void*;

/// @brief Opaque handle to a compiled graphics pipeline returned by
///        `create_gpu_pipeline()`.
using gpu_pipeline_id = void*;

/// @brief Opaque handle to a persistent, CPU-rewritable GPU texture created
///        by `create_dynamic_texture()`, distinct from `ImTextureID` the
///        same way `gpu_target_group` is distinct from it -- see
///        `dynamic_texture_handle()`'s bridging role, mirroring
///        `gpu_target_texture()`'s. A plain `ImTextureID` doesn't work here:
///        `sdl3_gpu_renderer`'s `ImTextureID` is pointer-stable from the
///        moment a texture is created, but `web_deferred_renderer`'s isn't
///        assigned until the *next* `end_frame()`'s texture walk resolves
///        it -- a texture that's updated every frame from the moment it's
///        created needs a handle stable before that first resolution.
using gpu_dynamic_texture = void*;

/// @brief One vertex attribute's shape within a `gpu_pipeline_desc`'s vertex
///        layout.
struct gpu_vertex_attr {
  enum class format { float2, float3, float4 } fmt;
  uint32_t offset = 0; ///< Byte offset within one vertex.
};

/// @brief One shader stage's bytecode and resource counts.
struct gpu_shader_desc {
  enum class shader_stage { vertex, fragment } stage = shader_stage::vertex;
  /// SPIR-V, for `sdl3_gpu_renderer` (spec/07_rendering/DESIGN.md's "Shaders"
  /// section).
  std::vector<uint8_t> bytecode;
  /// GLSL ES 300 source, for `web_deferred_renderer`
  /// (spec/07_rendering/DESIGN.md's "`web_deferred_renderer`" section). Empty
  /// for a backend that doesn't need it (e.g. `sdl3_gpu_renderer` reads only
  /// `bytecode`). A caller building one `gpu_pipeline_desc` for use across
  /// multiple backends -- see
  /// `geometry_pipeline_desc()`/`lighting_pipeline_desc()` in
  /// genie_ui_renderer.cpp -- populates whichever of
  /// `bytecode`/`glsl_es300_source`/`glsl_desktop_source` each enabled backend
  /// needs; each backend's `create_gpu_pipeline()` reads only its own field.
  std::string glsl_es300_source;
  /// Desktop GLSL (`#version 330 core`) source, for `sdl3_gl_renderer`
  /// (spec/07_rendering/DESIGN.md's "`sdl3_gl_renderer`" section). Empty for a
  /// backend that doesn't need it. See `glsl_es300_source`'s doc comment above
  /// for the shared multi-backend population pattern.
  std::string glsl_desktop_source;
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
  /// Standard alpha blending (src_alpha, one_minus_src_alpha, add) on every
  /// color target -- milestone (f)'s particle pass is the only caller that
  /// sets this today. Also doubles as `web_deferred_renderer`'s
  /// `pipeline_kind::particle` discriminator, since `color_target_count`
  /// alone can't tell a particle pipeline apart from the lighting one (both
  /// use 1 color target) -- see that file's `create_gpu_pipeline()`.
  bool blend_enabled = false;
};

/// @brief Describes the render targets a `begin_gpu_pass()` call should
///        bind: @p color_count simultaneous color attachments, all
///        @p width x @p height, plus an optional depth-stencil attachment.
struct gpu_pass_desc {
  int width = 0;
  int height = 0;
  int color_count = 1;
  bool depth_stencil = false;
  /// LOAD instead of CLEAR this pass's own color attachment(s) -- needed so
  /// milestone (f)'s particle pass composites onto, rather than erases, a
  /// prior pass's already-written result (the lit-result target, in
  /// particular). Not hashed into either backend's pass/group cache key, by
  /// design: a particle pass and the lit-result pass request the identical
  /// shape (`color_count`/`depth_stencil`/dimensions), so they intentionally
  /// resolve to the *same* cached target group.
  bool load_existing_color = false;
  /// If set, depth-test against *this other* group's already-populated
  /// depth-stencil attachment instead of this pass's own (which is absent
  /// when `depth_stencil` is false, as it is for the particle pass) -- lets
  /// the particle pass occlude against the opaque G-buffer pass's depth
  /// without that pass's color/normal targets being touched. Must be a
  /// `gpu_target_group` returned by an earlier `begin_gpu_pass()` call in
  /// the same frame whose `depth_stencil` was true.
  gpu_target_group depth_source = nullptr;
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
/// @brief How a texture is sampled: bilinear (`Linear`, the default) or
///        point-sampled (`Nearest`, for pixel art).
enum class texture_filter : uint8_t { Linear, Nearest };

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

  /**
   * @brief Allocates a new, persistent @p width x @p height RGBA8 texture
   *        for repeated CPU-side updates -- video_manager's decoded video
   *        frames (spec/16_video/DESIGN.md's "Renderer integration" section)
   *        are this primitive's motivating use case: created once per playing
   *        video, then rewritten every frame via `update_dynamic_texture()`
   *        rather than recreated. Deliberately a raw-pixel primitive distinct
   *        from both `get_or_load_texture()` (file-path-keyed, immutable once
   *        loaded) and `create_solid_texture()` (also raw-pixel, but 1x1 and
   *        content-keyed/cached forever, never updated after creation).
   * @return An opaque handle for `update_dynamic_texture()`/
   *         `dynamic_texture_handle()`/`destroy_dynamic_texture()`.
   */
  virtual gpu_dynamic_texture create_dynamic_texture(int width, int height) = 0;

  /// @brief Overwrites @p tex's entire contents with @p rgba_pixels
  ///        (tightly packed, `width * height * 4` bytes, in the dimensions
  ///        passed to `create_dynamic_texture()`).
  virtual void update_dynamic_texture(gpu_dynamic_texture tex, const uint8_t* rgba_pixels) = 0;

  /// @brief Exposes @p tex as an ordinary `ImTextureID` for use in
  ///        `draw_gpu()`'s texture list, unifying with
  ///        `get_or_load_texture()`'s/`gpu_target_texture()`'s texture-handle
  ///        space. May return a null `ImTextureID` for a few frames after
  ///        creation on a backend whose texture-id assignment is deferred to
  ///        its own end-of-frame processing (see `gpu_dynamic_texture`'s doc
  ///        comment) -- callers already treat a null texture id as "not
  ///        ready this frame, skip" (the same contract `resolve_texture()`/
  ///        `resolve_font()` use).
  virtual ImTextureID dynamic_texture_handle(gpu_dynamic_texture tex) = 0;

  /// @brief Releases @p tex. @p tex must not be used again after this call.
  virtual void destroy_dynamic_texture(gpu_dynamic_texture tex) = 0;

  // ── Texture filtering ──────────────────────────────────────────────────

  /**
   * @brief Sets how @p tex is sampled wherever this renderer draws it:
   *        `draw_gpu()`'s bound samplers and the forward path's ImGui draw
   *        (which brackets such quads with ImGui's
   *        `DrawCallback_SetSamplerNearest`/`Linear` callbacks). Textures
   *        default to `texture_filter::Linear`. Pixel-art atlases
   *        (`"filter": "nearest"` in their `.meta`,
   *        spec/13_asset_toolchains/DESIGN.md) register `Nearest` here once
   *        their page texture is resolved. Render thread only.
   */
  void set_texture_filter(ImTextureID tex, texture_filter filter) {
    if (filter == texture_filter::Nearest)
      nearest_textures_.insert(tex);
    else
      nearest_textures_.erase(tex);
  }

  /// @brief The filter registered for @p tex via `set_texture_filter()`
  ///        (`Linear` if none). Render thread only.
  texture_filter filter_of(ImTextureID tex) const {
    return nearest_textures_.count(tex) ? texture_filter::Nearest : texture_filter::Linear;
  }

  // ── Application control (spec/26_genie_app_and_demos section 3.2) ───────

  /// @brief Ask the render loop to stop, as closing the window does: the
  ///        backend's `should_quit()` turns true. Any thread.
  void request_close() { close_requested_.store(true, std::memory_order_release); }

  /// @brief Whether `request_close()` was called. Any thread.
  bool close_requested() const { return close_requested_.load(std::memory_order_acquire); }

  /// @brief Frames this backend has finished (`end_frame()` calls) since
  ///        construction -- what `--exit_after_frames` counts. Any thread.
  uint64_t frames_presented() const { return frames_presented_.load(std::memory_order_acquire); }

 protected:
  /// @brief Backends call this once per `end_frame()`.
  void count_presented_frame() { frames_presented_.fetch_add(1, std::memory_order_acq_rel); }

 private:
  std::atomic<bool> close_requested_{false};
  std::atomic<uint64_t> frames_presented_{0};
  std::unordered_set<ImTextureID> nearest_textures_;
};

} // namespace bdg::genie
