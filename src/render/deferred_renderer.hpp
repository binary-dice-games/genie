// MIT License © 2026 Binary Dice Games
/**
 * @file deferred_renderer.hpp
 * @brief genie::deferred_capable_renderer -- a small, genie-owned interface
 *        for a multi-target GPU render pass, implemented by any renderer
 *        backend capable of deferred rendering (spec/07_rendering/DESIGN.md's
 *        "`deferred_capable_renderer`" section).
 */
#pragma once

#include "src/input/input_injector.hpp"
#include "src/math/rect.hpp"
#include "src/math/texture_filter.hpp"
#include "src/render/frame_capture.hpp"
#include "src/render/png_encode.hpp"
#include "src/render/video_settings.hpp"

#include <imgui.h>

#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <typeindex>
#include <typeinfo>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace bdg::genie {

/// @brief Opaque handle to a bound set of color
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
///        a backend may only assign a texture's `ImTextureID` once
///        it is first uploaded, while a texture updated every frame from
///        the moment it is created needs a handle that is stable before
///        that.
using gpu_dynamic_texture = void*;

/// @brief Thrown by a backend's `setup()` when this machine cannot run it (no
///        window, GPU device or GL context). `setup()` runs on the server's
///        render thread, where nothing catches it: the app's terminate
///        handler turns it into exit code 4 (docs/examples.md).
class renderer_unavailable : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

/// @brief How texture coordinates outside [0, 1] are resolved.
enum class texture_wrap : uint8_t { Clamp, Repeat };

/// @brief Pixel format of a render target (`gpu_pass_desc::format`) and of
///        the colour targets a pipeline draws into
///        (`gpu_pipeline_desc::target_format`). `RGBA16F` is the HDR format
///        of the post-processing chain (spec/34_post_processing/DESIGN.md
///        section 3.4); check `supports_target_format()` before using it.
enum class gpu_target_format : uint8_t { RGBA8, RGBA16F };

/// @brief Sampler state for one fragment-shader texture binding
///        (`gpu_shader_desc::samplers`).
struct gpu_sampler_state {
  texture_filter filter = texture_filter::Linear;
  texture_wrap wrap = texture_wrap::Clamp;
  /// `Linear` only: trilinear between the mipmaps. Otherwise the
  /// full-size image is sampled.
  bool mipmaps = false;
  bool operator==(const gpu_sampler_state&) const = default;
};

/// @brief One vertex attribute's shape within a `gpu_pipeline_desc`'s vertex
///        layout.
struct gpu_vertex_attr {
  /// `*_norm` attributes read as floats in [0, 1]; `uint1` as a `uint`.
  enum class format { float2, float3, float4, ushort2_norm, ubyte4_norm, uint1 } fmt;
  uint32_t offset = 0; ///< Byte offset within one vertex.
  /// The vertex stream: 0, or 1 for `quad_batch::second`.
  uint32_t buffer = 0;
  bool operator==(const gpu_vertex_attr&) const = default;
};

/// @brief One shader stage's bytecode and resource counts.
struct gpu_shader_desc {
  enum class shader_stage { vertex, fragment } stage = shader_stage::vertex;
  /// SPIR-V, for `sdl3_gpu_renderer` (spec/07_rendering/DESIGN.md's "Shaders"
  /// section).
  std::vector<uint8_t> bytecode;
  /// Desktop GLSL (`#version 330 core`) source, for `sdl3_gl_renderer`
  /// (spec/07_rendering/DESIGN.md's "`sdl3_gl_renderer`" section), which
  /// rewrites it to GLSL ES 3.00 for its GLES profile. A caller building one
  /// `gpu_pipeline_desc` for both backends (`geometry_pipeline_desc()`/
  /// `lighting_pipeline_desc()` in genie_ui_renderer.cpp) populates both
  /// `bytecode` and this; each backend's `create_gpu_pipeline()` reads only
  /// its own field.
  std::string glsl_desktop_source;
  std::string entry_point = "main";
  uint32_t sampler_count = 0;        ///< Bound textures this stage reads.
  uint32_t uniform_buffer_size = 0;  ///< Bytes; 0 if this stage has no uniform buffer.
  /// Per-binding sampler state (fragment stage). Binding `i` uses
  /// `samplers[i]` when present; bindings beyond the vector keep the default:
  /// the texture's registered `filter_of()` and clamp-to-edge.
  std::vector<gpu_sampler_state> samplers;
  /// `sdl3_gl_renderer` only: the sampler uniform names in binding order.
  /// Empty means the lighting pass's names (`albedo_tex`, `normal_tex`,
  /// `shadow_tex`, `facing_tex`, `occlusion_tex`, `sight_tex`), of which the
  /// geometry pass uses the first two.
  std::vector<std::string> glsl_sampler_names;
  /// `sdl3_gl_renderer` only: the uniform block bound to the uniform
  /// buffer. Empty means the lighting pass's `LightingUniforms`.
  std::string glsl_uniform_block;
  bool operator==(const gpu_shader_desc&) const = default;
};

