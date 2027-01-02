// MIT License © 2026 Binary Dice Games
/**
 * @file geometry_batch.hpp
 * @brief The geometry pass vertex, and `frame_builder`: the quads of one frame
 *        in draw order as runs that each become one draw call
 *        (spec/28_unified_deferred_rendering/DESIGN.md).
 */
#pragma once

#include "src/math/slice_cut.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/math/color.hpp"
#include "src/math/rect.hpp"
#include "src/math/transform2d.hpp"
#include "src/math/vec3.hpp"
#include "src/math/view_2d.hpp"
#include "src/render/deferred_renderer.hpp"
#include "src/render/fullscreen_quad.hpp"

#include <imgui.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <unordered_set>
#include <vector>

#if defined(GENIE_SDL3_GPU_ENABLED) || defined(GENIE_SDL3_GL_ENABLED)

namespace bdg::genie {
class cull_volume_set;
class tilemap_component;
} // namespace bdg::genie

namespace bdg::genie::viewport {

inline constexpr int kMaxLights = 16;

/// Samplers of the built-in geometry shader: the textures one run can hold.
inline constexpr int kTextureSlots = 16;

/// Text styles one run can hold (the built-in shader's uniform table).
inline constexpr int kTextStyles = 64;

// Deferred geometry pass vertex (spec/28_unified_deferred_rendering/DESIGN.md
// section 3.2): clip-space (NDC) position, texture uv, emissive and an RGBA
// tint (the mesh colour, or a particle's colour). There
// is no depth: draw order decides overlap.
struct geometry_vertex {
  float x, y;
  float u, v;
  float emissive; // 0 = lit, 1 = unlit albedo (geometry pass writes normal.a = 1 - emissive)
  float r, g, b, a;
  // Upright sprites and raised surfaces (zero for tiles, particles and flat
  // decals on the ground): height above the ground (level 0) under it in
  // reference-plane units, and the upright flag.
  float height = 0.0f;
  float upright = 0.0f;
  // Multiplied into the normal map's x and y: -1 for a mirrored tile.
  float normal_x = 1.0f;
  float normal_y = 1.0f;
  // Clip-space w: 1 except for ground-perspective flat quads, where it is the
  // depth factor so the GPU interpolates uv perspective-correctly (spec/49
  // DESIGN 3.5). x and y stay NDC; the vertex shader multiplies them by w.
  float w = 1.0f;
};

/// @brief `geometry_vertex::upright` of a block's face is this plus its
///        `facing_code()`.
inline constexpr float kFacingBase = 8.0f;

/// @brief `geometry_vertex::upright` of a surface lying flat at `height` above
///        level 0: a raised floor, a ramp, a block's top. The lighting pass
///        lights it over its own ground point (spec/54_tilemap_levels 3.6).
inline constexpr float kRaisedFlat = 5.0f;

/// @brief Which way a face of a block looks, for the lighting pass: its azimuth
///        in 64 steps (0 down the screen, turning to its right), plus 64 for a
///        slope, which lights behind it darken half as much
///        (spec/71_block_shapes DESIGN 5.1). Nothing for a top.
/// @param normal  Unit length, in view space: x right, y down the screen, z up.
std::optional<int> facing_code(vec3 normal);

/// @brief The vertex the GPU reads, 32 bytes: `geometry_vertex` with its small
///        fields packed (geometry.vert.glsl decodes it).
struct packed_vertex {
  float x, y, w;
  uint16_t u, v;    ///< steps of 1/32768
  uint8_t r, g, b, a; ///< unorm, times the scale in `data1`
  uint32_t data0;   ///< height (16) | emissive (8) | albedo slot (4) | normal slot (4)
  /// Upright kind, text, flat normal, normal signs and turn, text style or
  /// pixel art, tint scale, offset.
  uint32_t data1;
  uint8_t haze[4] = {}; ///< The layer's haze: color and, in the last, how much.
};

/// @brief The second stream of the aux pass (aux_pass.vert.glsl).
struct aux_vertex {
  float vx, vy;      ///< velocity, pixels per frame (screen y down)
  float depth;       ///< layer camera distance mapped to 0..1
  uint8_t mr, mg, mb, ma; ///< mask channels
};

/// @brief What a packed vertex says about the textures of its quad.
struct vertex_material {
  uint32_t albedo_slot = 0;
  uint32_t normal_slot = 1;
  bool flat_normal = false; ///< No normal map: `normal_slot` is unused.
  bool text = false;        ///< A glyph: `albedo_slot` is its page.
  uint32_t style = 0;       ///< Index into the run's text styles.
  bool pixel_art = false;   ///< `texture_filter::PixelArt`; never of a glyph.
};

packed_vertex pack_vertex(const geometry_vertex& v, const vertex_material& material = {});

/// @brief The vertex and material @p v stands for, to packing precision
///        (tests and recording renderers).
geometry_vertex unpack_vertex(const packed_vertex& v, vertex_material* material = nullptr);

/// @brief The uniform block of the built-in geometry shader: the styles of a
///        run's glyphs.
struct geometry_uniforms {
  float outline_color[kTextStyles][4];
  float text_params[kTextStyles][4]; ///< x: 1 = distances, y: outline width.
};

/// @brief How a text_component's glyphs are drawn.
struct text_style {
  float outline_color[4] = {0.0f, 0.0f, 0.0f, 1.0f};
  float sdf = 0.0f;           ///< 1: the glyph page holds distances.
  float outline_width = 0.0f; ///< In SDF alpha units.
  float pad[2] = {};
  bool operator==(const text_style&) const = default;
};

/// @brief A sprite shader's own draw state. The spans must live until the
///        append_quad() calls that use it return.
struct sprite_program {
  gpu_pipeline_id pipeline = nullptr;
  std::span<const ImTextureID> textures; ///< Albedo, normal, then its own.
  std::span<const uint8_t> uniforms;
};

/// @brief What one quad is drawn with.
struct quad_material {
  ImTextureID albedo{};                    ///< The glyph page for text.
  ImTextureID normal{};                    ///< Null: a flat normal.
  const sprite_program* program = nullptr; ///< Its textures replace the two above.
  const text_style* text = nullptr;        ///< Set for a glyph quad.
};

/// @brief One draw call: consecutive quads whose textures fit one table and
///        whose other state is equal. Ranges index the owning `geometry_list`.
struct geometry_run {
  gpu_pipeline_id pipeline = nullptr;
  uint32_t first_quad = 0, quad_count = 0;
  uint32_t first_texture = 0, texture_count = 0;
  uint32_t first_uniform = 0, uniform_size = 0; ///< A sprite shader's block.
  uint32_t first_style = 0, style_count = 0;    ///< Built-in runs' text styles.
  int32_t scissor = -1; ///< Index into `geometry_list::scissors`; -1 none.
  bool builtin = true;  ///< Drawn by the built-in shader and its 16 samplers.
};

/// @brief The quads of one G-buffer pass, in draw order. Cleared, not freed,
///        between frames, so a frame like the last one allocates nothing.
struct geometry_list {
  std::vector<packed_vertex> vertices; ///< Four per quad.
  std::vector<aux_vertex> aux;         ///< Parallel to `vertices`; empty without aux data.
  std::vector<geometry_run> runs;
  std::vector<ImTextureID> textures;
  /// Parallel to `textures`. A texture drawn with two samplers is in a run's
  /// table twice.
  std::vector<gpu_sampler_state> samplers;
  std::vector<uint8_t> uniforms;
  std::vector<text_style> styles;
  std::vector<rect> scissors; ///< Clip-space (UI masks, spec/44_game_ui section 9.3).
  ImTextureID fill{};         ///< Bound to the samplers a built-in run leaves free.

