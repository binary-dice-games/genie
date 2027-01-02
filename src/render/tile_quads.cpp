// MIT License © 2026 Binary Dice Games
/**
 * @file tile_quads.cpp
 * @brief Tile and wall quads.
 */
#include "src/imgui/viewport_common.hpp"
#include "src/imgui/viewport_editor.hpp"
#include "src/render/quad_emitters.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/imgui/shadow_pass.hpp"
#include "src/math/facing.hpp"
#include "src/math/view_2d.hpp"
#include "src/net/network_manager.hpp"
#include "src/perf/perf_monitor.hpp"
#include "src/persistence/settings_store.hpp"
#include "src/render/deferred_renderer.hpp"
#include "src/scene/building_index.hpp"
#include "src/scene/cull_volumes.hpp"
#include "src/scene/object.hpp"
#include "src/scene/occluder_component.hpp"
#include "src/scene/shown_image.hpp"
#include "src/scene/tilemap_ao.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/tilemap_draw.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/vision/vision_manager.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/editor/animation_session.hpp"
#include "src/editor/prefab_commands.hpp"
#include "src/editor/sketch_tool.hpp"
#include "src/imgui/asset_preview.hpp"
#endif

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <vector>

#ifdef WISH_IMGUI_ENABLED

#if defined(GENIE_SDL3_GPU_ENABLED) || defined(GENIE_SDL3_GL_ENABLED)

namespace bdg::genie::viewport {

using namespace bdg::bison;
namespace wish = bdg::wish;

/// The colour painted walls and floors have in the editor's Blocks mode.
constexpr color3 kClay{0.74f, 0.68f, 0.62f};

/// @brief Draws @p bands of a face again, darker.
/// @param strength  Multiplies their occlusion.
template <typename VertexAt>
void append_ao_bands(
    frame_builder& frame,
    const quad_material& material,
    std::span<const ao_band> bands,
    float strength,
    const VertexAt& vertex_at) {
  for (const ao_band& band : bands) {
    geometry_vertex verts[4];
    for (size_t i = 0; i < 4; ++i) {
      verts[i] = vertex_at(band.at[i]);
      verts[i].r = verts[i].g = verts[i].b = 0.0f;
      // A glowing surface is not darkened.
      verts[i].a *= band.occlusion[i] * strength * (1.0f - verts[i].emissive);
    }
    frame.append_quad(material, verts);
  }
  if (frame.stats)
    perf::count(perf::counter_id::ao_quads, static_cast<double>(bands.size()));
}

/// @brief The creases of the face @p at of @p cell: with the cells around it,
///        and on a floor around the shapes standing there.
template <typename VertexAt>
void append_ao_quads(
    frame_builder& frame,
    const quad_material& material,
    const tilemap_component& map,
    tilemap_ao_cache& ao,
    tile_coord cell,
    face_ref at,
    const VertexAt& vertex_at) {
  if (const ao_mask mask = ao.mask(cell, at)) {
    std::array<ao_band, 8> bands;
    const size_t count = ao_bands(mask, map.ao_radius(), map.ao_strength(), bands);
    append_ao_bands(frame, material, std::span{bands}.first(count), 1.0f, vertex_at);
  }
  if (at.face == tile_face::floor)
    append_ao_bands(frame, material, ao.rings(cell, at.level), map.ao_strength(), vertex_at);
}

/// @brief The tint of the faces of one map: its colour, faded (or see-through
///        to nothing) for those outside `frame_builder::cut` or in part hidden
///        by `frame_builder::volumes`.
class tile_tint {
 public:
  tile_tint(const tilemap_component& map, const tileset_asset* ts, const frame_builder& frame)
      : map_(map), ts_(ts), cut_(frame.cut ? &*frame.cut : nullptr) {
    // A tile sprite fades as one object (`frame_builder::set_fade()`).
    if (frame.volumes && !frame.volumes->empty() && !map.tile_sprite())
      cull_ = frame.volumes->for_map(map);
  }

  /// @brief The opacity cull volumes leave that face.
  float shown(tile_coord cell, face_ref at) const { return cull_ ? cull_->alpha(cell, at) : 1.0f; }

  color4 operator()(tile_coord cell, face_ref at) const {
    color4 color = map_.color();
    color.a *= shown(cell, at);
    if (!cut_ || !face_sliced_out(*cut_, map_, ts_, cell, at))
      return color;
    return {color.r * cut_->shade, color.g * cut_->shade, color.b * cut_->shade, color.a * cut_->alpha};
  }

  /// @brief Whether that face is left out altogether.
  bool hidden(tile_coord cell, face_ref at) const {
    return (cut_ && cut_->hides() && face_sliced_out(*cut_, map_, ts_, cell, at)) || shown(cell, at) <= 0.0f;
  }