/// @brief Blend state of a pipeline's color targets (the same on every target;
///        GLES 3.0 has no per-target blend functions).
///        `Over` is the geometry pass's coverage blend (see
///        `gpu_pipeline_desc::blend_mode`); `Max` keeps the larger of source
///        and destination per channel (shadow stamps accumulate without
///        double-darkening); `Erase` multiplies the destination by
///        `1 - src_alpha` in every channel (an opaque sprite hides the shadow
///        behind it). See spec/33_2d_shadows/DESIGN.md section 3.3.
enum class gpu_blend_mode : uint8_t { None, Over, Max, Erase };

/// @brief Describes a graphics pipeline to compile (or fetch from cache) via
///        `create_gpu_pipeline()`.
struct gpu_pipeline_desc {
  gpu_shader_desc vertex_shader;
  gpu_shader_desc fragment_shader;
  std::vector<gpu_vertex_attr> vertex_layout;
  uint32_t vertex_stride = 0;
  uint32_t second_stride = 0; ///< Of stream 1; 0 = the pipeline has one stream.
  int color_target_count = 1;
  /// Targets the fragment shader writes, from the first; 0 = all. The others
  /// are masked off (a sprite shader without the third G-buffer output).
  int written_color_targets = 0;
  /// How every color target is blended; one state for all of them, because
  /// GLES 3.0 has no per-target blend functions. `Over` is the geometry pass's
  /// coverage blend: colour `src * src_alpha + dst * (1 - src_alpha)`, alpha
  /// `src_alpha + dst_alpha * (1 - src_alpha)`. There is no depth test or depth
  /// attachment at all: overlap is decided by draw order
  /// (spec/28_unified_deferred_rendering/DESIGN.md 3.3).
  gpu_blend_mode blend_mode = gpu_blend_mode::None;
  /// Format of every colour target this pipeline draws into; must match
  /// the `gpu_pass_desc::format` of the passes it is used in.
  gpu_target_format target_format = gpu_target_format::RGBA8;
  /// @brief Every field: what a pipeline cache compares on a hash hit.
  bool operator==(const gpu_pipeline_desc&) const = default;
};

/// @brief Vertex data uploaded by `upload_geometry()`, valid until the
///        frame ends. Opaque; a null `buffer` is a failed or empty upload.
struct geometry_buffer {
  uintptr_t buffer = 0;
  uint32_t offset = 0;
  explicit operator bool() const { return buffer != 0; }
};

/// @brief A run of quads of uploaded geometry: four vertices each, drawn as
///        the triangles (0 1 2) and (0 2 3).
struct quad_batch {
  gpu_pipeline_id pipeline = nullptr;
  geometry_buffer vertices;
  geometry_buffer second; ///< Stream 1, for a pipeline with `second_stride`.
  uint32_t first_quad = 0;
  uint32_t quad_count = 0;
  /// Every sampler the pipeline declares, in order.
  std::span<const ImTextureID> textures;
  std::span<const uint8_t> uniforms; ///< The fragment uniform block, if any.
  /// The samplers of the first textures, instead of the ones registered for
  /// them. Shaders do `PixelArt` with a linear one.
  std::span<const gpu_sampler_state> samplers = {};
};