  void clear();
  /// @brief Whether there are runs, all built-in, and every quad is fully
  ///        emissive: the albedo target then already is the lit image
  ///        (spec/66 GPU-5). A sprite shader's runs write their own
  ///        emissive, so they never count.
  bool unlit() const;
  std::span<const ImTextureID> textures_of(const geometry_run& run) const {
    return std::span(textures).subspan(run.first_texture, run.texture_count);
  }
  std::span<const gpu_sampler_state> samplers_of(const geometry_run& run) const {
    return std::span(samplers).subspan(run.first_texture, run.texture_count);
  }
  std::span<const uint8_t> uniforms_of(const geometry_run& run) const {
    return std::span(uniforms).subspan(run.first_uniform, run.uniform_size);
  }
  std::span<const text_style> styles_of(const geometry_run& run) const {
    return std::span(styles).subspan(run.first_style, run.style_count);
  }
  std::optional<rect> scissor_of(const geometry_run& run) const {
    return run.scissor < 0 ? std::nullopt : std::optional<rect>(scissors[static_cast<size_t>(run.scissor)]);
  }
};

/// What the post-processing aux data of the current cell is made from.
struct aux_recorder {
  bool track_motion = false; ///< Velocity (only the motion input needs it).
  view_2d lv;                ///< The cell's layer view now ...
  view_2d lv_prev;           ///< ... and last frame (previous camera).
  bool has_prev = false;
  bool object_moved = false;
  transform2d now_to_prev; ///< Maps this frame's world positions to last frame's.
  float depth = 1.0f;
  color3 mask{0.0f, 0.0f, 0.0f};
};

/// What the geometry walk gathers while the performance monitor collects.
struct draw_stats {
  size_t quads = 0;
  double overdraw = 0.0; ///< summed quad area / view area
  std::unordered_set<uint64_t> textures;
};

/// @brief The map whose tile edges are drawn, while a Scene view draws it
///        (`editor_manager::show_tile_edges()`).
struct tile_edge_overlay {
  const tilemap_component* map = nullptr; ///< Null: no edges.
  ImTextureID white{};
};

/**
 * @brief The draw state of one Viewport's geometry walk, and the geometry it
 *        produces: `main`, and `overlay` for the layers drawn after
 *        post-processing (spec/34_post_processing/DESIGN.md section 3.9).
 *
 * The walk sets the current cell's state (clip, fade, aux data) and every
 * emitter appends through append_quad(). Batching never changes what is drawn
 * or in which order, only how many draw calls it takes.
 */
class frame_builder {
 public:
  geometry_list main;
  geometry_list overlay;