 private:
  const tilemap_component& map_;
  const tileset_asset* ts_; ///< Null: the map has none, and only blocks.
  const slice_cut* cut_;
  std::optional<map_cull> cull_;
};

#ifndef GENIE_PLAYER_ONLY
std::optional<slice_cut> make_slice_cut(context& gs, const scene& sc) {
  const editor_manager& em = *gs.editor_manager;
  if (!em.slicing())
    return std::nullopt;
  // Columns, rows and levels of the scene grid, or of the map being painted.
  vec2 origin{}, cell{sc.cell_size(), sc.cell_size()};
  float base = 0.0f, unit = sc.cell_size();
  if (const auto target = selected_tilemap(gs); target && target->map->takes_structure(target->ts)) {
    const transform2d world = target->map->world_transform();
    const vec2 size = target->map->grid(target->ts).cell_size();
    origin = {world.tx, world.ty};
    cell = {size.x * std::abs(world.m00), size.y * std::abs(world.m11)};
    base = placed_height(*target->obj);
    unit = target->map->level_unit();
  }
  auto band = [&](tile_axis axis, float start, float size) -> std::optional<vec2> {
    const slice_range range = em.slice_range_of(axis);
    if (!range.on)
      return std::nullopt;
    const int32_t at = em.tile_slice(axis);
    return vec2{start + static_cast<float>(at - range.below) * size,
        start + static_cast<float>(at + range.above + 1) * size};
  };
  slice_cut cut;
  cut.x = band(tile_axis::column, origin.x, cell.x);
  cut.y = band(tile_axis::row, origin.y, cell.y);
  cut.z = band(tile_axis::level, base, unit);
  if (em.current_slice_mode() == slice_mode::hide)
    cut.alpha = 0.0f;
  cut.top_floors = em.current_tile_tool() != tile_tool::none && em.current_tile_surface() == tile_surface::top;
  return cut;
}
#endif // GENIE_PLAYER_ONLY

/**
 * @brief Draws the edges of a map's faces as unlit lines among its quads, so
 *        that whatever is drawn over a face hides them too
 *        (spec/30_tilemaps/DESIGN.md section 6.1).
 *
 * Lines need a texture of their own, which would end the batch at every tile.
 * Faces of one plane never cover each other, so their lines wait until the
 * plane changes. Does nothing unless `frame_builder::edges` names the map.
 */
class tile_edge_lines {
 public:
  /// The plane a face lies in: its direction, level and ground line.
  using plane = std::tuple<tile_face, int32_t, float>;

  tile_edge_lines(frame_builder& frame, const tilemap_component& map, const view_2d& view)
      : frame_(frame), size_(view.size) {
    if (frame.edges.map == &map)
      material_.albedo = frame.edges.white;
  }
  ~tile_edge_lines() { flush(); }
  tile_edge_lines(const tile_edge_lines&) = delete;
  tile_edge_lines& operator=(const tile_edge_lines&) = delete;

  bool active() const { return material_.albedo != ImTextureID{}; }

  /// @brief Call before appending a face of @p next: draws the lines of the
  ///        former plane, which that face may cover.
  void enter(const plane& next) {
    if (plane_ != next)
      flush();
    plane_ = next;
  }

  /// @brief Adds the outline of a face, inside its edges so that it never
  ///        shows past the face. A face turned away or edge on has none.
  /// @param vertex_at  The face's vertex at a point of its unit square ((0, 0)
  ///                   the image's top left).
  /// @param mirrored   Its image is mirrored, so its front runs the other way.
  template <typename VertexAt>
  void add(const VertexAt& vertex_at, bool mirrored = false) {
    constexpr float kPixels = 0.5f;  // one where faces meet
    constexpr float kMaxShare = 0.2f; // of a small face
    constexpr float kMinArea = 0.5f;
    if (!active())
      return;
    vec2 p[4];
    const vec2 square[4] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}};
    for (int i = 0; i < 4; ++i) {
      const geometry_vertex v = vertex_at(square[i]);
      p[i] = {v.x * 0.5f * size_.x, v.y * 0.5f * size_.y};
    }
    float area = 0.0f;
    for (int i = 0; i < 4; ++i)
      area += 0.5f * (p[i].x * p[(i + 1) % 4].y - p[(i + 1) % 4].x * p[i].y);
    if (mirrored)
      area = -area;
    if (area < kMinArea)
      return;
    const float across = 0.5f * ((p[1] - p[0]).length() + (p[2] - p[3]).length());
    const float down = 0.5f * ((p[3] - p[0]).length() + (p[2] - p[1]).length());
    const float du = std::min(kPixels * down / area, kMaxShare);
    const float dv = std::min(kPixels * across / area, kMaxShare);
    const rect bands[4] = {{{0.0f, 0.0f}, {1.0f, dv}}, {{0.0f, 1.0f - dv}, {1.0f, 1.0f}},
        {{0.0f, dv}, {du, 1.0f - dv}}, {{1.0f - du, dv}, {1.0f, 1.0f - dv}}};
    for (const rect& b : bands)
      for (const vec2 at : {b.min, vec2{b.max.x, b.min.y}, b.max, vec2{b.min.x, b.max.y}}) {
        geometry_vertex v = vertex_at(at);
        v.u = v.v = 0.5f;
        v.r = 0.2f;
        v.g = 0.5f;
        v.b = 0.6f;
        v.emissive = 1.0f;
        v.height = v.upright = 0.0f;
        pending_.push_back(v);
      }
  }

  void flush() {
    for (size_t i = 0; i + 3 < pending_.size(); i += 4) {
      const geometry_vertex quad[4] = {pending_[i], pending_[i + 1], pending_[i + 2], pending_[i + 3]};
      frame_.append_quad(material_, quad);
    }
    pending_.clear();
  }

 private:
  frame_builder& frame_;
  vec2 size_;
  quad_material material_;
  std::optional<plane> plane_;
  std::vector<geometry_vertex> pending_; ///< Four per line.
};