/// @brief How a texture is drawn where nothing else says so.
struct texture_sampling {
  texture_filter filter = texture_filter::Linear;
  /// Mipmaps the geometry pass may use below the full-size image: those small
  /// enough for the padding between an atlas's images. 0 for other textures.
  uint8_t mip_levels = 0;
};

/// Mipmaps made for a path texture, below its full-size image.
inline constexpr uint32_t kMaxMipLevels = 6;

/// @brief The mipmaps a @p width x @p height path texture gets.
constexpr uint32_t mip_levels_of(uint32_t width, uint32_t height) {
  uint32_t levels = 0;
  for (uint32_t side = width > height ? width : height; side > 1 && levels < kMaxMipLevels; side /= 2)
    ++levels;
  return levels;
}

/// @brief Bytes of a @p width x @p height RGBA8 path texture and its mipmaps.
constexpr uint64_t path_texture_bytes(uint32_t width, uint32_t height) {
  uint64_t bytes = 0;
  for (uint32_t level = 0; level <= mip_levels_of(width, height); ++level) {
    const uint64_t w = width >> level, h = height >> level;
    bytes += (w ? w : 1) * (h ? h : 1) * 4u;
  }
  return bytes;
}

/// @brief Describes the render targets a `begin_gpu_pass()` call should
///        bind: @p color_count simultaneous color attachments, all
///        @p width x @p height. No depth attachment.
struct gpu_pass_desc {
  int width = 0;
  int height = 0;
  int color_count = 1;
  /// Colour target format (all targets of the group).
  gpu_target_format format = gpu_target_format::RGBA8;
  /// 0: the group is cached by shape (size, count, format) and shared by
  /// every pass of that shape. Non-zero: a persistent group owned by this
  /// id alone, kept across frames (history, feedback, chain intermediates;
  /// spec/34_post_processing/DESIGN.md section 5.5), recreated only when its
  /// shape changes, freed by `release_gpu_targets()`.
  uint64_t target_id = 0;
  /// Distinguishes passes of the same shape that must not share targets
  /// (a pass that samples the previous pass's output, e.g. the shadow blur).
  int slot = 0;
};

