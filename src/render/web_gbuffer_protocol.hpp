// MIT License © 2026 Binary Dice Games
/**
 * @file web_gbuffer_protocol.hpp
 * @brief Wire format extension for streaming deferred rendering G-buffer
 *        geometry/lighting pass draws to the browser client
 *        (spec/07_rendering/DESIGN.md's "`web_deferred_renderer`" section).
 *
 * Layered on the same WebSocket connection wish::web_renderer's
 * bdg::wish::draw_protocol already uses, in a disjoint message-type range
 * (0x30+) so both codecs coexist on one connection without collision --
 * web_deferred_renderer streams ordinary widget frames/textures via
 * bdg::wish::draw_protocol unmodified, and G-buffer pass draws via this file.
 *
 * Design mirrors bdg::wish::draw_protocol's own "id + shape carried on every
 * message, lazily created/resized client-side" pattern already established
 * by begin_render_target()/flush_draw_list() (see web_renderer.hpp's
 * `render_target_id_` and client.js's `renderToTarget()`) rather than
 * inventing a new one: there is no explicit "begin pass" wire message --
 * each GEOMETRY_DRAW/LIGHTING_DRAW carries its target group's id, width, and
 * height, and the browser (resources/embedded/web_deferred/client.js)
 * allocates or resizes that group's framebuffer on first reference / on a
 * shape change, exactly like an offscreen render target already does.
 *
 * Pure serialization only -- no networking dependency, matching
 * draw_protocol.hpp's own isolation (unit-testable without a socket, see
 * tests/test_web_gbuffer_protocol.cpp).
 *
 * All multi-byte integers/floats are little-endian, matching draw_protocol.hpp.
 */
#pragma once