void append_tile_quads(wish::imgui_renderer& r, tilemap_component& map, const std::vector<tile_draw>& tiles,
    const wish::context& s, const view_2d& view, frame_builder& frame, shadow_layer* shadow_rec,
    float facing_scale, bool ambient_occlusion) {
  atlas_asset* atlas = map.cached_atlas();
  tileset_asset* ts = map.cached_tileset();
  if (!atlas || !ts || tiles.empty())
    return;
  tilemap_ao_cache* ao = prepare_tilemap_ao(map, ts, ambient_occlusion && frame.solid_map != &map);
  const bool solid_view = frame.solid_map == &map; // the editor's Blocks mode
  const tile_grid grid = map.grid(ts);
  const std::string& atlas_path = ts->definition().atlas;
  const bool has_normal = !solid_view && atlas->page_count(atlas_channel::Normal) > 0;
  const view_2d draw = view.facing_north();
  const transform2d map_world = map.draw_transform();
  // A mirrored tile's normals are mirrored with it.
  const float normal_x = map.flip_x() ? -1.0f : 1.0f;
  const float normal_y = map.flip_y() ? -1.0f : 1.0f;
  const tile_tint tint(map, ts, frame);
  const tilemap_component::page_ref page = map.shown_page(view.heading);
  const float emissive = solid_view ? 1.0f : std::clamp(map.emissive(), 0.0f, 1.0f);
  auto to_clip = [&](vec2 w) { return to_im(draw.to_clip(w)); };
  const bool upright = facing_scale > 0.0f && !map.flat_on_ground() && map.receives_shadows();
  const object* owner = map.owner();
  // The owner's Floor Pivot shifts where every upright tile stands: a tilemap
  // drawn as the upper boxes of a stack shares the bottom box's floor.
  const vec2 floor_pivot = map.owner() ? object_floor_offset(*map.owner()) : vec2{0.0f, 0.0f};
  tile_edge_lines edges(frame, map, view);
  for (const tile_draw& tile : tiles) {
    if (tint.hidden(tile.cell, {}))
      continue;
    const atlas_image_entry* entry = &atlas->image(tile.image);
    ImTextureID albedo = solid_view
        ? frame.white()
        : resolve_atlas_page_texture(r, *atlas, atlas_path, atlas_channel::Albedo, entry->page, s);
    if (!albedo)
      continue;
    ImTextureID normal = has_normal
        ? resolve_atlas_page_texture(r, *atlas, atlas_path, atlas_channel::Normal, entry->page, s)
        : ImTextureID{};
    color4 t = tint(tile.cell, {});
    if (solid_view)
      t = {t.r * kClay.r, t.g * kClay.g, t.b * kClay.b, t.a};
    const rect& l = tile.local;
    const auto fitted = floor_uvs(*entry);
    const vec2 uvs[4] = {fitted[0], fitted[1], fitted[2], fitted[3]};
    // In view space: the ground turns; a billboard moves to its turned feet.
    const transform2d world = view.heading == view_heading::north ? map_world
        : map.flat_on_ground()
        ? view.view_transform(map_world, false)
        : view.view_transform(map_world, true, tile_floor_point(map, tile.cell, view.heading) + floor_pivot);
    // The outline of the tile just appended: a floor's cell, or an upright
    // tile's card, which the next one may cover.
    auto append_edges = [&] {
      if (!edges.active())
        return;
      if (!map.flat_on_ground()) {
        const geometry_vertex* card = frame.last_quad();
        const geometry_vertex c[4] = {card[0], card[1], card[2], card[3]};
        edges.add([&](vec2 at) {
          geometry_vertex v = c[0];
          v.x += (c[1].x - c[0].x) * at.x + (c[3].x - c[0].x) * at.y;
          v.y += (c[1].y - c[0].y) * at.x + (c[3].y - c[0].y) * at.y;
          return v;
        }, map.flip_x() != map.flip_y());
        edges.flush();
        return;
      }
      const tile_polygon poly = grid.cell_polygon(tile.cell); // top left, top right, bottom right, bottom left
      edges.add([&](vec2 at) {
        const vec2 ground = world.apply(poly[0] + (poly[1] - poly[0]) * at.x + (poly[3] - poly[0]) * at.y);
        const vec2 clip = draw.to_clip(ground);
        geometry_vertex v{};
        v.x = clip.x;
        v.y = clip.y;
        v.a = t.a;
        if (view.needs_upright())
          v.w = draw.depth(ground.y);
        return v;
      }, world.m00 * world.m11 - world.m01 * world.m10 < 0.0f);
    };
    // The cell's part of the image, darkened along its creases. Only floors get
    // here with a cache, so every point lies on the ground. An image smaller
    // than its cell has no texels to redraw there.
    auto append_ao = [&](const geometry_vertex& tmpl) {
      if (!ao)
        return;
      const rect cell = grid.cell_bounds(tile.cell);
      const vec2 size = l.max - l.min;
      constexpr float kSlack = 1e-2f;
      if (cell.min.x < l.min.x - kSlack || cell.min.y < l.min.y - kSlack || cell.max.x > l.max.x + kSlack ||
          cell.max.y > l.max.y + kSlack)
        return;
      const tile_polygon poly = grid.cell_polygon(tile.cell); // top left, top right, bottom right, bottom left
      const vec2 origin = poly[0], across = poly[1] - origin, down = poly[3] - origin;
      append_ao_quads(frame, {albedo, normal}, map, *ao, tile.cell, {}, [&](vec2 at) {
        const vec2 local = origin + across * at.x + down * at.y;
        const vec2 ground = world.apply(local);
        const vec2 clip = draw.to_clip(ground);
        geometry_vertex v = tmpl;
        v.x = clip.x;
        v.y = clip.y;
        const vec2 uv = uvs[0] + (uvs[1] - uvs[0]) * ((local.x - l.min.x) / size.x) +
            (uvs[3] - uvs[0]) * ((local.y - l.min.y) / size.y);
        v.u = uv.x;
        v.v = uv.y;
        if (view.needs_upright())
          v.w = draw.depth(ground.y);
        return v;
      });
    };
    if (view.needs_upright()) {
      // Flat tiles are ground; upright tiles stand on their cell's bottom
      // edge (spec/49 DESIGN 3.4).
      const vec2 corners[4] = {world.apply({l.min.x, l.min.y}), world.apply({l.max.x, l.min.y}),
          world.apply({l.max.x, l.max.y}), world.apply({l.min.x, l.max.y})};
      // The floor: the tile's own cell bottom, or for a piece stacked in z on
      // other pieces of its stamp, the bottom of the stack (spec/49 3.4).
      const float foot = map.flat_on_ground() ? (map.flip_y() ? l.min.y : l.max.y)
                                              : tile_floor_y(map, tile.cell, page);
      geometry_vertex tmpl{};
      tmpl.emissive = emissive;
      tmpl.r = t.r;
      tmpl.g = t.g;
      tmpl.b = t.b;
      tmpl.a = t.a;
      tmpl.normal_x = normal_x;
      tmpl.normal_y = normal_y;
      if (map.flat_on_ground())
        turn_normals(tmpl, view.heading);
      append_perspective_quad(frame, {albedo, normal}, draw,
          !map.flat_on_ground(), facing_scale > 0.0f && map.receives_shadows(),
          world.apply({(l.min.x + l.max.x) * 0.5f + floor_pivot.x, foot + floor_pivot.y}), corners, uvs, tmpl);
      append_ao(tmpl);
      append_edges();
      if (shadow_rec) {
        shadow_receiver rec =
            make_tile_shadow_receiver(map, tile.cell, l, world, owner, entry->uv.min, entry->uv.max, albedo);
        if (shadow_receiver_matters(rec))
          shadow_rec->receive(rec, tint.shown(tile.cell, {}));
      }
      continue;
    }
    ImVec2 c1 = to_clip(world.apply({l.min.x, l.min.y}));
    ImVec2 c2 = to_clip(world.apply({l.max.x, l.min.y}));
    ImVec2 c3 = to_clip(world.apply({l.max.x, l.max.y}));
    ImVec2 c4 = to_clip(world.apply({l.min.x, l.max.y}));
    geometry_vertex verts[4] = {
        {c1.x, c1.y, uvs[0].x, uvs[0].y, emissive, t.r, t.g, t.b, t.a},
        {c2.x, c2.y, uvs[1].x, uvs[1].y, emissive, t.r, t.g, t.b, t.a},
        {c3.x, c3.y, uvs[2].x, uvs[2].y, emissive, t.r, t.g, t.b, t.a},
        {c4.x, c4.y, uvs[3].x, uvs[3].y, emissive, t.r, t.g, t.b, t.a},
    };
    for (geometry_vertex& vert : verts) {
      vert.normal_x = normal_x;
      vert.normal_y = normal_y;
      if (map.flat_on_ground())
        turn_normals(vert, view.heading);
    }
    if (upright) {
      const float foot = map.flip_y() ? l.min.y : l.max.y;
      const float base_y = draw.to_clip(world.apply({(l.min.x + l.max.x) * 0.5f, foot})).y;
      for (geometry_vertex& vert : verts) {
        vert.height = (base_y - vert.y) * facing_scale;
        vert.upright = 1.0f;
      }
    }
    frame.append_quad({albedo, normal}, verts);
    append_ao(verts[0]);
    append_edges();
    if (shadow_rec) {
      shadow_receiver rec =
          make_tile_shadow_receiver(map, tile.cell, l, world, owner, entry->uv.min, entry->uv.max, albedo);
      if (shadow_receiver_matters(rec))
        shadow_rec->receive(rec, tint.shown(tile.cell, {}));
    }
  }
}