  aux_recorder aux;                ///< Read by append_quad() while aux data is on.
  draw_stats* stats = nullptr;     ///< Gathered into while set.
  std::optional<slice_cut> cut;    ///< Set while a Scene view slices the grid.
  /// The cull volumes of the layer being drawn (spec/67_cull_volumes), for
  /// the faces of maps; objects fade through set_fade(). Null: none.
  const cull_volume_set* volumes = nullptr;
  tile_edge_overlay edges;         ///< Set while a Scene view draws tile edges.
  /// Solid block faces are shaded by a fixed light of their own: no light of
  /// the scene but an ambient one shades them (spec/71_block_shapes 5.2).
  bool form_shading = false;
  /// The map shown in solid colors, without tiles or lights: the editor's
  /// Blocks mode (spec/71_block_shapes 7). Null: none.
  const tilemap_component* solid_map = nullptr;
  /// Height of the object being drawn, in world units: added to that of every
  /// quad, so that the lighting pass finds the ground under it.
  float raise = 0.0f;

  /// @brief Starts a frame: empties both lists (keeping their storage) and
  ///        resets the state.
  /// @param geometry      The built-in geometry pipeline.
  /// @param white         Bound to samplers a run leaves free.
  /// @param texture_slots Textures a built-in run may hold ("render.batch_textures",
  ///        at most `kTextureSlots`); 1 or less: one albedo and normal pair.
  /// @param textures      Says how each texture is sampled
  ///        (`set_texture_filter()`); null: linear, without mipmaps.
  void begin(gpu_pipeline_id geometry, ImTextureID white, int texture_slots = kTextureSlots,
      const deferred_capable_renderer* textures = nullptr);

  /// @brief The white texture given to begin().
  ImTextureID white() const { return white_; }

  /// @brief Quads go to `overlay` (which has no aux data) or to `main`.
  void set_overlay(bool on) { current_ = on ? &overlay : &main; }
  /// @brief Record aux data for `main`'s quads from here on.
  void record_aux(bool on) { record_aux_ = on; }
  bool recording_aux() const { return record_aux_ && current_ == &main; }
  /// @brief The clip-space scissor of the cells appended from here on.
  void set_clip(const std::optional<rect>& clip) { clip_ = clip; }
  /// @brief Fade of the object being appended while sight tracking hides it
  ///        (spec/52_visibility/DESIGN.md 3.4).
  void set_fade(float alpha) { fade_ = alpha; }

  /// @brief The color the quads appended from here on are mixed towards, by
  ///        its alpha: `layer::haze()`.
  void set_haze(const color4& haze) { haze_ = haze; }

  /// @brief How the quads appended from here on are sampled; none: as their
  ///        albedo texture is registered. Glyphs are not affected.
  void set_filter(std::optional<texture_filter> filter) { filter_ = filter; }

  /// @brief Appends one quad, extending the last run of the current list when
  ///        its state matches.
  void append_quad(const quad_material& material, const geometry_vertex (&source)[4]);

  /// @brief The four vertices passed to the last append_quad(), after the fade.
  const geometry_vertex* last_quad() const { return last_; }

 private:
  geometry_run& run_for(const quad_material& material, vertex_material& slots);
  gpu_sampler_state sampling_for(ImTextureID albedo, bool text);

  geometry_list* current_ = &main;
  gpu_pipeline_id geometry_pipeline_ = nullptr;
  ImTextureID white_{};
  int texture_slots_ = kTextureSlots;
  geometry_vertex last_[4] = {};
  std::optional<rect> clip_;
  float fade_ = 1.0f;
  color4 haze_;
  std::optional<texture_filter> filter_;
  const deferred_capable_renderer* textures_ = nullptr;
  /// The last answer of sampling_for(), before `filter_`.
  ImTextureID sampled_{};
  gpu_sampler_state sampling_;
  bool record_aux_ = false;
};

/// @brief Uploads @p list once and draws its runs in order, setting the
///        scissor when it changes; leaves the pass unrestricted.
/// @return The uploaded vertices, for draw_aux_geometry().
geometry_buffer draw_geometry(deferred_capable_renderer& gpu, const geometry_list& list);

/// @brief Draws @p list's aux data with @p pipeline: the same runs over
///        @p vertices (from draw_geometry()) plus the aux stream.
/// @return The draw calls issued.
size_t draw_aux_geometry(deferred_capable_renderer& gpu, gpu_pipeline_id pipeline, const geometry_list& list,
    geometry_buffer vertices);

} // namespace bdg::genie::viewport

#endif
