// MIT License © 2026 Binary Dice Games
/**
 * @file quad_emitters.hpp
 * @brief Turns text, particles, tiles and walls into geometry quads.
 */
#pragma once

#include "src/render/geometry_batch.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/i18n/localization_manager.hpp"
#include "src/imgui/shadow_pass.hpp"
#include "src/math/view_2d.hpp"
#include "src/particle/particle_emitter_component.hpp"
#include "src/particle/particle_manager.hpp"
#include "src/render/deferred_renderer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/text_component.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/tilemap_draw.hpp"
#include "src/server/genie_context.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/imgui/asset_preview.hpp"
#endif

#include <imgui.h>

#include <optional>
#include <string>
#include <vector>

#if defined(GENIE_SDL3_GPU_ENABLED) || defined(GENIE_SDL3_GL_ENABLED)

namespace bdg::genie::viewport {

using namespace bdg::bison;
namespace wish = bdg::wish;

/// @brief Appends the quad with world corners @p p (top-left, top-right,
///        bottom-right, bottom-left) and atlas uvs @p uv under @p view's
///        ground perspective. An @p upright surface is one billboard about
///        the ground point @p base (`view_2d::to_clip_upright()`). A flat one
///        is one quad whose vertices come from `view_2d::to_clip()` and carry
///        their depth factor as clip `w`, so the GPU interpolates uv
///        perspective-correctly: exact for any size or rotation, with no
///        subdivision. Quads sharing a corner share its projected vertex, so
///        tiles never crack (DESIGN 3.4, 3.5). @p tmpl supplies emissive,
///        tint and normal signs; @p mark_upright records the height above
///        @p base for the lighting pass, with @p tmpl's `upright` code or 1.
/// @brief The world x an upright sprite is judged at by light occlusion and
///        sight: the centre of its object's own occluder when that is narrower
///        than the sprite (a tree's trunk under its canopy). Judged column by
///        column, the canopy would fall in its own trunk's shadow. None: each
///        column is judged at its own x (a wall as wide as its art).
/// @param width  The drawn sprite's local width.
std::optional<float> own_occluder_center(object& obj, float width, const view_2d& view);

/// @brief `geometry_vertex::upright` of an isometric view's walls facing
///        down-right and down-left on the ground (lighting.frag.glsl).
inline constexpr float kFacesRight = 253.0f / 255.0f;

inline constexpr float kFacesLeft = 252.0f / 255.0f;

/// @brief `geometry_vertex::upright` of a standing sprite: unlike a wall, a
///        light behind it still reaches it a little (`render.backlight_strength`).
inline constexpr float kStandingSprite = 251.0f / 255.0f;

/// @brief `geometry_vertex::upright` of a column @p dx world units right of
///        the x it is judged at: 2 + (128 + dx / 2) / 255, which the geometry
///        shader tells apart from a plain upright pixel (1).
float upright_offset_code(float dx);

/// @brief Turns a ground surface's normal map with the view
///        (spec/53_view_directions 3.1): @p v's mirror signs become the signs
///        of the turned normal; a magnitude of 2 tells the geometry shader to
///        swap the map's x and y first.
void turn_normals(geometry_vertex& v, view_heading heading);

void append_perspective_quad(frame_builder& frame, const quad_material& material, const view_2d& view,
    bool upright, bool mark_upright, vec2 base, const vec2 (&p)[4], const vec2 (&uv)[4], const geometry_vertex& tmpl,
    std::optional<float> judged_x = std::nullopt);

/// @brief Appends @p text's glyph quads (shadow first, then the text) to
///        @p frame, for the geometry shader's text branch, at the current sort position.
void append_text_quads(deferred_capable_renderer& gpu, const wish::context& s, asset_manager& am,
    const localization_manager* l10n, object& obj, text_component& text, const view_2d& view, frame_builder& frame);

/// @brief The natural size of @p text (UI `Content` sizing, spec/44_game_ui
///        section 5.2), wrapped at @p wrap_width when > 0; `std::nullopt`
///        while its font is not loaded.
std::optional<vec2> measure_ui_text(deferred_capable_renderer& gpu, const wish::context& s, asset_manager& am,
    const localization_manager* l10n, text_component& text, float wrap_width, float zoom);

/// @brief Measures @p str in @p text's font and size on one line (text
///        input caret placement, spec/44_game_ui section 6.10).
std::optional<vec2> measure_ui_string(deferred_capable_renderer& gpu, const wish::context& s, asset_manager& am,
    const localization_manager* l10n, text_component& text, const std::string& str, float zoom);

/// @brief Appends one geometry quad per live particle of @p emitter (owned
///        by @p obj) to @p frame, **oldest first** so newer particles cover
///        older ones (spec/28_unified_deferred_rendering/DESIGN.md section
///        3.6). Called at the emitter's `kEmitterCell` place in
///        `sort_cells()` order, so the particles are drawn, blended and lit
///        exactly like sprites. Each particle shows its own frame of
///        `particle_emitter_component::source()`.
/// @param view The emitter's layer view (`layer_view()`).
void append_emitter_particle_quads(wish::imgui_renderer& r, object& obj, particle_emitter_component& emitter,
    asset_manager& am, const wish::context& s, particle_manager& pm, const view_2d& view, frame_builder& frame);

/// @brief Appends one quad per tile of @p tiles (already in draw order) of
///        tilemap @p map: atlas albedo/normal pages, the map's tint and
///        emissive (spec/30_tilemaps/DESIGN.md section 4.2). Called at the
///        tilemap's `kTilemapCell` place, or per `kTilemapTileCell`.
///        Shadows (spec/33_2d_shadows/DESIGN.md section 5.3): with
///        @p shadow_rec, each tile's receiver record is appended when it
///        affects the mask; @p facing_scale > 0 (clip y to reference-plane
///        units) writes the upright facing data of an `Upright` map that
///        receives (section 3.6).
void append_tile_quads(wish::imgui_renderer& r, tilemap_component& map, const std::vector<tile_draw>& tiles,
    const wish::context& s, const view_2d& view, frame_builder& frame, shadow_layer* shadow_rec = nullptr,
    float facing_scale = 0.0f, bool ambient_occlusion = false);

/// @brief The part of an atlas image a block's slot shows
///        (spec/71_block_shapes): the @p tile_size cell at its bottom left, as
///        a wall's image may be larger.
rect block_slot_uv(const atlas_image_entry& entry, vec2 tile_size);

/// @brief Texture coordinates of a floor cell's corners (north-west, north-east,
///        south-east, south-west) on @p entry: the image's corners, or for a
///        diamond the middles of its edges (spec/75_buildings/DESIGN.md 3.7).
std::array<vec2, 4> floor_uvs(const atlas_image_entry& entry);

/// @brief Appends wall faces (spec/53_view_directions/DESIGN.md section 3.5):
///        every vertex is a ground point and a height, projected on its own,
///        so faces and floor tiles meet without cracks.
void append_wall_quads(wish::imgui_renderer& r, tilemap_component& map, const std::vector<wall_draw>& walls,
    const wish::context& s, const view_2d& view, frame_builder& frame, float facing_scale,
    shadow_layer* shadow_rec = nullptr, const void* owner = nullptr, bool ambient_occlusion = false);

} // namespace bdg::genie::viewport

#endif