std::array<vec2, 4> floor_uvs(const atlas_image_entry& entry) {
  const auto& [low, high] = entry.uv;
  if (!entry.diamond)
    return {low, vec2{high.x, low.y}, high, vec2{low.x, high.y}};
  const vec2 middle = (low + high) * 0.5f;
  return {vec2{middle.x, low.y}, vec2{high.x, middle.y}, vec2{middle.x, high.y}, vec2{low.x, middle.y}};
}

rect block_slot_uv(const atlas_image_entry& entry, vec2 tile_size) {
  const float w = entry.pixel_size.x > 0.0f ? std::min(tile_size.x / entry.pixel_size.x, 1.0f) : 1.0f;
  const float h = entry.pixel_size.y > 0.0f ? std::min(tile_size.y / entry.pixel_size.y, 1.0f) : 1.0f;
  return {{entry.uv.min.x, entry.uv.max.y - (entry.uv.max.y - entry.uv.min.y) * h},
      {entry.uv.min.x + (entry.uv.max.x - entry.uv.min.x) * w, entry.uv.max.y}};
}

namespace {

/// @brief What the blocks of one append_wall_quads() call share.
struct block_painter {
  wish::imgui_renderer& r;
  tilemap_component& map;
  const wish::context& s;
  const view_2d& view;
  const view_2d draw; ///< `view.facing_north()`.
  frame_builder& frame;
  const tile_tint& tint;
  tile_edge_lines& edges;
  tilemap_ao_cache* ao;
  float facing_scale;
  shadow_layer* shadow_rec;
  const void* owner;
  bool solid_view; ///< The Blocks mode of the editor shows this map.
  std::vector<color3> palette = map.block_colors();
  face_view shows = face_view_of(view);

  void append(const wall_draw& w) const;
  /// Draws the building @p w as its picture. False: it has none, so it is blocks.
  bool append_picture(const wall_draw& w) const;
  /// Lines along the sides of @p w's box that look to the viewer.
  void append_box_edges(const wall_draw& w) const;

  /// What a tile image is drawn with, resolved once per call.
  struct slot_image {
    int32_t image = -1;
    quad_material material;
    rect uv;
    std::optional<std::array<vec2, 4>> diamond; ///< Of a `Top` slot's corners.
  };
  const slot_image& slot_of(atlas_asset& atlas, const tileset_asset& ts, int32_t image) const {
    for (const slot_image& known : images_)
      if (known.image == image)
        return known;
    const atlas_image_entry& entry = atlas.image(image);
    const std::string& path = ts.definition().atlas;
    slot_image& out = images_.emplace_back();
    out.image = image;
    out.material.albedo = resolve_atlas_page_texture(r, atlas, path, atlas_channel::Albedo, entry.page, s);
    if (atlas.page_count(atlas_channel::Normal) > 0)
      out.material.normal = resolve_atlas_page_texture(r, atlas, path, atlas_channel::Normal, entry.page, s);
    if (entry.diamond) {
      out.uv = entry.uv;
      out.diamond = floor_uvs(entry);
    } else {
      out.uv = block_slot_uv(entry, ts.definition().grid.tile_size);
    }
    return out;
  }
  /// `facing_code()` of the last few normals: a shape has at most some dozen.
  std::optional<int> code_of(vec3 n) const {
    for (const auto& [known, code] : codes_)
      if (known.x == n.x && known.y == n.y && known.z == n.z)
        return code;
    if (codes_.size() >= 32)
      codes_.clear();
    return codes_.emplace_back(n, facing_code(n)).second;
  }
  mutable std::vector<slot_image> images_;
  mutable std::vector<std::pair<vec3, std::optional<int>>> codes_;
  mutable std::vector<block_quad> quads_;

