// MIT License © 2026 Binary Dice Games
/**
 * @file particle_quads.cpp
 * @brief Particle quads.
 */
#include "src/imgui/viewport_common.hpp"
#include "src/render/quad_emitters.hpp"
#include "src/animation/property_animation_manager.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/math/view_2d.hpp"
#include "src/particle/particle_emitter_component.hpp"
#include "src/particle/particle_manager.hpp"
#include "src/render/deferred_renderer.hpp"
#include "src/scene/object.hpp"
#include "src/server/genie_context.hpp"
#include "src/vision/vision_manager.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/imgui/asset_preview.hpp"
#endif

#include <imgui.h>

#include <algorithm>
#include <vector>

#ifdef WISH_IMGUI_ENABLED

#if defined(GENIE_SDL3_GPU_ENABLED) || defined(GENIE_SDL3_GL_ENABLED)

namespace bdg::genie::viewport {

using namespace bdg::bison;
namespace wish = bdg::wish;

void append_emitter_particle_quads(wish::imgui_renderer& r, object& obj, particle_emitter_component& emitter,
    asset_manager& am, const wish::context& s, particle_manager& pm, const view_2d& view, frame_builder& frame,
    bool vertical) {
  const rect camera_rect = view.visible_rect();
  const view_2d draw = view.facing_north();
  auto to_clip = [&](vec2 world) { return to_im(draw.to_clip(world)); };
  const float emissive = emitter.emissive();
  // In a vertical-plane scene an upright emitter's y is height above its own
  // ground point, not depth (spec/55_side_view 3.4).
  const bool standing = vertical && !emitter.flat_on_ground();
  const vec2 base = obj.world_transform().apply({0.0f, 0.0f});
  const atlas_ref& source = emitter.source(am);
  // Neighbours in age mostly show the same frame: resolve it once.
  std::optional<int32_t> resolved_frame;
  std::optional<resolved_surface_image> image;
  bool missing = false; // no such image, or still loading
  // Oldest first, as they are stored, so newer particles cover older ones.
  pm.for_each_live_particle(obj.id(), [&](const particle_manager::particle_draw_info& p) {
    if (missing)
      return;
    if (resolved_frame != p.frame) {
      const atlas_image_entry* entry = source.image(p.frame);
      if (!entry) {
        missing = true;
        return;
      }
      image = resolve_atlas_image(r, *source.atlas(), source.path(), *entry, s);
      resolved_frame = p.frame;
    }
    if (!image)
      return;

    float half = p.size * 0.5f;
    rect world_rect{{p.world_position.x - half, p.world_position.y - half},
        {p.world_position.x + half, p.world_position.y + half}};
    if (world_rect.max.x < camera_rect.min.x || world_rect.min.x > camera_rect.max.x ||
        (!standing && (world_rect.max.y < camera_rect.min.y || world_rect.min.y > camera_rect.max.y)))
      return;

    // The quad in view space: a flat particle turns with the ground, an
    // upright one only moves to its turned position.
    vec2 corners[4] = {{world_rect.min.x, world_rect.min.y}, {world_rect.max.x, world_rect.min.y},
        {world_rect.max.x, world_rect.max.y}, {world_rect.min.x, world_rect.max.y}};
    const vec2 moved = standing ? view.turn(base) - base : view.turn(p.world_position) - p.world_position;
    for (vec2& c : corners)
      c = emitter.flat_on_ground() ? view.turn(c) : c + moved;
    if (view.needs_upright()) {
      // Each particle lies in the ground or stands on it at its own position.
      const vec2 uvs[4] = {{image->uv.min.x, image->uv.min.y}, {image->uv.max.x, image->uv.min.y},
          {image->uv.max.x, image->uv.max.y}, {image->uv.min.x, image->uv.max.y}};
      geometry_vertex tmpl{};
      tmpl.emissive = emissive;
      tmpl.r = p.tint.r;
      tmpl.g = p.tint.g;
      tmpl.b = p.tint.b;
      tmpl.a = p.tint.a;
      if (emitter.flat_on_ground())
        turn_normals(tmpl, view.heading);
      append_perspective_quad(frame, {image->albedo, image->normal}, draw,
          !emitter.flat_on_ground(), false, view.turn(standing ? base : p.world_position), corners, uvs, tmpl);
      return;
    }
    ImVec2 c1 = to_clip(corners[0]);
    ImVec2 c2 = to_clip(corners[1]);
    ImVec2 c3 = to_clip(corners[2]);
    ImVec2 c4 = to_clip(corners[3]);
    const color4& t = p.tint;
    geometry_vertex verts[4] = {
        {c1.x, c1.y, image->uv.min.x, image->uv.min.y, emissive, t.r, t.g, t.b, t.a},
        {c2.x, c2.y, image->uv.max.x, image->uv.min.y, emissive, t.r, t.g, t.b, t.a},
        {c3.x, c3.y, image->uv.max.x, image->uv.max.y, emissive, t.r, t.g, t.b, t.a},
        {c4.x, c4.y, image->uv.min.x, image->uv.max.y, emissive, t.r, t.g, t.b, t.a},
    };
    if (emitter.flat_on_ground()) {
      for (geometry_vertex& vert : verts)
        turn_normals(vert, view.heading);
    }
    frame.append_quad({image->albedo, image->normal}, verts);
  });
}

/// @brief Appends the ambient occlusion bands of a tile face right after its
///        quad (spec/60_tilemap_ambient_occlusion/DESIGN.md section 3.5): parts
///        of the same quad, drawn again in black at the band's occlusion. The
///        blend darkens the albedo and rewrites the other targets with the
///        values they hold; @p key is the tile's, so the run goes on.
/// @param vertex_at  The tile quad's vertex at a point of the face's unit
///                   square ((0, 0) the image's top left).

} // namespace bdg::genie::viewport

#endif // GENIE_SDL3_GPU_ENABLED || GENIE_SDL3_GL_ENABLED

#endif // WISH_IMGUI_ENABLED