#ifdef GENIE_WEB_DEFERRED_ENABLED

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace bdg::genie {

/// @brief Message type tags, continuing bdg::wish::draw_protocol::web_msg_type's
///        numbering in a disjoint range so both coexist on one connection.
enum class web_gbuffer_msg_type : uint8_t {
  geometry_draw = 0x30, ///< Server -> browser: one deferred geometry-pass draw.
  lighting_draw = 0x31, ///< Server -> browser: one deferred lighting-pass draw.
  particle_draw = 0x32, ///< Server -> browser: one alpha-blended particle-pass draw.
};

/// @brief One vertex of the deferred geometry pass: clip-space (NDC)
///        position, texture uv, this quad's base depth and emissive, and the
///        depth-test bias/scale (spec/27_sprite_sorting/DESIGN.md section
///        6.3) -- mirrors genie_ui_renderer.cpp's `geometry_vertex`
///        field-for-field.
struct gbuffer_geometry_vertex {
  float x = 0.0f, y = 0.0f;
  float u = 0.0f, v = 0.0f, depth = 0.0f;
  float emissive = 0.0f; ///< 0 = fully lit, 1 = unlit albedo (material/animated mesh "emissive").
  float depth_bias = 0.0f;  ///< Depth-test value = bias + scale * clamp(depth + offset, 0, 1).
  float depth_scale = 1.0f;
};
static_assert(sizeof(gbuffer_geometry_vertex) == 8 * sizeof(float), "keep in step with client.js's geometry STRIDE");

/// @brief One vertex of the deferred lighting pass's full-screen quad --
///        mirrors genie_ui_renderer.cpp's `fullscreen_vertex` field-for-field.
struct gbuffer_lighting_vertex {
  float x = 0.0f, y = 0.0f;
  float u = 0.0f, v = 0.0f;
};

/**
 * @brief One decoded GEOMETRY_DRAW message: draw one textured quad into the
 *        deferred pass's 3-color + depth-stencil G-buffer target group.
 *
 * `texture_ids` is always exactly {albedo, normal, depth} in that order (the
 * fixed sampler layout kGeometryFragSrc declares, see web_gbuffer_shaders.hpp) --
 * kept as a vector rather than three named fields to mirror
 * deferred_capable_renderer::draw_gpu()'s own `textures` parameter shape.
 */
struct gbuffer_geometry_draw {
  uint32_t target_group_id = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  std::vector<uint32_t> texture_ids;
  std::vector<gbuffer_geometry_vertex> vertices;
  std::vector<uint16_t> indices;
};

/**
 * @brief One decoded LIGHTING_DRAW message: draw the full-screen lighting
 *        pass, sampling the geometry pass's G-buffer and combining it with
 *        the scene's lights, into a 1-color (no depth) target group.
 *
 * `uniform_data` is the raw bytes of genie_ui_renderer.cpp's
 * `gpu_lighting_uniforms`, forwarded verbatim from
 * deferred_capable_renderer::draw_gpu()'s `uniform_data`/`uniform_bytes`
 * parameters -- see that struct's doc comment and web_gbuffer_shaders.hpp's
 * kLightingFragSrc for the field layout both sides must agree on.
 */
struct gbuffer_lighting_draw {
  uint32_t target_group_id = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  std::vector<uint32_t> texture_ids; // always {albedo_g, normal_g, depth_g}
  std::vector<gbuffer_lighting_vertex> vertices;
  std::vector<uint16_t> indices;
  std::vector<std::byte> uniform_data;
};

/// @brief One vertex of the alpha-blended particle pass: clip-space
///        position, texture uv, this quad's depth (already mapped into its
///        layer's depth slice; drives the CPU painter's-algorithm sort
///        upstream and the depth test via `gl_FragDepth` -- the particle
///        pipeline is depth-test-on/depth-write-off),
///        and a per-vertex RGBA tint -- the deferred path's first vertex
///        color, finally letting a particle's sampled/curved tint
///        (`particle_manager::particle_draw_info::tint`) reach this path.
struct gbuffer_particle_vertex {
  float x = 0.0f, y = 0.0f;
  float u = 0.0f, v = 0.0f, depth = 0.0f;
  float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;
};

/**
 * @brief One decoded PARTICLE_DRAW message: draw one alpha-blended,
 *        depth-tested-but-not-depth-written particle batch into
 *        `target_group_id`'s target group, loading (not clearing) its
 *        existing contents -- the same 1-color group the lighting pass just
 *        wrote into, composited on top of -- and depth-testing against
 *        `depth_source_group_id`'s geometry-pass depth-stencil attachment
 *        for occlusion against opaque scene geometry.
 */
struct gbuffer_particle_draw {
  uint32_t target_group_id = 0;
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t depth_source_group_id = 0; ///< The geometry pass's group id.
  std::vector<uint32_t> texture_ids;  ///< Always exactly {albedo}.
  std::vector<gbuffer_particle_vertex> vertices;
  std::vector<uint16_t> indices;
};

namespace web_gbuffer_protocol {

/// @brief Set on a GEOMETRY_DRAW/PARTICLE_DRAW texture id to request point
///        (nearest) sampling for that texture unit; client.js masks it off
///        before the texture lookup. Ordinary uploaded ids stay far below
///        2^30, and bit 31 already tags G-buffer attachment ids.
inline constexpr uint32_t kNearestTextureIdFlag = 0x40000000u;

/// @brief Encode one GEOMETRY_DRAW message.
std::vector<std::byte> encode_geometry_draw(const gbuffer_geometry_draw& draw);

/// @brief Encode one LIGHTING_DRAW message.
std::vector<std::byte> encode_lighting_draw(const gbuffer_lighting_draw& draw);

/// @brief Encode one PARTICLE_DRAW message.
std::vector<std::byte> encode_particle_draw(const gbuffer_particle_draw& draw);

/**
 * @brief Decode one browser-bound WebSocket binary message as a GEOMETRY_DRAW.
 * @param message  The full envelope-wrapped message bytes.
 * @return `std::nullopt` if `message` isn't a well-formed GEOMETRY_DRAW
 *         (wrong msg_type, or truncated/malformed payload).
 */
std::optional<gbuffer_geometry_draw> decode_geometry_draw(std::span<const std::byte> message);

/**
 * @brief Decode one browser-bound WebSocket binary message as a LIGHTING_DRAW.
 * @param message  The full envelope-wrapped message bytes.
 * @return `std::nullopt` if `message` isn't a well-formed LIGHTING_DRAW
 *         (wrong msg_type, or truncated/malformed payload).
 */
std::optional<gbuffer_lighting_draw> decode_lighting_draw(std::span<const std::byte> message);

/**
 * @brief Decode one browser-bound WebSocket binary message as a PARTICLE_DRAW.
 * @param message  The full envelope-wrapped message bytes.
 * @return `std::nullopt` if `message` isn't a well-formed PARTICLE_DRAW
 *         (wrong msg_type, or truncated/malformed payload).
 */
std::optional<gbuffer_particle_draw> decode_particle_draw(std::span<const std::byte> message);

} // namespace web_gbuffer_protocol
} // namespace bdg::genie

#endif // GENIE_WEB_DEFERRED_ENABLED
