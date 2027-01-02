// MIT License © 2026 Binary Dice Games
/**
 * @file viewport_pipelines.hpp
 * @brief The pipelines and uniform blocks of the Viewport passes.
 */
#pragma once

#include "src/imgui/viewport_common.hpp"
#include "src/render/geometry_batch.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/assets/shader_asset.hpp"
#include "src/imgui/sight_pass.hpp"
#include "src/render/deferred_renderer.hpp"
#include "src/server/genie_context.hpp"

#include <imgui.h>

#include <cstdint>
#include <vector>

#if defined(GENIE_SDL3_GPU_ENABLED) || defined(GENIE_SDL3_GL_ENABLED)

namespace bdg::genie::viewport {

using namespace bdg::bison;
namespace wish = bdg::wish;

// Mirrors lighting.frag.glsl's `gpu_light` struct field-for-field. Packed as
// four 16-byte (4-float) groups throughout so std140 uniform-block layout
// rules can't introduce implicit padding surprises -- verify against the
// actual shader compiler once buildable (see lighting.frag.glsl's note).
struct gpu_light_uniform {
  float pos_x, pos_y, pos_z, _pad0;
  float dir_x, dir_y, _pad1, _pad2; // _pad1 = sin(elevation) (Directional)
  float color_r, color_g, color_b, intensity;
  float range;
  int32_t light_type; // 0 = Point, 1 = Directional, 2 = Ambient
  /// Point spot cone: 1 + cos(half outer angle), 1 + cos(half inner angle).
  /// {0, 0} (also a zeroed struct) is a full circle. The cone's forward
  /// direction is dir_x/dir_y and the inner radius is _pad1.
  float cone_outer, cone_inner;
  /// Occlusion (spec/50_light_occlusion/DESIGN.md 3.4): `occ_row` is the
  /// map row + 1 (0, as in a zeroed struct, means the light is not occluded),
  /// then the strength, the source radius and the reach the row's distances
  /// are normalised by.
  float occ_row, occ_strength, occ_softness, occ_reach;
  /// Directional rows: the frame's origin and the unit travel direction. A
  /// Point light: the height of the floor it stands on in `occ_origin_x`.
  float occ_origin_x, occ_origin_y, occ_travel_x, occ_travel_y;
  /// Directional rows: the lateral extent covered.
  float occ_s_min, occ_s_max, _occ_pad0, _occ_pad1;
};

struct gpu_lighting_uniforms {
  float camera_x, camera_y, camera_zoom, camera_perspective;
  float viewport_width, viewport_height;
  float debug_view; ///< 1: output the decoded normals ("Normal Buffer"); 2: lighting only (white albedo); 3: the shadow mask.
  float occlusion_bias; ///< Spec 50: world units a point on a solid's far edge may exceed its exit.
  int32_t light_count;
  int32_t occlusion_samples; ///< Row length of the occlusion map.
  int32_t occlusion_taps;    ///< Soft-edge filter taps (1, 5 or 13).
  int32_t _count_pad;
  float ground_squash; ///< `view_2d::ground_squash()` (spec/61_isometric_view).
  float ground_lift;   ///< `view_2d::lift`: minus the camera's height; 0 from the side.
  float ground_lean;   ///< `view_2d::lean`.
  float backlight;     ///< `render.backlight_strength`.
  gpu_light_uniform lights[kMaxLights];
  gpu_sight_uniforms sight; ///< Spec 52: the third output.
};

/// @brief Declares the `kTextureSlots` samplers of texture_slots.glsl in
///        @p shader.
void texture_table(gpu_shader_desc& shader);

// Populates whichever of gpu_shader_desc::bytecode (SPIR-V, sdl3_gpu_renderer)
// / glsl_desktop_source (sdl3_gl_renderer) each enabled GPU backend needs, so
// this one function serves every backend without render_viewport_deferred()
// itself needing to know which concrete backend is active.
gpu_pipeline_desc geometry_pipeline_desc();

/// @brief Seconds since this process's first deferred-mode frame -- the
///        value bound to a `Time`-usage shader parameter. A plain
///        monotonic clock, not scene/simulation time (genie has no single
///        authoritative "scene clock" elsewhere to reuse instead).
float current_time_seconds();

/// @brief `geometry_pipeline_desc()`, with its fragment stage swapped for
///        @p shader's SPIR-V and GLSL (if non-null). A complete `#version`
///        shader (spec/63_shader_thumbnails section 3.1) has no GLSL: its
///        GL fields keep the built-in values, see `runs_on()`.
///        `nullptr` (no shader assigned/resolved) returns the untouched
///        built-in pipeline -- zero behavior change from before this
///        feature existed.
gpu_pipeline_desc surface_geometry_pipeline_desc(shader_asset* shader);

/// @brief Whether @p shader has a form @p gpu can run.
bool runs_on(const shader_asset& shader, const deferred_capable_renderer& gpu);

/// @brief Packs @p shader's declared `"params"` list into a std140-layout
///        byte buffer for `draw_gpu()`'s geometry-pass fragment uniform
///        data. `Custom`-usage slots read their current value from @p
///        surface's `"shader_params"`; every other usage is computed fresh
///        from current render state (camera/viewport/@p primary_light,
///        the first `LightComponent` the lighting pass itself collected --
///        `nullptr` if the scene has none; @p image_uv, the image's rect on
///        its atlas page). A sprite shader's authoring
///        source is expected to declare its uniform block members in the
///        same order/types as this list -- the same hand-kept-in-sync
///        std140 contract spec/07_rendering/DESIGN.md's "Shaders" section
///        already documents for the existing lighting uniform struct.
std::vector<uint8_t> pack_geometry_uniforms(shader_asset& shader, const dynamic& surface, float time,
    float camera_x, float camera_y, float viewport_w, float viewport_h, const gpu_light_uniform* primary_light,
    const rect& image_uv);

/// @brief Builds the ordered `textures` vector `draw_gpu()`'s geometry-pass
///        call needs: @p albedo_tex/@p normal_tex first (bindings 0-1,
///        identical to the no-shader path, always -- see
///        `shader_texture_desc`'s doc comment on why this order is never
///        reshuffled), then one entry per @p shader's declared
///        `"textures"` list (bindings 2+), resolved from @p surface's
///        `"shader_textures"` (texture paths, loaded through @p am) and
///        falling back to
///        @p white_tex when unset or not loaded yet.
std::vector<ImTextureID> build_geometry_textures(wish::imgui_renderer& r, shader_asset& shader,
    const dynamic& surface, asset_manager& am, const wish::context& s, ImTextureID albedo_tex,
    ImTextureID normal_tex, ImTextureID white_tex);

/// @brief The compile-time forms of the lighting shader (spec/66 GPU-4). All
///        give the same image where more than one can draw it.
enum class lighting_variant : uint8_t {
  Full,    ///< Every target and the debug views.
  Targets, ///< Every target (illumination, sight).
  Lit,     ///< One target: pixels with nothing to light skip the lights.
  Ambient, ///< One target, and only ambient lights (or none).
};

/// @brief The cheapest form that draws @p uniforms into @p targets targets.
lighting_variant lighting_variant_for(const gpu_lighting_uniforms& uniforms, int targets);

gpu_pipeline_desc lighting_pipeline_desc(gpu_target_format format, int targets, lighting_variant variant);

/// @brief The post-processing aux pass (aux_pass.vert/frag.glsl): two blended
///        targets, motion/depth and mask (spec/34 DESIGN 3.5).
gpu_pipeline_desc aux_pipeline_desc();

} // namespace bdg::genie::viewport

#endif