/**
 * @brief Implemented by any genie renderer backend capable of a
 * multi-render-target GPU pass (`sdl3_gpu_renderer`, `sdl3_gl_renderer`).
 *
 * `render_viewport_deferred()` (`genie_ui_renderer.cpp`) `dynamic_cast`s the
 * `wish::imgui_renderer&` it's given to this interface and treats a null
 * result as "this backend can't do deferred rendering" -- a
 * safe no-op.
 *
 * This is genie's own extension seam for a renderer backend: a new backend
 * implements this same interface, with no change to wish. Nothing here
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
class deferred_capable_renderer;

/// @brief The last write time of @p file, or the clock's minimum if it has
///        none (missing, or inside a package).
inline std::filesystem::file_time_type write_time_of(const std::filesystem::path& file) {
  std::error_code ec;
  const auto time = std::filesystem::last_write_time(file, ec);
  return ec ? std::filesystem::file_time_type::min() : time;
}

struct cursor_image;

class deferred_capable_renderer {
 public:
  virtual ~deferred_capable_renderer() = default;

  /**
   * @brief State a caller keeps for this renderer between frames: one object
   *        per type @p T, default-constructed on first use and destroyed with
   *        the renderer (after the backend, so it must not call into it).
   *        Render thread only.
   */
  template <class T>
  T& state() {
    std::shared_ptr<void>& slot = states_[std::type_index(typeid(T))];
    if (!slot)
      slot = std::make_shared<T>();
    return *static_cast<T*>(slot.get());
  }

  /// @brief Synthetic input this window plays (MCP `send_input`). Set once;
  ///        thread-safe.
  const std::shared_ptr<input_injector>& injected_input() const { return injected_input_; }

  // ── Window (spec/44_game_ui section 8.2) ─────────────────────────────────

  /// @brief Apply the player's video settings to the window (fullscreen,
  ///        vsync, windowed size, fullscreen mode). Backends without a
  ///        window ignore it.
  virtual void apply_video_request(const video_request& /*request*/) {}
  /// @brief Show @p cursor as the mouse cursor in this frame, instead of the
  ///        one Dear ImGui chooses (spec/12_input "Mouse cursors"). Backends
  ///        without a window ignore it.
  virtual void show_cursor(const cursor_image& /*cursor*/) {}
  /// @brief The window display's fullscreen modes, largest first (empty
  ///        without a window).
  virtual std::vector<display_mode> display_modes() const { return {}; }
  /// @brief The window's safe area (notches, TV overscan) in window
  ///        coordinates: x, y, width, height; nullopt without a window.
  virtual std::optional<std::array<int, 4>> window_safe_area() const { return std::nullopt; }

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
  ///        A pipeline that fails to compile is null (`sdl3_gpu_renderer`)
  ///        or throws `std::runtime_error` with the compiler log
  ///        (`sdl3_gl_renderer`); callers that accept user shaders handle
  ///        both (spec/34_post_processing/DESIGN.md goal 5).
  virtual gpu_pipeline_id create_gpu_pipeline(const gpu_pipeline_desc& desc) = 0;

  /// @brief Whether pipelines are built from
  ///        `gpu_shader_desc::glsl_desktop_source` rather than `bytecode`: a
  ///        sprite shader without GLSL does not run here.
  virtual bool uses_glsl() const { return false; }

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

  /// @brief Uploads vertex data for draw_quads(); one upload serves many
  ///        draws. Valid until the frame ends.
  virtual geometry_buffer upload_geometry(std::span<const std::byte> vertices) = 0;

  /// @brief Draws @p batch into the current pass, with the backend's shared
  ///        quad index buffer (32-bit, so a batch has no size limit).
  virtual void draw_quads(const quad_batch& batch) = 0;

  /**
   * @brief Restricts the next draw_gpu() and draw_quads() calls of the current pass to the
   *        clip-space rectangle @p clip (x and y in [-1, 1], the space
   *        vertex positions are written in; y = -1 is the target's first
   *        row on every backend), or lifts the
   *        restriction with `std::nullopt` (UI masks,
   *        spec/44_game_ui/DESIGN.md section 9.3). Each backend maps it to
   *        target pixels exactly as it maps vertices, so a scissor follows
   *        any internal resolution. Every begin_gpu_pass() starts
   *        unrestricted. The default implementation ignores the call.
   */
  virtual void set_gpu_scissor(const std::optional<rect>& clip) { (void)clip; }

  /// @brief Exposes color attachment @p color_index of a prior
  ///        `begin_gpu_pass()`'s @p targets as an ordinary `ImTextureID`,
  ///        unifying with `get_or_load_texture()`'s texture-handle space --
  ///        so a later pass (the lighting pass reading the geometry pass's
  ///        G-buffer) or the final `ImGui::Image()`-style composite never
  ///        needs a second texture-id type.
  virtual ImTextureID gpu_target_texture(gpu_target_group targets, int color_index) = 0;

  /// @brief Frees the persistent target group created for
  ///        `gpu_pass_desc::target_id` @p target_id. No-op for an unknown
  ///        id. Must not be called while that group's pass is open.
  virtual void release_gpu_targets(uint64_t target_id) = 0;

  /**
   * @brief Whether render targets of @p format can be created and sampled.
   *        `RGBA8` is always supported; `RGBA16F` needs float colour
   *        targets (GLES 3.0: `EXT_color_buffer_float`). Also `false` after
   *        `force_rgba8_targets(true)` (tests of the HDR fallback).
   */
  bool supports_target_format(gpu_target_format format) const {
    if (format == gpu_target_format::RGBA8)
      return true;
    return !force_rgba8_ && backend_supports_target_format(format);
  }

  /// @brief Test hook: report only `RGBA8` as supported.
  void force_rgba8_targets(bool force) { force_rgba8_ = force; }

  /**
   * @brief Reads color attachment @p color_index of a prior `begin_gpu_pass()`
   *        back to the CPU (offscreen rendering, e.g. asset thumbnails).
   *
   * Must be called after the pass has ended (`end_gpu_pass()`) and before the
   * frame is presented, on the render thread. Blocks until the GPU finishes,
   * so callers budget it (one small readback per frame). Does not touch the
   * window's swapchain.
   *
   * @param[out] rgba  Tightly packed RGBA8, `width * height * 4` bytes, top
   *                   row first (the same orientation `ImGui::Image` shows).
   * @return `false` (with @p rgba empty) if unsupported or the readback failed.
   */
  virtual bool read_gpu_target(gpu_target_group targets, int color_index, std::vector<uint8_t>& rgba) {
    (void)targets;
    (void)color_index;
    rgba.clear();
    return false;
  }

  /// @brief Returns a cached 1x1 solid-color texture for color
  ///        @p r/@p g/@p b/@p a (each 0-255), creating it on first request.
  ///        Used for the geometry pass's placeholder normal texture when an
  ///        atlas has no normal pages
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

  // ── preloading (spec/35_async_loading) ───────────────────────────────────

  /// @brief Whether `get_or_load_texture()` already holds @p src.
  virtual bool has_cached_texture(const std::string& src) const {
    (void)src;
    return false;
  }

  /**
   * @brief Drop the cached texture of @p src if its file was written since it
   *        was loaded (a rebake), so the next `get_or_load_texture()` reads
   *        it again. Its handle becomes invalid: call before drawing with it.
   *        Render thread only.
   */
  virtual void release_stale_texture(const std::string& src) {
    (void)src;
  }

  // ── releasing idle textures (spec/66 AST-2) ───────────────────────────────

  /**
   * @brief Release the path textures that no draw used for @p idle_seconds,
   *        nor in the last presented frame.
   *
   * Call between frames, before anything is resolved: a released handle is
   * invalid. `texture_epoch()` then changes, and whoever caches handles of
   * `get_or_load_texture()` must ask again. A released image that is used
   * again is loaded again (`texture_streamer`).
   *
   * @param keep  Asked only when something is idle: the paths to keep
   *              whatever their age (what the loaded scenes list). A kept
   *              texture is looked at again after another @p idle_seconds.
   * @return How many textures were released.
   */
  size_t release_idle_textures(
      double idle_seconds, const std::function<std::unordered_set<std::string>()>& keep = {}) {
    const auto now = std::chrono::steady_clock::now();
    const uint64_t frame = frames_presented();
    std::vector<std::string> idle;
    for (const auto& [id, use] : texture_uses_)
      if (use.frame + 2 <= frame && std::chrono::duration<double>(now - use.time).count() >= idle_seconds)
        idle.push_back(use.src);
    if (idle.empty())
      return 0;
    const std::unordered_set<std::string> kept = keep ? keep() : std::unordered_set<std::string>{};
    size_t released = 0;
    for (const std::string& src : idle) {
      if (kept.count(src)) {
        for (auto& [id, use] : texture_uses_)
          if (use.src == src)
            use = {src, frame, now};
        continue;
      }
      release_texture(src);
      ++released;
    }
    return released;
  }

  /// @brief Changes whenever a path texture is released (idle, or rebaked).
  uint64_t texture_epoch() const {
    return texture_epoch_;
  }

  /**
   * @brief Upload rows [@p first_row, @p first_row + @p rows) of an image
   *        decoded elsewhere into `get_or_load_texture()`'s cache.
   *
   * Call with @p first_row 0 first and continue in order; the texture is
   * cached under @p src when the last row arrives. No-op once @p src is
   * cached. Render thread only.
   * @param rgba  The whole image, tightly packed RGBA8.
   */
  virtual void upload_texture_rows(
      const std::string& src, int width, int height, const uint8_t* rgba, int first_row, int rows) {
    (void)src, (void)width, (void)height, (void)rgba, (void)first_row, (void)rows;
  }

  /// @brief Overwrites @p tex's entire contents with @p rgba_pixels
  ///        (tightly packed, `width * height * 4` bytes, in the dimensions
  ///        passed to `create_dynamic_texture()`).
  virtual void update_dynamic_texture(gpu_dynamic_texture tex, const uint8_t* rgba_pixels) = 0;

  /// @brief The same for rows [@p first_row, @p first_row + @p rows) only.
  /// @param rgba_pixels  The whole image, as for `update_dynamic_texture()`.
  virtual void update_dynamic_texture_rows(
      gpu_dynamic_texture tex, const uint8_t* rgba_pixels, int first_row, int rows) {
    (void)first_row, (void)rows;
    update_dynamic_texture(tex, rgba_pixels);
  }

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
   * @brief Sets how @p tex is sampled where neither the project, the layer
   *        nor the component says (spec/73_texture_filtering/DESIGN.md), and the
   *        mipmaps it may use anywhere. Atlas pages register their `.meta`'s
   *        `"filter"` and `"mipmaps"` once resolved; other textures are
   *        `Linear` without mipmaps. Passes that only read coverage (shadow
   *        stamps, masks) take the texels themselves unless this is `Linear`.
   *        Render thread only.
   */
  void set_texture_filter(ImTextureID tex, texture_filter filter, uint8_t mip_levels = 0) {
    if (filter == texture_filter::Linear && mip_levels == 0)
      sampling_.erase(tex);
    else
      sampling_[tex] = {filter, mip_levels};
  }

  /// @brief What `set_texture_filter()` registered for @p tex.
  texture_sampling sampling_of(ImTextureID tex) const {
    const auto it = sampling_.find(tex);
    return it != sampling_.end() ? it->second : texture_sampling{};
  }

  /**
   * @brief The sampler backends bind for @p tex at binding @p index: the
   *        pipeline's (`gpu_shader_desc::samplers`), else @p batch's
   *        (`quad_batch::samplers`), else as registered.
   */
  gpu_sampler_state sampler_state_for(const std::vector<gpu_sampler_state>& overrides, size_t index,
      ImTextureID tex, const quad_batch* batch) const {
    if (index < overrides.size())
      return overrides[index];
    if (batch && index < batch->samplers.size())
      return batch->samplers[index];
    return {filter_of(tex) == texture_filter::Linear ? texture_filter::Linear : texture_filter::Nearest};
  }

  /// @brief The filter registered for @p tex via `set_texture_filter()`
  ///        (`Linear` if none). Render thread only.
  texture_filter filter_of(ImTextureID tex) const {
    return sampling_of(tex).filter;
  }

  // ── Application control (spec/26_genie_app_and_demos section 3.2) ───────

  /// @brief Ask the render loop to stop, as closing the window does: the
  ///        backend's `should_quit()` turns true. Any thread.
  void request_close() { close_requested_.store(true, std::memory_order_release); }

  /// @brief Whether `request_close()` was called. Any thread.
  bool close_requested() const { return close_requested_.load(std::memory_order_acquire); }

  /// @brief When true, the window's close button no longer quits; it is
  ///        reported by `consume_window_close()` instead. Any thread.
  void set_confirm_close(bool confirm) { confirm_close_.store(confirm, std::memory_order_release); }

  /// @brief Whether the window was asked to close (with set_confirm_close())
  ///        since the last call. Any thread.
  bool consume_window_close() { return window_close_.exchange(false, std::memory_order_acq_rel); }

  /// @brief Frames this backend has finished (`end_frame()` calls) since
  ///        construction -- what `--exit_after_frames` counts. Any thread.
  uint64_t frames_presented() const { return frames_presented_.load(std::memory_order_acquire); }

  // ── Frame capture (frame_capture.hpp) ────────────────────────────────────

  /// @brief Call @p fn with the next frame the window draws. Any thread.
  void request_frame_capture(frame_capture_fn fn) {
    std::lock_guard<std::mutex> lock{capture_mutex_};
    captures_.push_back(std::move(fn));
  }

  /// @brief The next frame as a PNG file; empty bytes when the readback
  ///        failed. Any thread.
  std::future<std::vector<uint8_t>> capture_png() {
    auto promise = std::make_shared<std::promise<std::vector<uint8_t>>>();
    auto future = promise->get_future();
    request_frame_capture([promise](const frame_capture& f) {
      promise->set_value(f.rgba.empty() ? std::vector<uint8_t>{}
              : encode_png_rgba(f.rgba.data(), static_cast<int>(f.width), static_cast<int>(f.height),
                    static_cast<int>(f.width) * 4));
    });
    return future;
  }

  /// @brief Record where @p view was drawn in the frame being built. Render
  ///        thread only.
  void mark_view_region(captured_view view, const view_region& region) {
    auto& slot = view == captured_view::scene ? scene_region_ : game_region_;
    slot = {frames_presented(), region};
  }

 protected:
  /// @brief Whether someone is waiting for this frame. Render thread only.
  bool frame_capture_wanted() const {
    std::lock_guard<std::mutex> lock{capture_mutex_};
    return !captures_.empty();
  }

  /**
   * @brief Hand the frame just drawn to every waiting caller. Backends call
   *        it from `end_frame()`, after `count_presented_frame()`.
   * @param rgba Top-down RGBA8888 of @p width x @p height; empty on failure.
   *             The window's alpha is not meaningful and is made opaque.
   */
  void complete_frame_captures(uint32_t width, uint32_t height, std::vector<uint8_t> rgba) {
    std::vector<frame_capture_fn> waiting;
    {
      std::lock_guard<std::mutex> lock{capture_mutex_};
      waiting.swap(captures_);
    }
    if (waiting.empty())
      return;
    for (size_t i = 3; i < rgba.size(); i += 4)
      rgba[i] = 255;
    frame_capture frame{width, height, std::move(rgba), {}, {}};
    // Only views drawn in this frame: a hidden tab keeps an older mark.
    if (scene_region_ && scene_region_->first + 1 == frames_presented())
      frame.scene = scene_region_->second;
    if (game_region_ && game_region_->first + 1 == frames_presented())
      frame.game = game_region_->second;
    for (auto& fn : waiting)
      fn(frame);
  }

  /// @brief Backend capability behind `supports_target_format()`.
  virtual bool backend_supports_target_format(gpu_target_format format) const = 0;

  /// @brief Backends call this once per `end_frame()`.
  void count_presented_frame() { frames_presented_.fetch_add(1, std::memory_order_acq_rel); }

 protected:
  /// @brief Drop the cached texture of @p src. Backends call
  ///        `note_texture_released()` with its handle.
  virtual void release_texture(const std::string& src) {
    (void)src;
  }

  /// @brief Backends report every path texture they cache,
  void note_texture(ImTextureID id, const std::string& src) {
    if (id)
      texture_uses_[id] = {src, frames_presented(), std::chrono::steady_clock::now()};
  }

  /// every use of one (a lookup or a draw; other handles are ignored),
  void note_texture_used(ImTextureID id) {
    if (const auto it = texture_uses_.find(id); it != texture_uses_.end()) {
      it->second.frame = frames_presented();
      it->second.time = std::chrono::steady_clock::now();
    }
  }

  /// the textures ImGui draws,
  void note_textures_used(const ImDrawData& draw_data) {
    for (const ImDrawList* list : draw_data.CmdLists)
      for (const ImDrawCmd& cmd : list->CmdBuffer)
        if (!cmd.TexRef._TexData)
          note_texture_used(cmd.TexRef._TexID);
  }

  /// and every release.
  void note_texture_released(ImTextureID id) {
    if (texture_uses_.erase(id))
      ++texture_epoch_;
  }

  /// @brief The backend saw its window's close button. @return true to quit
  ///        now, false when the host will ask first.
  bool on_window_close() {
    if (!confirm_close_.load(std::memory_order_acquire))
      return true;
    window_close_.store(true, std::memory_order_release);
    return false;
  }

 private:
  std::unordered_map<std::type_index, std::shared_ptr<void>> states_;
  std::shared_ptr<input_injector> injected_input_ = std::make_shared<input_injector>(); ///< `state()`.
  std::atomic<bool> close_requested_{false};
  std::atomic<bool> confirm_close_{false};
  std::atomic<bool> window_close_{false};
  std::atomic<uint64_t> frames_presented_{0};
  mutable std::mutex capture_mutex_;
  std::vector<frame_capture_fn> captures_;
  /// (frame it was drawn in, region); render thread only.
  std::optional<std::pair<uint64_t, view_region>> scene_region_;
  std::optional<std::pair<uint64_t, view_region>> game_region_;
  bool force_rgba8_ = false;
  std::unordered_map<ImTextureID, texture_sampling> sampling_;
  struct texture_use {
    std::string src;
    uint64_t frame = 0; ///< `frames_presented()` at the last use.
    std::chrono::steady_clock::time_point time;
  };
  std::unordered_map<ImTextureID, texture_use> texture_uses_;
  uint64_t texture_epoch_ = 0;
};

} // namespace bdg::genie
