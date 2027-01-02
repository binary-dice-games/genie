// MIT License © 2026 Binary Dice Games
/**
 * @file viewport_picking.cpp
 * @brief Which object is under the pointer, and the pointer events it gets.
 */
#include "src/imgui/viewport_common.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/events/event_manager.hpp"
#include "src/input/input_manager.hpp"
#include "src/logging/genie_log.hpp"
#include "src/math/facing.hpp"
#include "src/math/view_2d.hpp"
#include "src/packaging/vfs.hpp"
#include "src/render/post_chain.hpp"
#include "src/scene/cull_volumes.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/receding_card.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/shown_image.hpp"
#include "src/scene/sort_order.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/text_component.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/tilemap_draw.hpp"
#include "src/scene/vision_component.hpp"
#include "src/scripting/script_manager.hpp"
#include "src/server/genie_context.hpp"
#include "src/vision/vision_manager.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/imgui/asset_preview.hpp"
#endif

#include <context/file_service.hpp>
#include <imgui.h>
#include <stb_image.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#ifdef WISH_IMGUI_ENABLED

namespace bdg::genie::viewport {

using namespace bdg::bison;
namespace wish = bdg::wish;

/// @brief Alpha below this (in [0,1], after multiplying by the mesh's
///        tint alpha) counts as "transparent" for click-to-select purposes
///        -- matching values are treated as fully see-through rather than
///        requiring exact zero, so near-transparent antialiased edge texels
///        don't register as a hit.
constexpr float kAlphaPickThreshold = 0.01f;

/// @brief Which texels of one image are not transparent, kept only for
///        `sample_texture_solid()`: one bit each (spec/66 REN-9). Separate
///        from the GPU texture cache, whose decoders free the pixels once
///        uploaded.
struct image_mask {
  int width = 0;
  int height = 0;
  std::vector<bool> solid; // row-major, top-left origin.
};

/// The masks kept at once, in texels (16 MB of bits). Beyond it the cache is
/// emptied and filled again by the next clicks.
constexpr size_t kMaskBudget = size_t{16} * 1024 * 1024 * 8;

/// @brief Whether the texel at normalized UV (@p u, @p v) of the image at
///        @p path is opaque enough to be picked: alpha above
///        `kAlphaPickThreshold`. (0,0) is the top-left texel, the convention
///        the draw loop's UVs use. Decodes and caches by path under one
///        lock. A failed decode is cached too, so a bad path is not decoded
///        again on every click.
/// @return `std::nullopt` if @p path resolves to no decodable image.
std::optional<bool> sample_texture_solid(const std::string& path, const wish::context& s, float u, float v) {
  struct mask_cache {
    std::unordered_map<std::string, image_mask> images;
    size_t texels = 0;
  };
  static bison::synchronized<mask_cache> cache;
  auto lock = cache.wlock();
  auto it = lock->images.find(path);
  if (it == lock->images.end()) {
    image_mask mask;
    auto full_path =
        wish::file_service::resolve_or_fetch(path, s.resource_dir, s.allow_absolute_paths, s.allow_url_fetch,
            image_extensions());
    if (!full_path.empty()) {
      auto data = vfs::read_all(full_path);
      if (data && !data->empty()) {
        int w = 0, h = 0, channels = 0;
        unsigned char* pixels = stbi_load_from_memory(reinterpret_cast<const unsigned char*>(data->data()),
            static_cast<int>(data->size()), &w, &h, &channels, 4);
        if (pixels) {
          mask.width = w;
          mask.height = h;
          mask.solid.resize(static_cast<size_t>(w) * static_cast<size_t>(h));
          for (size_t i = 0; i < mask.solid.size(); ++i)
            mask.solid[i] = static_cast<float>(pixels[i * 4 + 3]) / 255.0f > kAlphaPickThreshold;
          stbi_image_free(pixels);
        }
      }
    }
    if (lock->texels + mask.solid.size() > kMaskBudget) {
      lock->images.clear();
      lock->texels = 0;
    }
    lock->texels += mask.solid.size();
    it = lock->images.emplace(path, std::move(mask)).first;
  }
  const image_mask& mask = it->second;
  if (mask.width <= 0 || mask.height <= 0)
    return std::nullopt;
  const int px = std::clamp(static_cast<int>(u * static_cast<float>(mask.width)), 0, mask.width - 1);
  const int py = std::clamp(static_cast<int>(v * static_cast<float>(mask.height)), 0, mask.height - 1);
  return mask.solid[static_cast<size_t>(py) * static_cast<size_t>(mask.width) + static_cast<size_t>(px)];
}

/// @brief Whether @p obj's mesh cell counts as a "hit" at @p local_point for
///        click-to-select purposes, factoring in the rendered pixel's
///        transparency (spec/09_editor/DESIGN.md's "Click-to-select and
///        alpha-aware picking" section). If @p obj's mesh shows no image
///        (its own or an animation frame, spec/42_sprite_surface), there's
///        nothing to sample -- picking falls back to mesh-footprint-only behavior (`true`,
///        i.e. solid) rather than rejecting the object, since requiring a
///        texture would silently make every untextured object unselectable.
///        Otherwise computes the same UV the draw loop would render at this
///        cell/point, samples the decoded texture's alpha there, multiplies by
///        the tint alpha (mirrors the draw loop's alpha blend: `final_alpha =
///        texture_alpha * tint_alpha`), and compares against
///        `kAlphaPickThreshold`. @p view is the layer's.
bool object_passes_alpha_test(
    context& gs, object& obj, sprite_component& mesh, const view_2d& view, int cell_index, vec2 local_point) {
  if (!gs.asset_manager)
    return true;

  // The mesh's current image (an animation frame or its own "image"),
  // like the draw loop (resolve_surface() in render_viewport_deferred()) --
  // picking samples whatever is actually on screen this frame.
  const shown_sprite_image shown = shown_image(obj, mesh, gs.asset_manager.get(), &view);
  if (!shown)
    return true;
  const atlas_image_entry* entry = shown.entry;
  const float tint_a = mesh.color().a;
  std::string path = atlas_page_relative_path(*shown.atlas_path, atlas_channel::Albedo, entry->page);
  if (path.empty())
    return true;
  if (mesh.uses_pieces())
    return true; // sliced/tiled/filled: picked by the piece's box

  int32_t cols = mesh.grid_cols();
  int32_t rows = mesh.grid_rows();
  cols = cols > 0 ? cols : 1;
  rows = rows > 0 ? rows : 1;
  int col = cell_index % cols;
  int row = cell_index / cols;

  rect local = shown.place(mesh.local_cell_rect(cell_index));
  float cell_w = local.max.x - local.min.x;
  float cell_h = local.max.y - local.min.y;
  float t_x = cell_w != 0.0f ? std::clamp((local_point.x - local.min.x) / cell_w, 0.0f, 1.0f) : 0.0f;
  float t_y = cell_h != 0.0f ? std::clamp((local_point.y - local.min.y) / cell_h, 0.0f, 1.0f) : 0.0f;
  if (shown.mirrored)
    t_x = 1.0f - t_x;
  float cell_u = (static_cast<float>(col) + t_x) / static_cast<float>(cols);
  float cell_v = (static_cast<float>(row) + t_y) / static_cast<float>(rows);
  // Grid cells subdivide *within* the atlas image's own UV sub-rect, not
  // the full [0,1] page range -- same lerp the draw loops use.
  float u = entry->uv.min.x + cell_u * (entry->uv.max.x - entry->uv.min.x);
  float v = entry->uv.min.y + cell_v * (entry->uv.max.y - entry->uv.min.y);

  const auto solid = sample_texture_solid(path, gs, u, v);
  if (!solid)
    return true; // Unresolvable/undecodable texture -- fall back to mesh-only picking.
  return *solid && tint_a > kAlphaPickThreshold;
}

/// @brief Whether tile image @p image (local rect @p local_rect) of
///        @p map is solid at @p local_point: the atlas page's texel there and
///        the map tint's alpha, like `object_passes_alpha_test()`
///        (spec/30_tilemaps/DESIGN.md section 4.4). Undecodable pages count
///        as solid.
bool tile_passes_alpha_test(
    context& gs, tilemap_component& map, int32_t image, const rect& local_rect, vec2 local_point,
    const std::optional<rect>& part = std::nullopt) {
  atlas_asset* atlas = map.cached_atlas();
  tileset_asset* ts = map.cached_tileset();
  if (!atlas || !ts)
    return true;
  if (image < 0 || image >= atlas->image_count())
    return true;
  const atlas_image_entry* entry = &atlas->image(image);
  std::string path = atlas_page_relative_path(ts->definition().atlas, atlas_channel::Albedo, entry->page);
  float w = local_rect.max.x - local_rect.min.x;
  float h = local_rect.max.y - local_rect.min.y;
  float tx = w != 0.0f ? std::clamp((local_point.x - local_rect.min.x) / w, 0.0f, 1.0f) : 0.0f;
  float ty = h != 0.0f ? std::clamp((local_point.y - local_rect.min.y) / h, 0.0f, 1.0f) : 0.0f;
  const rect uv = part.value_or(entry->uv);
  float u = uv.min.x + tx * (uv.max.x - uv.min.x);
  float v = uv.min.y + ty * (uv.max.y - uv.min.y);
  const auto solid = sample_texture_solid(path, gs, u, v);
  if (!solid)
    return true;
  return *solid && map.color().a > kAlphaPickThreshold;
}

#ifndef GENIE_PLAYER_ONLY
bool building_picture_hit(
    context& gs, tilemap_component& map, const shown_building& picture, const view_2d& view, vec2 screen) {
  view_2d card = view.facing_north();
  card.lift += picture.height;
  const vec2 foot = view.turn(picture.foot);
  const vec2 point = card.to_world_upright(foot, screen) - foot;
  return picture.card.contains(point) && tile_passes_alpha_test(gs, map, picture.image, picture.card, point, picture.uv);
}
#endif

object* find_object_at_point(context& gs, scene& sc, const view_2d& base, vec2 screen_point,
                             const std::function<bool(object&)>& accept,
                             vec2* hit_layer_point, size_t* visited, const slice_cut* cut,
                             const cull_volume_set* volumes) {
  struct candidate {
    object* obj;
    sprite_component* mesh;
    int cell_index;
    vec2 local_point;
    bool is_text = false; ///< Text boxes are solid: no alpha test.
    vec2 layer_point{};   ///< The point in the candidate's layer coordinates.
    int layer_rank = 0;   ///< Layer draw position: larger is in front.
    int sort_pos = 0;     ///< Draw position inside its layer.
    int sub_pos = 0;      ///< Order among one entry's walls; 0 for the rest.
    bool is_wall = false; ///< A wall face: its drawn quad is solid.
    tilemap_component* map = nullptr; ///< A tile hit (spec/30_tilemaps).
    int32_t tile_image = -1;          ///< The tile's atlas image.
    rect tile_rect{};                 ///< The tile's local image rect.
    std::optional<rect> tile_uv;      ///< The part of it that is drawn; none: all.
    layer* lyr = nullptr;             ///< A sprite's layer.
  };
  std::vector<candidate> candidates;
  std::unordered_map<const layer*, int> layer_ranks;

  // Objects are raised by their height (spec/55_side_view).
  const float level_height = sc.cell_size();
  sc.for_each_layer_ordered([&](key_t, layer& lyr) {
    if (!lyr.visible())
      return;
    const int layer_rank = static_cast<int>(layer_ranks.size());
    layer_ranks.emplace(&lyr, layer_rank);
    const cull_volume_set culled = volumes ? volumes->for_layer(lyr) : cull_volume_set{};
    view_2d lview = layer_view(base, lyr);
    const float layer_lift = lview.lift;
    const vec2 world_point = lview.to_world(screen_point);
    // Local points are found through the objects' view-space transforms
    // (spec/53_view_directions 3.1), as they are drawn.
    view_2d north = lview.facing_north();
    const vec2 view_point = north.to_world(screen_point);
    // Under perspective or in a turned view an upright object is drawn away
    // from its ground point, so every object that could cover the point is a
    // candidate (spec/49 3.7).
    const bool tilted = !lview.is_identity() || level_height > 0.0f;
    int walls_found = 0;
    // A wall is hit where its quad is drawn (spec/53_view_directions 3.7).
    auto add_wall_candidate = [&](object& owner, tilemap_component& map, const wall_draw& w, int pos) {
      if (cut && cut->hides() && map.cached_tileset() &&
          face_sliced_out(*cut, map, map.cached_tileset(), w.judged(), w.at))
        return;
      const shown_building picture =
          w.building ? building_image(map, w, lview) : shown_building{};
      if (picture.shows == shown_building::what::nothing)
        return;
      if (picture.shows == shown_building::what::picture) {
        // Hit where its picture is solid, as a sprite.
        view_2d card = north;
        card.lift += picture.height;
        const vec2 foot = lview.turn(picture.foot);
        const vec2 point = card.to_world_upright(foot, screen_point) - foot;
        if (!picture.card.contains(point))
          return;
        candidate c{&owner, nullptr, 0, point, false, world_point, layer_rank, pos};
        c.map = &map;
        c.tile_image = picture.image;
        c.tile_rect = picture.card;
        c.tile_uv = picture.uv;
        c.sub_pos = ++walls_found;
        candidates.push_back(std::move(c));
        return;
      }
      const vec2 a = lview.turn(w.left), b = lview.turn(w.right);
      if (!w.shape && !w.flat() && !face_in_sight(lview, a, b, w.bottom, w.top))
        return;
      auto at = [&](vec2 g, float z) { return north.to_screen_raised(g, {g.x, g.y - z}); };
      vec2 quad[4] = {at(a, w.top), at(b, w.top), at(b, w.bottom), at(a, w.bottom)};
      if (w.flat())
        for (int i = 0; i < 4; ++i)
          quad[i] = at(lview.turn(w.ground[i]), w.heights[i]);
      const auto hit = [&] {
        int left = 0, right = 0;
        for (int i = 0; i < 4; ++i) {
          const vec2 edge = quad[(i + 1) % 4] - quad[i], to = screen_point - quad[i];
          const float cross = edge.x * to.y - edge.y * to.x;
          left += cross < 0.0f;
          right += cross > 0.0f;
        }
        return !(left && right);
      };
      bool found = !w.shape && hit();
      if (w.shape)
        for (const block_quad& q : block_quads(w, lview.heading)) {
          for (size_t i = 0; i < 4; ++i)
            quad[i] = at(lview.turn(q.ground[i]), q.heights[i]);
          found = found || hit();
        }
      if (!found)
        return;
      candidate c{&owner, nullptr, 0, world_point, false, world_point, layer_rank, pos};
      c.map = &map;
      c.is_wall = true;
      c.sub_pos = ++walls_found;
      candidates.push_back(std::move(c));
    };
    rect point_rect{world_point, world_point};
    if (tilted) {
      if (lview.perspective != 0.0f || lview.pitch == view_pitch::side) {
        point_rect = lview.visible_rect();
      } else {
        // What can cover the point stands near it: within the largest box of
        // the layer, and as far again below, where a tall upright card's feet
        // are (spec/66 REN-9). Heights are added by cull_rect().
        const float reach = lyr.widest_extent() * lview.zoom;
        for (const vec2 corner : {vec2{-reach, -reach}, vec2{reach, -reach}, vec2{-reach, 2.0f * reach},
                 vec2{reach, 2.0f * reach}}) {
          const vec2 p = lview.to_world(screen_point + corner);
          point_rect.min = {std::min(point_rect.min.x, p.x), std::min(point_rect.min.y, p.y)};
          point_rect.max = {std::max(point_rect.max.x, p.x), std::max(point_rect.max.y, p.y)};
        }
      }
    }
    if (is_diagonal(lview.heading)) {
      // Cards standing below the screen reach up into it, as when drawing.
      const float margin = kTurnedCullMargin / lview.ground_squash();
      point_rect = {point_rect.min - vec2{margin, margin}, point_rect.max + vec2{margin, margin}};
    }
    if (gs.asset_manager)
      sync_tilemap_geometry(lyr, *gs.asset_manager);
    point_rect = lyr.cull_rect(lview, point_rect);
    std::vector<mesh_cell_ref> cells = lyr.query(point_rect);
    tilemap_visibility tile_vis;
    expand_tilemap_cells(lyr, cells, point_rect, tile_vis, face_view_of(lview), &culled);
    // sort_cells() is a total order, so sorting only the hit cells gives
    // their relative draw order.
    std::optional<float> side_eye;
    if (lview.pitch == view_pitch::side && level_height > 0.0f)
      side_eye = (lview.horizon - lview.lift) / level_height;
    sort_cells(lyr, cells, lview.heading, lview.camera, side_eye, lview.depth_slope(),
        lview.pitch == view_pitch::side);
    for (size_t pos = 0; pos < cells.size(); ++pos) {
      const mesh_cell_ref& cell = cells[pos];
      object* obj = cell.obj;
      // Before any costly test (spec/66 REN-9).
      if (accept && !accept(*obj))
        continue;
      if (cut && cut->hides() && sliced_out(*cut, *obj))
        continue;
      if (culled.alpha_of(*obj) <= 0.0f)
        continue;
      if (visited)
        ++*visited;
      if (lview.near_row && !obj->find_component("TilemapComponent"_key) &&
          lview.in_front(obj->world_transform().apply(object_floor_offset(*obj))))
        continue;
      if (lview.level_height > 0.0f) {
        lview.lift = layer_lift + placed_height(*obj);
        north = lview.facing_north();
      }
      if (cell.cell_index == kTilemapWallCell) {
        if (auto* map = obj->component_as<tilemap_component>())
          for (const wall_draw& w : wall_at(*map, {cell.tile_x, cell.tile_y},
                   {static_cast<tile_face>(cell.face), cell.level}, 0.0))
            add_wall_candidate(*obj, *map, w, static_cast<int>(pos));
        continue;
      }
      if (cell.cell_index == kTilemapCell || cell.cell_index == kTilemapTileCell) {
        auto* map = obj->component_as<tilemap_component>();
        if (!map)
          continue;
        const transform2d world = map->world_transform();
        float det = world.m00 * world.m11 - world.m01 * world.m10;
        if (std::abs(det) < 1e-8f)
          continue;
        const vec2 local_point = lview.view_transform(world, false).inverse().apply(view_point);
        face_view shown = face_view_of(lview);
        std::optional<map_cull> cull;
        if (!culled.empty() && cell.cell_index == kTilemapCell)
          shown.cull = &cull.emplace(culled.for_map(*map));
        // A flat map is ground: its tiles are found at the ground point.
        const rect tile_rect_query = tilted && map->flat_on_ground() ? rect{world_point, world_point} : point_rect;
        auto tiles = cell.cell_index == kTilemapCell
            ? visible_tiles(*map, tile_vis[obj], tile_rect_query, 0.0, shown)
            : tile_at(*map, {cell.tile_x, cell.tile_y}, 0.0, lview.heading);
        // Tiles later in draw order are in front: each is a candidate at
        // its own position, the frontmost tried first below.
        for (size_t t = 0; t < tiles.size(); ++t) {
          // An upright map's tile is a billboard standing on its cell's
          // bottom edge: invert it about its own feet (spec/49 3.4).
          vec2 tile_point = local_point;
          if (tilted && !map->flat_on_ground()) {
            const vec2 pivot = object_floor_offset(*obj); // shared floor of a stack
            const vec2 floor = tile_floor_point(*map, tiles[t].cell, lview.heading) + pivot;
            const transform2d turned = lview.view_transform(world, true, floor);
            tile_point = turned.inverse().apply(north.to_world_upright(turned.apply(floor), screen_point));
          }
          if (!tiles[t].local.contains(tile_point))
            continue;
          if (cut && cut->hides() && map->cached_tileset() &&
              face_sliced_out(*cut, *map, map->cached_tileset(), tiles[t].cell, {}))
            continue;
          candidate c{obj, nullptr, 0, tile_point, false, world_point, layer_rank, static_cast<int>(pos)};
          c.map = map;
          c.tile_image = tiles[t].image;
          c.tile_rect = tiles[t].local;
          // Keep the in-map order below the next sort entry.
          c.sort_pos = static_cast<int>(pos);
          candidates.push_back(std::move(c));
        }
        // A map with one sort entry draws its walls over its floor.
        if (cell.cell_index == kTilemapCell && map->has_structure()) {
          std::vector<wall_draw> walls = visible_walls(*map, tile_vis[obj], 0.0, shown);
          order_walls(*map, walls, lview.heading, lview.camera, {},
              {lview.depth_slope(), lview.pitch == view_pitch::side});
          for (const wall_draw& w : walls)
            add_wall_candidate(*obj, *map, w, static_cast<int>(pos));
        }
        continue;
      }
      auto* mesh = obj->component_as<sprite_component>();
      if (!mesh)
        continue;

      transform2d world = obj->world_transform();
      float det = world.m00 * world.m11 - world.m01 * world.m10;
      if (std::abs(det) < 1e-8f)
        continue; // Degenerate (zero-scale) transform -- nothing to hit-test against.
      const vec2 floor = object_floor_offset(*obj);
      const transform2d turned = lview.view_transform(world, !mesh->flat_on_ground(), floor);
      const transform2d inv_turned = turned.inverse();
      vec2 local_point = inv_turned.apply(view_point);
      if (lview.needs_upright() && !mesh->flat_on_ground())
        local_point = inv_turned.apply(north.to_world_upright(turned.apply(floor), screen_point));
      const shown_sprite_image shown = shown_image(*obj, *mesh, gs.asset_manager.get(), &lview);
      if (lview.needs_upright())
        if (const auto card = receding_card_of(*mesh, shown, turned, floor, lview))
          local_point = inv_turned.apply(card->from_screen(north, screen_point));
      if (!shown.place(mesh->local_cell_rect(cell.cell_index)).contains(local_point))
        continue;

      candidate c{obj, mesh, cell.cell_index, local_point, false, world_point, layer_rank, static_cast<int>(pos)};
      c.lyr = &lyr;
      candidates.push_back(std::move(c));
    }
  });

  // Text components have no mesh cells (so no quad-tree entries): test every
  // text box directly against the point.
  sc.for_each_component<text_component>("TextComponent"_key, [&](layer& lyr, object& obj, text_component& text) {
    if (!lyr.visible() || text.text().empty() || !visible_in_tree(obj) || (accept && !accept(obj)))
      return;
    if (cut && cut->hides() && sliced_out(*cut, obj))
      return;
    if (volumes && volumes->for_layer(lyr).alpha_of(obj) <= 0.0f)
      return;
    transform2d world = obj.world_transform();
    float det = world.m00 * world.m11 - world.m01 * world.m10;
    if (std::abs(det) < 1e-8f)
      return;
    view_2d lview = layer_view(base, lyr);
    if (lview.level_height > 0.0f)
      lview.lift += height_of(obj);
    const vec2 world_point = lview.to_world(screen_point);
    const transform2d turned = lview.view_transform(world, !text.flat_on_ground(), object_floor_offset(obj));
    vec2 local_point = turned.inverse().apply(lview.facing_north().to_world(screen_point));
    if (!text.local_rect().contains(local_point))
      return;
    auto rank = layer_ranks.find(&lyr);
    candidates.push_back({&obj, nullptr, 0, local_point, true, world_point,
        rank == layer_ranks.end() ? 0 : rank->second, std::numeric_limits<int>::max()});
  });

  // Equal positions (tiles of one tilemap entry) keep their reverse
  // insertion order, so a later-drawn tile is tried first.
  std::reverse(candidates.begin(), candidates.end());
  std::stable_sort(candidates.begin(), candidates.end(), [](const candidate& a, const candidate& b) {
    if (a.layer_rank != b.layer_rank)
      return a.layer_rank > b.layer_rank;
    if (a.sort_pos != b.sort_pos)
      return a.sort_pos > b.sort_pos;
    return a.sub_pos > b.sub_pos;
  });

  for (candidate& c : candidates) {
    const bool solid = c.is_text || c.is_wall ||
        (c.map ? tile_passes_alpha_test(gs, *c.map, c.tile_image, c.tile_rect, c.local_point, c.tile_uv)
               : object_passes_alpha_test(
                     gs, *c.obj, *c.mesh, layer_view(base, *c.lyr), c.cell_index, c.local_point));
    if (solid) {
      if (hit_layer_point)
        *hit_layer_point = c.layer_point;
      return c.obj;
    }
  }
  return nullptr;
}

void publish_pointer_events(deferred_capable_renderer& gpu, const wish::ui_element& node, const wish::context& s,
                            const view_2d& base, scene& sc, bool ui_consumed) {
  const auto& gs = static_cast<const context&>(s);
  auto& hovered_by_view = gpu.state<pointer_hover>().by_view;
  // The player's overlay (F12) owns the pointer: scripts see none of it.
  const bool input_captured = gs.input_manager && gs.input_manager->captured();
  if (!gs.script_manager || !gs.event_manager || gs.simulation_now() != context::simulation_state::running ||
      input_captured) {
    hovered_by_view.erase(&node);
    return;
  }
  script_runtime* rt = gs.script_manager->runtime();
  if (rt == nullptr || !rt->any_pointer_listeners())
    return;
  auto& mut_gs = const_cast<context&>(gs);
  vec2 world{};
  std::uint32_t hovered = 0;
  const view_pointer pointer = read_view_pointer(gs);
  if (pointer.inside && !ui_consumed) {
    const vec2 mouse = pointer.screen;
    world = base.to_world(mouse);
    // What cull volumes hide is not in the way (spec/67_cull_volumes).
    const cull_volume_set volumes = gather_cull_volumes(sc);
    if (object* obj = find_object_at_point(mut_gs, sc, base, mouse,
                                           [rt](object& o) { return rt->wants_pointer_events(o.id().id) && sight_alpha(o) > 0.0f; }, &world,
                                           nullptr, nullptr, &volumes))
      hovered = obj->id().id;
  }
  auto params = [&](int32_t button) {
    auto p = std::make_shared<dynamic>();
    // _rkey: scripts receive these as dict keys by name.
    (*p)["button"_rkey] = button;
    (*p)["x"_rkey] = world.x;
    (*p)["y"_rkey] = world.y;
    return dynamic_ptr{p};
  };
  std::uint32_t& last = hovered_by_view[&node];
  if (hovered != last) {
    if (last != 0)
      gs.event_manager->send("pointer_exit"_key, key_t{last}, params(-1));
    if (hovered != 0)
      gs.event_manager->send("pointer_enter"_key, key_t{hovered}, params(-1));
    last = hovered;
  }
  if (hovered != 0) {
    for (int32_t button = 0; button < 3; ++button) {
      if (button == 0 ? pointer.clicked : !pointer.finger && ImGui::IsMouseClicked(button))
        gs.event_manager->send("pointer_click"_key, key_t{hovered}, params(button));
    }
  }
}

} // namespace bdg::genie::viewport

#endif // WISH_IMGUI_ENABLED