 private:
  color3 color_of(const wall_draw& w) const {
    if (w.building) {
      const auto& c = w.building->group->color;
      return {c[0], c[1], c[2]};
    }
    if (!w.color)
      return kClay;
    return w.color <= palette.size() ? palette[w.color - 1u] : color3{0.5f, 0.5f, 0.5f};
  }
};

bool block_painter::append_picture(const wall_draw& w) const {
  const shown_building shown = building_image(map, w, view);
  if (shown.shows != shown_building::what::picture)
    return shown.shows == shown_building::what::nothing;
  atlas_asset& atlas = *map.cached_atlas();
  const quad_material& material = slot_of(atlas, *map.cached_tileset(), shown.image).material;
  if (!material.albedo)
    return true;
  edges.enter({tile_face::building_south, w.at.level * 4096 + w.cell.y, static_cast<float>(w.cell.x)});
  // One upright card, standing at its height.
  view_2d at = draw;
  at.lift += shown.height;
  const vec2 foot = view.turn(shown.foot);
  vec2 nudge{};
  if (view.whole_pixels) { // a level is no whole number of pixels high
    const vec2 p = at.to_screen_upright(foot, foot);
    nudge = {(std::round(p.x) - p.x) / at.zoom, (std::round(p.y) - p.y) / at.zoom};
  }
  const rect& card = shown.card;
  const vec2 from = foot + card.min + nudge, to = foot + card.max + nudge;
  const vec2 corners[4] = {from, {to.x, from.y}, to, {from.x, to.y}};
  const rect& uv = shown.uv;
  const vec2 uvs[4] = {uv.min, {uv.max.x, uv.min.y}, uv.max, {uv.min.x, uv.max.y}};
  const color4 t = tint(w.judged(), w.at);
  geometry_vertex tmpl{};
  tmpl.emissive = std::clamp(map.emissive(), 0.0f, 1.0f);
  tmpl.r = t.r;
  tmpl.g = t.g;
  tmpl.b = t.b;
  tmpl.a = t.a;
  tmpl.normal_x = shown.mirrored ? -1.0f : 1.0f;
  tmpl.normal_y = 1.0f;
  append_perspective_quad(
      frame, material, at, /*upright=*/true, facing_scale > 0.0f && map.receives_shadows(), foot, corners, uvs, tmpl);
  if (edges.active())
    append_box_edges(w);
  if (!shadow_rec)
    return true;
  // It hides the floor shadows behind it, and receives none: its faces are one
  // picture.
  shadow_receiver rec;
  rec.owner = owner;
  rec.part = block_shadow_part(w.cell, w.at.level);
  rec.receives = false;
  rec.albedo = material.albedo;
  rec.uv_min = uv.min;
  rec.uv_max = uv.max;
  rec.quad = true;
  for (size_t i = 0; i < 4; ++i)
    rec.quad_clip[i] = at.to_clip_upright(foot, corners[i]);
  rec.local = {{from.x, from.y - shown.height}, {to.x, to.y - shown.height}};
  shadow_rec->receive(rec, tint.shown(w.judged(), w.at));
  return true;
}

void block_painter::append_box_edges(const wall_draw& w) const {
  block_quads(quads_, w, view.heading, /*all=*/true, cell_sides_seen(shows, w));
  for (const block_quad& q : quads_)
    edges.add([&](vec2 at) {
      const auto mix = [&](const auto& corner) {
        return (corner[0] * (1.0f - at.x) + corner[1] * at.x) * (1.0f - at.y) +
            (corner[3] * (1.0f - at.x) + corner[2] * at.x) * at.y;
      };
      const vec2 ground = view.turn(mix(q.ground));
      const vec2 clip = draw.to_clip_raised(ground, {ground.x, ground.y - mix(q.heights)});
      geometry_vertex v{};
      v.x = clip.x;
      v.y = clip.y;
      v.a = 1.0f;
      v.normal_x = 1.0f;
      v.w = draw.depth(ground.y);
      return v;
    });
}

void block_painter::append(const wall_draw& w) const {
  if (w.building && !solid_view && append_picture(w))
    return;
  atlas_asset* atlas = map.cached_atlas();
  tileset_asset* ts = map.cached_tileset();
  const float emissive = solid_view ? 1.0f : std::clamp(map.emissive(), 0.0f, 1.0f);
  const bool lit = facing_scale > 0.0f && map.receives_shadows() && !solid_view;
  // Whatever may hide a neighbour alone leaves this block's sides to be seen.
  const bool all = frame.cut || (frame.volumes && !frame.volumes->empty()) || view.near_row;
  wall_draw shown = w;
  if (solid_view) {
    shown.slots.fill(-1);
    shown.color = std::max<uint8_t>(w.color, 1);
    shown.hidden = static_cast<uint8_t>(shown.hidden & ~kCoversTop); // its floor tile is not drawn
  }
  const color4 t = tint(w.judged(), w.at);
  const uint64_t part = block_shadow_part(w.cell, w.at.level);
  const bool round = w.shape->radius > 0.0f || w.shape->foot.size() > 4;
  edges.enter({tile_face::block, w.at.level * 4096 + w.cell.y, static_cast<float>(w.cell.x)});
  block_quads(quads_, shown, view.heading, all, cell_sides_seen(shows, w));
  for (const block_quad& q : quads_) {
    std::array<vec2, 4> ground;
    std::array<vec2, 4> clip;
    for (size_t i = 0; i < 4; ++i) {
      ground[i] = view.turn(q.ground[i]);
      clip[i] = draw.to_clip_raised(ground[i], {ground[i].x, ground[i].y - q.heights[i]});
    }
    // Seen only from outside: its corners then run clockwise on the screen.
    float area = 0.0f;
    for (size_t i = 0; i < 4; ++i)
      area += clip[i].x * clip[(i + 1) % 4].y - clip[(i + 1) % 4].x * clip[i].y;
    if (area * view.size.x * view.size.y <= 1e-2f)
      continue;
    const vec2 across = view.turn_vector({q.normal.x, q.normal.y});
    const vec3 normal{across.x, across.y, q.normal.z};

    quad_material material{frame.white(), {}};
    rect uv{{0.5f, 0.5f}, {0.5f, 0.5f}};
    const std::array<vec2, 4>* diamond = nullptr;
    color3 paint{1.0f, 1.0f, 1.0f};
    if (q.image >= 0) {
      const slot_image& known = slot_of(*atlas, *ts, q.image);
      material = known.material;
      if (!material.albedo)
        continue;
      uv = known.uv;
      if (q.side == tile_face::floor && known.diamond)
        diamond = &*known.diamond;
    } else {
      const float shade = block_form_shade(normal);
      // Lights shade a face by which way it looks; half of the fixed shade
      // keeps the sides apart where one light reaches them all.
      paint = (solid_view ? (w.color ? color_of(w) : kClay) : color_of(w)) *
          (frame.form_shading || solid_view ? shade : 0.5f + 0.5f * shade);
    }
    const std::optional<int> code = lit ? code_of(normal) : std::nullopt;
    geometry_vertex verts[4];
    for (size_t i = 0; i < 4; ++i) {
      geometry_vertex& v = verts[i];
      v = {};
      v.x = clip[i].x;
      v.y = clip[i].y;
      v.u = uv.min.x + (uv.max.x - uv.min.x) * q.uv[i].x;
      v.v = uv.min.y + (uv.max.y - uv.min.y) * q.uv[i].y;
      if (diamond) {
        const vec2 at = (*diamond)[0] + ((*diamond)[1] - (*diamond)[0]) * q.uv[i].x +
            ((*diamond)[3] - (*diamond)[0]) * q.uv[i].y;
        v.u = at.x;
        v.v = at.y;
      }
      v.emissive = emissive;
      v.r = t.r * paint.r;
      v.g = t.g * paint.g;
      v.b = t.b * paint.b;
      v.a = t.a;
      v.normal_x = 1.0f;
      v.w = draw.depth(ground[i].y);
      if (code) {
        v.height = (draw.to_clip(ground[i]).y - clip[i].y) * facing_scale;
        v.upright = kFacingBase + static_cast<float>(*code);
      } else if (q.normal.z > 0.0f && q.heights[i] != 0.0f && view.pitch != view_pitch::side) {
        v.height = q.heights[i];
        v.upright = kRaisedFlat;
      }
    }
    frame.append_quad(material, verts);

    const auto vertex_at = [&](vec2 at) {
      geometry_vertex v = verts[0];
      const auto mix = [&](auto field) {
        return (verts[0].*field * (1.0f - at.x) + verts[1].*field * at.x) * (1.0f - at.y) +
            (verts[3].*field * (1.0f - at.x) + verts[2].*field * at.x) * at.y;
      };
      const vec2 g = (ground[0] * (1.0f - at.x) + ground[1] * at.x) * (1.0f - at.y) +
          (ground[3] * (1.0f - at.x) + ground[2] * at.x) * at.y;
      const float height = (q.heights[0] * (1.0f - at.x) + q.heights[1] * at.x) * (1.0f - at.y) +
          (q.heights[3] * (1.0f - at.x) + q.heights[2] * at.x) * at.y;
      const vec2 p = draw.to_clip_raised(g, {g.x, g.y - height});
      v.x = p.x;
      v.y = p.y;
      v.u = mix(&geometry_vertex::u);
      v.v = mix(&geometry_vertex::v);
      v.height = mix(&geometry_vertex::height);
      v.w = draw.depth(g.y);
      return v;
    };
    // Creases with what stands around the cell: on a whole side of it.
    const std::array<vec2, 4> whole{vec2{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    if (ao && q.side && q.uv == whole && (w.shape->covers & (block_side_bit(*q.side) | kCoversTop))) {
      const face_ref at = *q.side == tile_face::floor ? face_ref{tile_face::floor, w.at.level + 1}
                                                      : face_ref{*q.side, w.at.level};
      append_ao_quads(frame, material, map, *ao, w.cell, at, vertex_at);
    } else if (
        ao && q.side && *q.side != tile_face::floor && std::abs(q.normal.z) < 1e-3f && !w.shape->flat &&
        (ao->mask(w.cell, {*q.side, w.at.level}) & kAoDown)) {
      // Any other upright face, where it stands on the floor beside it.
      const auto [foot, top] = std::minmax_element(q.heights.begin(), q.heights.end());
      const float unit = w.unit, radius = map.ao_radius() * unit;
      const float base = static_cast<float>(w.at.level) * unit;
      if (*foot < base + 1e-3f && std::abs(q.heights[2] - q.heights[3]) < 1e-3f && *top > base) {
        // Left and right of the face, how much of it the band covers and what is left at its upper end.
        const auto upper = [&](float height) {
          return height > radius ? std::pair{radius / height, 0.0f} : std::pair{1.0f, 1.0f - height / radius};
        };
        const auto [left, left_end] = upper(q.heights[0] - base);
        const auto [right, right_end] = upper(q.heights[1] - base);
        const ao_band band{
            {{{0.0f, 1.0f}, {1.0f, 1.0f}, {1.0f, 1.0f - right}, {0.0f, 1.0f - left}}},
            {1.0f, 1.0f, right_end, left_end}};
        append_ao_bands(frame, material, {&band, 1}, map.ao_strength(), vertex_at);
      }
    }
    if (edges.active() && !round)
      edges.add(vertex_at);

    // A top at height 0 is the ground, where the floor shadows lie.
    const bool on_ground = std::all_of(q.heights.begin(), q.heights.end(), [](float h) { return std::abs(h) < 1e-3f; });
    if (!shadow_rec || on_ground)
      continue;
    // Whatever stands up hides the floor shadows behind it, and its upright
    // faces receive their own.
    shadow_receiver rec;
    rec.owner = owner;
    rec.part = part;
    rec.quad = true;
    for (size_t i = 0; i < 4; ++i) {
      rec.quad_clip[i] = {verts[i].x, verts[i].y};
      rec.quad_w[i] = verts[i].w;
    }
    const auto [low, high] = std::minmax_element(q.heights.begin(), q.heights.end());
    const vec2 base = ground[2] - ground[3];
    const bool upright = std::abs(normal.z) < 1e-3f && base.length() > 1e-3f;
    // The mask is a rectangle: a triangle keeps none, or it would spill.
    const bool square = std::abs(q.heights[0] - q.heights[1]) < 1e-3f && std::abs(q.heights[2] - q.heights[3]) < 1e-3f;
    rec.receives = upright && square && map.receives_shadows();
    // The whole face hides what is behind it, whatever its tile leaves out.
    rec.albedo = frame.white();
    rec.uv_min = rec.uv_max = {0.5f, 0.5f};
    if (w.shape->flat && q.image >= 0) { // but it is seen through a flat shape's
      rec.albedo = material.albedo;
      rec.uv_min = {verts[0].u, verts[0].v};
      rec.uv_max = {verts[2].u, verts[2].v};
    }
    if (upright) {
      const float half = base.length() * 0.5f;
      const vec2 middle = (ground[2] + ground[3]) * 0.5f;
      rec.world.tx = middle.x;
      rec.world.ty = middle.y;
      rec.axis = std::abs(base.y) < 1e-3f ? vec2{1.0f, 0.0f} : base / (2.0f * half);
      rec.local = rect{{-half, -*high}, {half, -*low}};
    } else {
      rect bounds;
      for (size_t i = 0; i < 4; ++i) {
        const vec2 at{ground[i].x, ground[i].y - q.heights[i]};
        bounds.min = i ? vec2{std::min(bounds.min.x, at.x), std::min(bounds.min.y, at.y)} : at;
        bounds.max = i ? vec2{std::max(bounds.max.x, at.x), std::max(bounds.max.y, at.y)} : at;
      }
      rec.local = bounds;
    }
    shadow_rec->receive(rec, tint.shown(w.judged(), w.at));
  }
}

} // namespace

void append_wall_quads(
    wish::imgui_renderer& r,
    tilemap_component& map,
    const std::vector<wall_draw>& walls,
    const wish::context& s,
    const view_2d& view,
    frame_builder& frame,
    float facing_scale,
    shadow_layer* shadow_rec,
    const void* owner,
    bool ambient_occlusion) {
  atlas_asset* atlas = map.cached_atlas();
  tileset_asset* ts = map.cached_tileset();
  if (walls.empty())
    return;
  const bool solid_view = frame.solid_map == &map;
  tilemap_ao_cache* ao = prepare_tilemap_ao(map, ts, ambient_occlusion && !solid_view);
  // The world size of a cell; a level is as tall as a cell is deep.
  const vec2 cell_size = map.grid(ts).cell_size();
  const transform2d map_world = map.draw_transform();
  const vec2 cell_world{cell_size.x * map_world.m00, cell_size.y * map_world.m11};
  const std::string atlas_path = ts ? ts->definition().atlas : std::string{};
  const bool has_normal = atlas && !solid_view && atlas->page_count(atlas_channel::Normal) > 0;
  const view_2d draw = view.facing_north();
  const tile_tint tint(map, ts, frame);
  const float emissive = solid_view ? 1.0f : std::clamp(map.emissive(), 0.0f, 1.0f);
  const bool lit_upright = facing_scale > 0.0f && map.receives_shadows() && !solid_view;
  tile_edge_lines edges(frame, map, view);
  const block_painter blocks{
      r, map, s, view, draw, frame, tint, edges, ao, facing_scale, shadow_rec, owner, solid_view};
  for (const wall_draw& w : walls) {
    if (tint.hidden(w.judged(), w.at))
      continue;
    if (w.shape) {
      blocks.append(w);
      continue;
    }
    if (!atlas || !ts)
      continue;
    const atlas_image_entry* entry = &atlas->image(w.image);
    const vec2 a = view.turn(w.left), b = view.turn(w.right);
    // A face is seen only from outside its block.
    if (!w.flat() && !face_in_sight(view, a, b, w.bottom, w.top))
      continue;
    ImTextureID albedo = solid_view
        ? frame.white()
        : resolve_atlas_page_texture(r, *atlas, atlas_path, atlas_channel::Albedo, entry->page, s);
    if (!albedo)
      continue;
    ImTextureID normal = has_normal
        ? resolve_atlas_page_texture(r, *atlas, atlas_path, atlas_channel::Normal, entry->page, s)
        : ImTextureID{};
    color4 t = tint(w.judged(), w.at);
    if (solid_view)
      t = {t.r * kClay.r, t.g * kClay.g, t.b * kClay.b, t.a};
    const float u0 = entry->uv.min.x, u1 = entry->uv.max.x;
    struct corner {
      vec2 ground;
      float height, u, v;
    };
    std::array<corner, 4> corners{{{a, w.top, u0, entry->uv.min.y}, {b, w.top, u1, entry->uv.min.y},
        {b, w.bottom, u1, entry->uv.max.y}, {a, w.bottom, u0, entry->uv.max.y}}};
    if (w.flat()) {
      const std::array<vec2, 4> uvs = floor_uvs(*entry);
      for (size_t i = 0; i < 4; ++i)
        corners[i] = {view.turn(w.ground[i]), w.heights[i], uvs[i].x, uvs[i].y};
    }
    // Along the diagonal every wall stands at an angle: the lighting pass is
    // told which way it faces (lighting.frag.glsl).
    const bool angled = is_diagonal(view.heading) && !w.flat();
    const float facing = !angled ? 1.0f : a.y > b.y ? kFacesRight : kFacesLeft;
    auto vertex_of = [&](const corner& c) {
      const vec2 p = draw.to_clip_raised(c.ground, {c.ground.x, c.ground.y - c.height});
      geometry_vertex v{};
      v.x = p.x;
      v.y = p.y;
      v.u = c.u;
      v.v = c.v;
      v.emissive = emissive;
      v.r = t.r;
      v.g = t.g;
      v.b = t.b;
      v.a = t.a;
      v.normal_x = 1.0f;
      v.w = draw.depth(c.ground.y);
      if (lit_upright && !w.flat()) {
        v.height = (draw.to_clip(c.ground).y - p.y) * facing_scale;
        v.upright = facing;
      } else if (w.flat() && c.height != 0.0f && view.pitch != view_pitch::side) {
        v.height = c.height;
        v.upright = kRaisedFlat;
      }
      return v;
    };
    const geometry_vertex verts[4] = {
        vertex_of(corners[0]), vertex_of(corners[1]), vertex_of(corners[2]), vertex_of(corners[3])};
    const bool along_x = w.at.face == tile_face::south || w.at.face == tile_face::north;
    edges.enter({w.at.face, w.at.level * (w.flat() ? 1 : 0), w.flat() ? 0.0f : along_x ? w.left.y : w.left.x});
    frame.append_quad({albedo, normal}, verts);
    if (ao || edges.active()) {
      // The cell's share of the image, from its bottom left: a floor's image
      // is fitted to the cell, a wall's may reach past it.
      vec2 share{1.0f, 1.0f};
      if (!w.flat()) {
        const float width = std::abs(w.right.x - w.left.x) + std::abs(w.right.y - w.left.y);
        share = {(along_x ? cell_world.x : cell_world.y) / std::max(width, 1e-4f),
            cell_world.y / std::max(w.top - w.bottom, 1e-4f)};
      }
      const auto vertex_at = [&](vec2 at) {
        const float x = at.x * share.x, y = 1.0f - (1.0f - at.y) * share.y;
        const auto mix = [&](auto field) {
          return (corners[0].*field * (1.0f - x) + corners[1].*field * x) * (1.0f - y) +
              (corners[3].*field * (1.0f - x) + corners[2].*field * x) * y;
        };
        return vertex_of({mix(&corner::ground), mix(&corner::height), mix(&corner::u), mix(&corner::v)});
      };
      if (ao && share.x < 1.001f && share.y < 1.001f)
        append_ao_quads(frame, {albedo, normal}, map, *ao, w.cell, w.at, vertex_at);
      edges.add(vertex_at);
      if (w.ramp()) // each ramp is a plane of its own
        edges.flush();
    }
    // A raised floor hides the floor shadows behind it.
    if (shadow_rec && w.flat()) {
      shadow_receiver rec;
      rec.owner = owner;
      rec.receives = false;
      rec.albedo = albedo;
      rec.uv_min = {u0, entry->uv.min.y};
      rec.uv_max = {u1, entry->uv.max.y};
      rec.quad = true;
      rect bounds;
      for (int i = 0; i < 4; ++i) {
        const vec2 shown{corners[i].ground.x, corners[i].ground.y - corners[i].height};
        bounds.min = i ? vec2{std::min(bounds.min.x, shown.x), std::min(bounds.min.y, shown.y)} : shown;
        bounds.max = i ? vec2{std::max(bounds.max.x, shown.x), std::max(bounds.max.y, shown.y)} : shown;
        rec.quad_clip[i] = {verts[i].x, verts[i].y};
        rec.quad_w[i] = verts[i].w;
      }
      rec.local = bounds;
      shadow_rec->receive(rec, tint.shown(w.judged(), w.at));
      continue;
    }
    // A face-on wall hides the floor shadows behind it and receives its own,
    // as do an isometric view's. Side walls (perspective only) are not shadow
    // receivers.
    if (shadow_rec && (angled || std::abs(a.y - b.y) < 1e-3f)) {
      shadow_receiver rec;
      rec.owner = owner;
      rec.part = tile_shadow_part(w.cell) ^ (static_cast<uint64_t>(w.at.face) << 34) ^
          (static_cast<uint64_t>(static_cast<uint8_t>(w.at.level)) << 40);
      rec.world.tx = (a.x + b.x) * 0.5f;
      rec.world.ty = (a.y + b.y) * 0.5f;
      const float half = (b - a).length() * 0.5f;
      // A wall is no billboard: the floor behind it is erased where it is
      // drawn.
      rec.quad = true;
      for (int i = 0; i < 4; ++i) {
        rec.quad_clip[i] = {verts[i].x, verts[i].y};
        rec.quad_w[i] = verts[i].w;
      }
      if (angled) {
        rec.axis = (b - a) / (2.0f * half);
      }
      rec.local = rect{{-half, -w.top}, {half, -w.bottom}};
      rec.uv_min = {u0, entry->uv.min.y};
      rec.uv_max = {u1, entry->uv.max.y};
      rec.albedo = albedo;
      rec.receives = map.receives_shadows();
      shadow_rec->receive(rec, tint.shown(w.judged(), w.at));
    }
  }
}

} // namespace bdg::genie::viewport

#endif // GENIE_SDL3_GPU_ENABLED || GENIE_SDL3_GL_ENABLED

#endif // WISH_IMGUI_ENABLED
