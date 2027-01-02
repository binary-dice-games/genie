// MIT License © 2026 Binary Dice Games
/// @file scene_geometry.cpp
/// @brief build_scene_geometry(): what the layers of a scene draw, in order.
#include "src/imgui/viewport_frame.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/assets/shader_asset.hpp"
#include "src/game_ui/ui_manager.hpp"
#include "src/i18n/localization_manager.hpp"
#include "src/imgui/pipeline_library.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/particle/particle_emitter_component.hpp"
#include "src/particle/particle_manager.hpp"
#include "src/render/quad_emitters.hpp"
#include "src/render/viewport_pipelines.hpp"
#include "src/scene/cull_volumes.hpp"
#include "src/scene/receding_card.hpp"
#include "src/scene/shown_image.hpp"
#include "src/scene/sort_order.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/text_component.hpp"
#include "src/scene/building_index.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/tilemap_draw.hpp"
#include "src/scene/video_component.hpp"
#include "src/scene/vision_component.hpp"
#include "src/video/video_manager.hpp"
#include "src/vision/vision_manager.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/editor/editor_manager.hpp"
#include "src/imgui/viewport_editor.hpp"
#endif

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <unordered_set>
#include <utility>

#if defined(GENIE_SDL3_GPU_ENABLED) || defined(GENIE_SDL3_GL_ENABLED)

namespace bdg::genie::viewport {

using namespace bdg::bison;

namespace {

/// @brief The layer-space bounds of a mesh or text cell of @p obj (masked
///        UI culling); `std::nullopt` for other cells.
std::optional<rect> ui_cell_bounds(object& obj, const mesh_cell_ref& cell) {
  rect local;
  if (cell.cell_index == kTextCell) {
    auto* text = obj.component_as<text_component>();
    if (!text)
      return std::nullopt;
    local = text->local_rect();
  } else if (cell.cell_index < kTilemapWallCell) {
    auto* mesh = obj.component_as<sprite_component>();
    if (!mesh)
      return std::nullopt;
    local = mesh->local_cell_rect(cell.cell_index);
  } else {
    return std::nullopt;
  }
  const transform2d world = obj.draw_transform();
  const vec2 corners[4] = {world.apply(local.min), world.apply({local.max.x, local.min.y}), world.apply(local.max),
      world.apply({local.min.x, local.max.y})};
  rect out{corners[0], corners[0]};
  for (const vec2& c : corners) {
    out.min = {std::min(out.min.x, c.x), std::min(out.min.y, c.y)};
    out.max = {std::max(out.max.x, c.x), std::max(out.max.y, c.y)};
  }
  return out;
}

/// @brief @p world_box (layer space) as a clip-space box under @p view.
rect clip_space_box(const view_2d& view, const rect& world_box) {
  const vec2 a = view.to_clip(world_box.min);
  rect out{a, a};
  // All four corners: an isometric view turns the box into a diamond.
  for (const vec2 corner :
      {vec2{world_box.max.x, world_box.min.y}, world_box.max, vec2{world_box.min.x, world_box.max.y}}) {
    const vec2 p = view.to_clip(corner);
    out.min = {std::min(out.min.x, p.x), std::min(out.min.y, p.y)};
    out.max = {std::max(out.max.x, p.x), std::max(out.max.y, p.y)};
  }
  return out;
}

/// The cell's uv rect inside its image: grid cells subdivide the image
/// proportionally to their (col, row).
rect cell_uv_rect(const sprite_component& m, int cell_index, const rect& uv) {
  int32_t cols = std::max<int32_t>(m.grid_cols(), 1);
  int32_t rows = std::max<int32_t>(m.grid_rows(), 1);
  int col = cell_index % cols;
  int row = cell_index / cols;
  float uv_w = uv.max.x - uv.min.x;
  float uv_h = uv.max.y - uv.min.y;
  return rect{{uv.min.x + uv_w * float(col) / float(cols), uv.min.y + uv_h * float(row) / float(rows)},
      {uv.min.x + uv_w * float(col + 1) / float(cols), uv.min.y + uv_h * float(row + 1) / float(rows)}};
}

/// Every wall face of a map the shadow pass built, and the chunks it covered:
/// drawing filters it rather than building it again.
struct built_walls {
  std::vector<tile_coord> chunks; ///< Sorted by (x, y).
  std::vector<wall_draw> walls;
};

bool by_xy(tile_coord a, tile_coord b) {
  return a.x != b.x ? a.x < b.x : a.y < b.y;
}

/// The state of build_scene_geometry(): of the frame, then of the layer
/// being walked.
class scene_walk {
 public:
  explicit scene_walk(viewport_frame& f)
      : f_(f), r_(f.r), s_(f.s), gs_(f.gs), geometry_(f.geometry), am_(*f.gs.asset_manager) {}

  void run();

 private:
  void begin_motion();
  void add_layer(key_t name, layer& lyr);
  void count_layer(key_t name, layer& lyr, const std::vector<mesh_cell_ref>& cells);
  void collect_casters(const cull_volume_set& volumes);
  void add_sprite_caster(const mesh_cell_ref& cell);
  std::optional<resolved_surface_image> image_of(const sprite_item& item);
  void add_map_casters(object& obj, const std::vector<tile_coord>& chunks, const rect& reach,
      const cull_volume_set& volumes);
  void add_cells(const std::vector<mesh_cell_ref>& cells);
  bool begin_cell(const mesh_cell_ref& cell, const view_2d& lv);
  void record_motion(object& obj, const mesh_cell_ref& cell);
  void add_tiles(const std::vector<mesh_cell_ref>& cells, size_t& ci, tilemap_component& map, const view_2d& lv);
  void add_whole_map(object& obj, tilemap_component& map, const view_2d& lv);
  void add_walls(const std::vector<mesh_cell_ref>& cells, size_t& ci, tilemap_component& map, const view_2d& lv);
  void add_sprite(const mesh_cell_ref& cell, const view_2d& lv);
  sprite_program custom_program(
      shader_asset& shader, const sprite_component& sprite, const resolved_surface_image& image);
  bool awaits_shader(const item_surface& surface);
  void add_receding(const object& obj, const receding_card& card, const quad_material& material, const view_2d& draw,
      const vec2 (&p)[4], const vec2 (&uv)[4], const geometry_vertex& tmpl, bool mark_upright,
      std::optional<float> judged_x);
  void receive_shadow(const sprite_item& item, int cell_index, const transform2d& world, const view_2d& lv,
      const rect& uv, ImTextureID albedo);
  float object_alpha(const object& obj);
  std::optional<texture_filter> filter_of(const mesh_cell_ref& cell) const;
  bool cut_hides() const { return geometry_.cut && geometry_.cut->hides(); }
  /// Clip y to reference-plane units; 0: no facing data.
  float facing_scale() const {
    return f_.settings.sprite_backlight ? 0.5f * float(f_.rh) / f_.view.zoom : 0.0f;
  }

  viewport_frame& f_;
  wish::imgui_renderer& r_;
  const wish::context& s_;
  const context& gs_;
  frame_builder& geometry_;
  asset_manager& am_;
  ImTextureID white_{}, flat_normal_{};
  view_2d base_prev_;             ///< Last frame's base view (motion).
  vec2 distance_range_{0.5f, 4.0f};
  std::vector<block_quad> caster_quads_; ///< Of one block, reused.
  float shadow_reach_ = 0.0f;
  cull_volume_set scene_volumes_;
  std::vector<perf::layer_stats> layer_counts_;
  std::vector<ImTextureID> program_textures_; ///< Of the last custom_program().
  std::vector<uint8_t> program_uniforms_;
  /// The textures of the atlas pages met so far: resolved once a frame.
  struct page_images {
    const atlas_asset* atlas = nullptr;
    int32_t page = -1;
    ImTextureID albedo{}, normal{};
  };
  std::vector<page_images> pages_;
  size_t last_page_ = 0;

  // ── The layer ──
  layer* layer_ = nullptr;
  view_2d lv_;                    ///< Its view.
  const cull_volume_set* volumes_ = nullptr;
  shadow_layer* shadows_ = nullptr; ///< Null: it is outside the shadow mask.
  double tile_time_ = 0.0;
  rect view_rect_;
  tilemap_visibility tile_vis_;
  std::unordered_map<const tilemap_component*, built_walls> shadow_walls_;
  bool sights_ = false;           ///< Sight tracking may fade its objects.
  std::optional<float> side_eye_; ///< A side view under perspective sorts floors by the eye's height.
  /// The last answer of object_alpha(): a sprite's cells come in a row.
  const object* faded_ = nullptr;
  float faded_alpha_ = 1.0f;
};

/// How opaque sight tracking and the cull volumes leave @p obj.
float scene_walk::object_alpha(const object& obj) {
  if (!sights_)
    return volumes_->empty() ? 1.0f : volumes_->alpha_of(obj);
  if (faded_ != &obj) {
    faded_ = &obj;
    faded_alpha_ = sight_alpha(obj) * volumes_->alpha_of(obj);
  }
  return faded_alpha_;
}

/// How the images of @p cell are sampled: as the component that draws it, its
/// layer or the project says; none: as their atlases do
/// (spec/73_texture_filtering/DESIGN.md).
std::optional<texture_filter> scene_walk::filter_of(const mesh_cell_ref& cell) const {
  const auto of = [](const auto* component) {
    return component ? component->filter() : std::optional<texture_filter>{};
  };
  std::optional<texture_filter> own;
  switch (cell.cell_index) {
    case kTilemapCell:
    case kTilemapTileCell:
    case kTilemapWallCell:
      own = of(cell.obj->component_as<tilemap_component>());
      break;
    case kEmitterCell:
      own = of(cell.obj->component_as<particle_emitter_component>());
      break;
    case kTextCell: // text has its own rules
      break;
    default:
      own = of(cell.obj->component_as<sprite_component>());
  }
  if (own)
    return own;
  const auto shared = layer_->filter();
  return shared ? shared : f_.settings.filter;
}

/// The image of a sprite (spec/42_sprite_surface/DESIGN.md section 4): its
/// video's frame, else its atlas image (an animation frame or its own
/// "image"). Null while it is loading. Shared by the draw loop and the shadow
/// casters.
std::optional<resolved_surface_image> scene_walk::image_of(const sprite_item& item) {
  const item_surface& surface = item.surface;
  if (surface.has_video && gs_.video_manager)
    return resolve_video_image(&f_.gpu, *gs_.video_manager, item.at.obj->id());
  if (surface.plain)
    return resolved_surface_image{white_, {}, {{0.0f, 0.0f}, {1.0f, 1.0f}}};
  const atlas_image_entry* entry = surface.shown.entry;
  if (!entry)
    return std::nullopt;
  const auto is_page = [&](const page_images& p) { return p.atlas == surface.shown.atlas && p.page == entry->page; };
  if (last_page_ >= pages_.size() || !is_page(pages_[last_page_])) {
    last_page_ = static_cast<size_t>(std::find_if(pages_.begin(), pages_.end(), is_page) - pages_.begin());
    if (last_page_ == pages_.size()) {
      page_images& page = pages_.emplace_back(page_images{surface.shown.atlas, entry->page});
      if (const auto image = resolve_atlas_image(r_, *surface.shown.atlas, *surface.shown.atlas_path, *entry, s_)) {
        page.albedo = image->albedo;
        page.normal = image->normal;
      }
    }
  }
  const page_images& page = pages_[last_page_];
  if (!page.albedo)
    return std::nullopt;
  return resolved_surface_image{page.albedo, page.normal, entry->uv};
}

/// Prepares the aux data of the chain's motion/depth/mask inputs (spec/34
/// DESIGN 3.5).
void scene_walk::begin_motion() {
  if (!f_.plan->runs || !f_.plan->needs_aux)
    return;
  aux_recorder& aux = geometry_.aux;
  aux.track_motion = f_.plan->needs_motion;
  f_.motion = &post_motion_history_of(f_.gpu, f_.state_key);
  if (f_.motion->generation != f_.post_generation) {
    *f_.motion = post_motion_history{};
    f_.motion->generation = f_.post_generation;
  }
  aux.has_prev = f_.motion->has_prev;
  base_prev_ = aux.has_prev ? f_.motion->base_prev : f_.view;
  if (f_.camera.component)
    distance_range_ = f_.camera.component->distance_range();
  geometry_.record_aux(true);
}

void scene_walk::run() {
  flat_normal_ = f_.gpu.create_solid_texture(128, 128, 255, 255);
  white_ = f_.gpu.create_solid_texture(255, 255, 255, 255);
  // The geometry's storage is kept between frames.
  const gpu_pipeline_id pipeline = pipeline_library::builtin(
      f_.gpu, pipeline_key(pipeline_kind::geometry), [&] { return geometry_pipeline_desc(); });
  geometry_.begin(pipeline, white_, f_.settings.batch_textures, &f_.gpu);
  if (f_.measured)
    geometry_.stats = &f_.stats;
  // Only what an ambient light (or none) reaches looks flat without it.
  geometry_.form_shading = true;
  for (int32_t i = 0; i < f_.lights.uniforms.light_count; ++i)
    geometry_.form_shading = geometry_.form_shading && f_.lights.uniforms.lights[i].light_type == 2;
  begin_motion();
  for (const shadow_light& l : f_.lights.shadows)
    shadow_reach_ = std::max(shadow_reach_, l.desc.max_length);
#ifndef GENIE_PLAYER_ONLY
  if (!f_.game_view && !f_.offscreen && gs_.editor_manager) {
    geometry_.cut = make_slice_cut(const_cast<context&>(gs_), f_.sc);
    const editor_manager& em = *gs_.editor_manager;
    const auto target = selected_tilemap(const_cast<context&>(gs_), /*blocks=*/true);
    if (target && (em.show_tile_edges() || (em.show_block_guides() && !em.blocks_mode())))
      geometry_.edges = {target->map, white_};
    if (target && em.blocks_mode() && !em.show_block_tiles() && target->map->takes_structure(target->ts))
      geometry_.solid_map = target->map;
  }
#endif
  // What the cull volumes hide (spec/67_cull_volumes): in the game's own
  // views, and in Scene views that preview them.
#ifndef GENIE_PLAYER_ONLY
  const bool cull_preview = gs_.editor_manager && gs_.editor_manager->cull_preview();
#else
  const bool cull_preview = false;
#endif
  if (!f_.offscreen && (f_.game_view || cull_preview))
    scene_volumes_ = gather_cull_volumes(f_.sc, /*settled=*/!f_.game_view);

  f_.sc.for_each_layer_ordered([&](key_t name, layer& lyr) { add_layer(name, lyr); });

  if (f_.measured) {
    perf::monitor::instance().set_layers(std::move(layer_counts_));
    f_.count(perf::counter_id::overdraw, f_.stats.overdraw);
    f_.count(perf::counter_id::textures_bound, static_cast<double>(f_.stats.textures.size()));
    for (const geometry_list* list : {&geometry_.main, &geometry_.overlay}) {
      f_.count(perf::counter_id::vertices, static_cast<double>(list->vertices.size()));
      f_.count(perf::counter_id::triangles, static_cast<double>(list->vertices.size() / 2));
    }
    for (const shadow_layer& record : f_.shadow_layers)
      f_.count(perf::counter_id::shadow_casters, static_cast<double>(record.casters.size()));
  }
}

void scene_walk::add_layer(key_t name, layer& lyr) {
  if (!lyr.visible() || (f_.offscreen && f_.offscreen->skip_screen_space && lyr.screen_space())) {
    if (f_.measured)
      count_layer(name, lyr, {});
    return;
  }
  layer_ = &lyr;
  // Layers drawn after post-processing (spec/34 DESIGN 3.9) go to the overlay
  // list, drawn into its own G-buffer after the main lighting pass; with no
  // chain they draw in place like any layer. They have no aux data.
  const bool overlay_layer = f_.plan->runs && lyr.after_post_processing();
  geometry_.set_overlay(overlay_layer);
  geometry_.set_haze(lyr.haze());
  const cull_volume_set volumes = scene_volumes_.for_layer(lyr);
  volumes_ = &volumes;
  geometry_.volumes = volumes.empty() ? nullptr : &volumes;
  faded_ = nullptr;
  sights_ = f_.game_view && lyr.has_component("SightTargetComponent"_key);

  lv_ = layer_view(f_.view, lyr);
  // Tilemap geometry first: both the shadow casters and the draw list
  // query the layer.
  sync_tilemap_geometry(lyr, am_);
  tile_time_ = f_.time();
  shadow_walls_.clear();
  shadows_ = nullptr;
  if (!f_.lights.shadows.empty() && !overlay_layer)
    collect_casters(volumes);

  if (geometry_.recording_aux()) {
    aux_recorder& aux = geometry_.aux;
    aux.lv = lv_;
    aux.lv_prev = layer_view(base_prev_, lyr);
    const float distance = lyr.screen_space() ? 1.0f : lyr.camera_distance();
    const float span = std::max(distance_range_.y - distance_range_.x, 1e-4f);
    aux.depth = std::clamp((distance - distance_range_.x) / span, 0.0f, 1.0f);
  }

  // Every layer draws in sort_cells() order, the only thing that decides
  // overlap; emitters join as kEmitterCell cells so their particles are
  // drawn (and lit) as geometry at their object's place
  // (spec/28_unified_deferred_rendering/DESIGN.md section 3.6).
  std::optional<perf::scope> cull_scope;
  if (!f_.offscreen)
    cull_scope.emplace(perf::system_id::cull_sort);
  // In a turned view billboards reach outside their culling cells in a
  // world direction the cells do not cover: query with a margin.
  view_rect_ = lv_.visible_rect();
  if (lv_.heading != view_heading::north) {
    const float margin = kTurnedCullMargin / lv_.ground_squash();
    view_rect_.min = view_rect_.min - vec2{margin, margin};
    view_rect_.max = view_rect_.max + vec2{margin, margin};
  }
  const rect seen_rect = view_rect_;
  view_rect_ = lyr.cull_rect(lv_, view_rect_);
  std::vector<mesh_cell_ref> cells = lyr.query(view_rect_);
  tile_vis_.clear();
  face_view faces = face_view_of(lv_);
  faces.screen = lv_;
  expand_tilemap_cells(lyr, cells, view_rect_, tile_vis_, faces, &volumes);
  if (gs_.particle_manager)
    add_emitter_cells(lyr, *gs_.particle_manager, lv_, cells);
  add_text_cells(lyr, lv_, seen_rect, cells);
  // Before sorting: what is hidden costs nothing further on.
  if (!volumes.empty())
    std::erase_if(cells, [&](const mesh_cell_ref& c) { return object_alpha(*c.obj) <= 0.0f; });
  side_eye_.reset();
  if (lv_.pitch == view_pitch::side && lv_.level_height > 0.0f)
    side_eye_ = (lv_.horizon - lv_.lift) / lv_.level_height;
  sort_cells(lyr, cells, lv_.heading, lv_.camera, side_eye_, lv_.depth_slope(), lv_.pitch == view_pitch::side);
  cull_scope.reset();
  if (f_.measured)
    count_layer(name, lyr, cells);

  add_cells(cells);
  geometry_.volumes = nullptr;
}

void scene_walk::count_layer(key_t name, layer& lyr, const std::vector<mesh_cell_ref>& cells) {
  const size_t total = lyr.object_count();
  std::unordered_set<const object*> seen;
  f_.count(perf::counter_id::objects_total, static_cast<double>(total));
  if (layer_ == &lyr) { // it is drawn
    for (const mesh_cell_ref& c : cells)
      seen.insert(c.obj);
    // Drawable: objects the culling index holds, plus those whose geometry
    // is built per frame.
    size_t drawable = lyr.mesh_object_count();
    for (const char* kind : {"TextComponent", "ParticleEmitterComponent", "TilemapComponent"})
      lyr.for_each_component<component>(bison::key_t{kind}, [&](object&, component&) { ++drawable; });
    drawable = std::min(std::max(drawable, seen.size()), total);
    f_.count(perf::counter_id::objects_drawable, static_cast<double>(drawable));
    f_.count(perf::counter_id::objects_visible, static_cast<double>(seen.size()));
    f_.count(perf::counter_id::cells_drawn, static_cast<double>(cells.size()));
  }
  layer_counts_.push_back({bison::lookup_registered_key_name(name.id).value_or(std::to_string(name.id)),
      static_cast<int32_t>(total), static_cast<int32_t>(seen.size())});
}

// ── Shadow casters ──────────────────────────────────────────────────────────

void scene_walk::collect_casters(const cull_volume_set& volumes) {
  std::optional<perf::scope> casters_scope;
  if (!f_.offscreen)
    casters_scope.emplace(perf::system_id::shadows);
  shadows_ = &f_.shadow_layers.emplace_back();
  // Shadow records are in view space, drawn through the north view; from
  // the side that is the vertical plane, drawn flat (spec/55_side_view).
  shadows_->view = lv_.facing_north();
  if (lv_.pitch == view_pitch::side)
    shadows_->view = view_2d{lv_.camera, lv_.zoom, lv_.size, lv_.origin};
  // Casters just outside the viewport still throw shadows into it.
  rect reach = lv_.visible_rect();
  reach.min = reach.min - vec2{shadow_reach_, shadow_reach_};
  reach.max = reach.max + vec2{shadow_reach_, shadow_reach_};
  // Upright tilemaps cast one card per tile (spec/33 section 5.3).
  std::unordered_map<object*, std::vector<tile_coord>> caster_chunks;
  reach = layer_->cull_rect(lv_, reach);
  for (const mesh_cell_ref& c : layer_->query(reach)) {
    if (c.cell_index == kTilemapChunkCell)
      caster_chunks[c.obj].push_back({c.tile_x, c.tile_y});
    else if (c.cell_index < kTilemapTileCell)
      add_sprite_caster(c);
  }
  for (auto& [obj, chunks] : caster_chunks)
    add_map_casters(*obj, chunks, reach, volumes);
}

void scene_walk::add_sprite_caster(const mesh_cell_ref& c) {
  object& obj = *c.obj;
  const sprite_item item = layer_->surfaced_item(c.item, am_, lv_);
  const item_surface& surface = item.surface;
  if (!surface.sprite || !surface.casts || surface.flat || !visible_in_tree(obj) || awaits_shader(surface))
    return;
  const float alpha = object_alpha(obj);
  if (alpha <= 0.0f)
    return;
  const vec2 floor = item.at.floor;
  if (lv_.pitch == view_pitch::side && !in_focus_row(lv_, item.at.draw.apply(floor), lv_.level_height))
    return;
  if (cut_hides() && sliced_out(*geometry_.cut, obj))
    return;
  const auto image = image_of(item);
  if (!image)
    return;
  const rect uv = cell_uv_rect(*surface.sprite, c.cell_index, image->uv);
  const transform2d world = lv_.pitch == view_pitch::side
      ? shadow_plane_transform(lv_, obj, lv_.lift + item.at.height)
      : lv_.view_transform(item.at.draw, true, floor);
  shadow_caster caster;
  const auto card = surface.depth > 0.0f
      ? receding_card_of(*surface.sprite, surface.shown, world, floor, lv_)
      : std::nullopt;
  if (card) {
    // A board along its depth, whatever holes the picture has.
    const float x = world.apply(floor).x, depth = 2.0f * (card->near_y - world.apply(floor).y);
    if (c.cell_index == 0 &&
        make_wall_shadow_caster({x, card->near_y}, {x, card->near_y - depth}, 0.0f, card->height, &obj, 0, 0.5f, 0.5f,
            0.5f, 0.5f, white_, caster)) {
      caster.alpha = alpha;
      shadows_->casters.push_back(caster);
    }
    return;
  }
  if (make_shadow_caster(
          *surface.sprite, c.cell_index, world, &obj, uv.min, uv.max, image->albedo, caster, floor, surface.shown)) {
    caster.alpha = alpha;
    shadows_->casters.push_back(caster);
  }
}

void scene_walk::add_map_casters(
    object& obj, const std::vector<tile_coord>& chunks, const rect& reach, const cull_volume_set& volumes) {
  auto* map = obj.component_as<tilemap_component>();
  // A map's floor is flat; only its wall faces cast. From the side its faces
  // are the ground the game stands on, not casters.
  if (lv_.pitch == view_pitch::side || !map || !map->casts_shadows() ||
      (map->flat_on_ground() && !map->has_structure()) || !visible_in_tree(obj))
    return;
  const float alpha = object_alpha(obj);
  if (alpha <= 0.0f)
    return;
  auto* atlas = map->cached_atlas();
  auto* ts = map->cached_tileset();
  const std::string atlas_path = ts ? ts->definition().atlas : std::string{};
  if (map->has_structure()) {
    // One card per face; a stack's cards join into one tall shadow.
    built_walls& built = shadow_walls_[map];
    built.chunks = chunks;
    std::sort(built.chunks.begin(), built.chunks.end(), by_xy);
    built.walls = visible_walls(*map, chunks, tile_time_);
    const map_cull cull = volumes.for_map(*map);
    for (const wall_draw& wall : built.walls) {
      if (wall.flat() || (wall.building && wall.building->group->shadow == building_shadow::None))
        continue;
      const float shown = cull.alpha(wall.judged(), wall.at);
      if (shown <= 0.0f)
        continue;
      if (cut_hides() && face_sliced_out(*geometry_.cut, *map, ts, wall.judged(), wall.at))
        continue;
      if (wall.shape) {
        const vec2 centre = lv_.turn(wall.origin + wall.size * 0.5f);
        const uint64_t part = block_shadow_part(wall.cell, wall.at.level);
        if (wall.shape->flat) {
          // One card with the picture's outline, whichever side the light is on.
          const auto quads = block_quads(wall, lv_.heading, /*all=*/true);
          if (quads.empty() || (quads[0].image >= 0 && (!atlas || !ts)))
            continue;
          const block_quad& q = quads[0];
          rect uv{{0.5f, 0.5f}, {0.5f, 0.5f}};
          ImTextureID albedo = white_;
          if (q.image >= 0) {
            const atlas_image_entry& entry = atlas->image(q.image);
            albedo = resolve_atlas_page_texture(r_, *atlas, atlas_path, atlas_channel::Albedo, entry.page, s_);
            uv = block_slot_uv(entry, ts->definition().grid.tile_size);
          }
          const auto u = [&](size_t i) { return uv.min.x + (uv.max.x - uv.min.x) * q.uv[i].x; };
          const auto v = [&](size_t i) { return uv.min.y + (uv.max.y - uv.min.y) * q.uv[i].y; };
          shadow_caster caster;
          if (albedo && q.heights[0] > 1e-3f &&
              make_wall_shadow_caster(lv_.turn(q.ground[3]), lv_.turn(q.ground[2]), q.heights[3], q.heights[0], &obj,
                  part, u(3), u(2), v(3), v(0), albedo, caster)) {
            caster.alpha = alpha * shown;
            shadows_->casters.push_back(caster);
          }
          continue;
        }
        if (wall.building && wall.building->group->shadow == building_shadow::Picture && geometry_.solid_map != map) {
          const shown_building picture = building_image(*map, wall, lv_);
          if (picture.shows == shown_building::what::nothing)
            continue;
          if (picture.shows == shown_building::what::picture) {
            const vec2 near = wall.origin;
            const vec2 far = near + vec2{wall.size.x * static_cast<float>(wall.shape->cells[0]),
                                        wall.size.y * static_cast<float>(wall.shape->cells[1])};
            const std::array<vec2, 4> footprint{
                lv_.turn(near), lv_.turn({far.x, near.y}), lv_.turn(far), lv_.turn({near.x, far.y})};
            const ImTextureID albedo =
                resolve_atlas_page_texture(r_, *atlas, atlas_path, atlas_channel::Albedo, picture.entry->page, s_);
            shadow_caster caster;
            if (albedo && make_picture_shadow_caster(footprint, lv_.turn(picture.foot), picture.card, picture.height,
                              lv_.ground_squash(), picture.uv, &obj, part, albedo, caster)) {
              caster.alpha = alpha * shown;
              shadows_->casters.push_back(caster);
            }
            continue;
          }
        }
        block_quads(caster_quads_, wall, lv_.heading, /*all=*/false, /*seen=*/0xff);
        for (const block_quad& q : caster_quads_) {
          // Underneath, or below the ground the shadows lie on.
          if (q.normal.z < -0.5f || *std::max_element(q.heights.begin(), q.heights.end()) < 1e-3f)
            continue;
          std::array<vec2, 4> ground;
          std::transform(q.ground.begin(), q.ground.end(), ground.begin(), [&](vec2 p) { return lv_.turn(p); });
          const vec2 out = lv_.turn_vector({q.normal.x, q.normal.y});
          shadow_caster caster = make_block_shadow_caster(
              ground, q.heights, {out.x, out.y, q.normal.z}, centre, &obj, part, white_);
          caster.alpha = alpha * shown;
          shadows_->casters.push_back(caster);
        }
        continue;
      }
      if (!atlas || !ts)
        continue;
      const atlas_image_entry& entry = atlas->image(wall.image);
      const ImTextureID albedo =
          resolve_atlas_page_texture(r_, *atlas, atlas_path, atlas_channel::Albedo, entry.page, s_);
      if (!albedo)
        continue;
      const uint64_t part = tile_shadow_part(wall.cell) ^ (static_cast<uint64_t>(wall.at.face) << 34) ^
          (static_cast<uint64_t>(static_cast<uint8_t>(wall.at.level)) << 40);
      shadow_caster caster;
      if (make_wall_shadow_caster(lv_.turn(wall.left), lv_.turn(wall.right), wall.bottom, wall.top, &obj, part,
              entry.uv.min.x, entry.uv.max.x, entry.uv.max.y, entry.uv.min.y, albedo, caster)) {
        caster.alpha = alpha * shown;
        shadows_->casters.push_back(caster);
      }
    }
    return;
  }
  if (!atlas || !ts)
    return;
  // A tile sprite is cut as one object.
  if (cut_hides() && sliced_out(*geometry_.cut, obj))
    return;
  const transform2d map_world = map->draw_transform();
  const vec2 pivot = object_floor_offset(obj);
  for (const tile_draw& tile : visible_tiles(*map, chunks, reach, tile_time_, lv_.heading)) {
    if (cut_hides() && face_sliced_out(*geometry_.cut, *map, ts, tile.cell, {}))
      continue;
    const transform2d tile_world = lv_.heading == view_heading::north
        ? map_world
        : lv_.view_transform(map_world, true, tile_floor_point(*map, tile.cell, lv_.heading) + pivot);
    const atlas_image_entry& entry = atlas->image(tile.image);
    const ImTextureID albedo =
        resolve_atlas_page_texture(r_, *atlas, atlas_path, atlas_channel::Albedo, entry.page, s_);
    if (!albedo)
      continue;
    shadow_caster caster;
    if (make_tile_shadow_caster(
            *map, tile.cell, tile.local, tile_world, &obj, entry.uv.min, entry.uv.max, albedo, caster)) {
      caster.alpha = alpha;
      shadows_->casters.push_back(caster);
    }
  }
}

// ── The draw list ───────────────────────────────────────────────────────────

/// Sets the draw state of @p cell's object. False: nothing of it shows.
bool scene_walk::begin_cell(const mesh_cell_ref& cell, const view_2d& lv) {
  object& obj = *cell.obj;
  // Objects in a hidden row (tilemaps cull face by face).
  if (lv.near_row && !obj.component_as<tilemap_component>() &&
      lv.in_front(obj.draw_transform().apply(object_floor_offset(obj))))
    return false;
  // Objects unseen by their viewers fade out in the game's own view.
  // Those the cull volumes hide are gone from the list already.
  const float seen_alpha = object_alpha(obj);
  if (seen_alpha <= 0.0f)
    return false;
  if (shadows_)
    shadows_->object_alpha = seen_alpha;
  // Objects outside the sliced part of the grid (maps cull face by face).
  const float cut_alpha = geometry_.cut && sliced_out(*geometry_.cut, obj) ? geometry_.cut->alpha : 1.0f;
  if (cut_alpha <= 0.0f)
    return false;
  geometry_.set_fade(seen_alpha * cut_alpha);
  geometry_.set_filter(filter_of(cell));
  // UI masks (spec/44_game_ui section 9.3): a cell under a mask draws
  // with its clip as a scissor; one wholly outside it is culled.
  std::optional<rect> clip;
  if (const rect* world_clip = gs_.ui_manager ? gs_.ui_manager->clip_of(f_.sc, obj) : nullptr) {
    if (!(world_clip->min.x < world_clip->max.x && world_clip->min.y < world_clip->max.y))
      return false;
    if (auto bounds = ui_cell_bounds(obj, cell); bounds && !bounds->intersects(*world_clip))
      return false;
    clip = clip_space_box(lv, *world_clip);
  }
  geometry_.set_clip(clip);
  if (geometry_.recording_aux())
    record_motion(obj, cell);
  return true;
}

/// The object's motion since last frame and its mask channels.
void scene_walk::record_motion(object& obj, const mesh_cell_ref& cell) {
  aux_recorder& aux = geometry_.aux;
  const transform2d now = obj.draw_transform();
  const uint64_t id = static_cast<uint64_t>(obj.id());
  const auto prev = f_.motion->transforms.find(id);
  aux.object_moved = prev != f_.motion->transforms.end();
  if (aux.object_moved)
    aux.now_to_prev = transform2d::compose(prev->second, now.inverse());
  f_.transforms[id] = now;
  aux.mask = color3{0.0f, 0.0f, 0.0f};
  if (cell.cell_index == kTilemapCell || cell.cell_index == kTilemapTileCell || cell.cell_index == kTilemapWallCell)
    return;
  const char* mask_owner = cell.cell_index == kEmitterCell ? "ParticleEmitterComponent" : "SpriteComponent";
  if (component* owner = obj.find_component(bison::key_t{mask_owner})) {
    if (auto* f = owner->findField("post_mask"_key))
      aux.mask = static_cast<color3>(color3_field_view(const_cast<field&>(*f)));
  }
}

void scene_walk::add_cells(const std::vector<mesh_cell_ref>& cells) {
  for (size_t ci = 0; ci < cells.size(); ++ci) {
    const mesh_cell_ref& cell = cells[ci];
    object& obj = *cell.obj;
    // This object's view: raised by its height.
    view_2d lv = lv_;
    float height = 0.0f;
    if (lv.level_height > 0.0f)
      height = cell.item == mesh_cell_ref::kNoItem ? placed_height(obj) : layer_->placement(cell.item).height;
    lv.lift += height;
    geometry_.raise = lv.pitch == view_pitch::side ? 0.0f : height;
    if (!begin_cell(cell, lv))
      continue;
    const size_t quads = f_.stats.quads;
    switch (cell.cell_index) {
      case kTilemapCell:
        if (auto* map = obj.component_as<tilemap_component>())
          add_whole_map(obj, *map, lv);
        break;
      case kTilemapTileCell:
        if (auto* map = obj.component_as<tilemap_component>())
          add_tiles(cells, ci, *map, lv);
        break;
      case kTilemapWallCell:
        if (auto* map = obj.component_as<tilemap_component>())
          add_walls(cells, ci, *map, lv);
        break;
      case kTextCell:
        if (auto* text = obj.component_as<text_component>())
          append_text_quads(f_.gpu, s_, am_, gs_.localization_manager.get(), obj, *text, lv, geometry_);
        f_.count(perf::counter_id::text_glyphs, static_cast<double>(f_.stats.quads - quads));
        break;
      case kEmitterCell:
        if (auto* emitter = obj.component_as<particle_emitter_component>())
          append_emitter_particle_quads(
              r_, obj, *emitter, am_, s_, *gs_.particle_manager, lv, geometry_);
        f_.count(perf::counter_id::particles_drawn, static_cast<double>(f_.stats.quads - quads));
        break;
      default:
        add_sprite(cell, lv);
    }
  }
  geometry_.raise = 0.0f;
}

/// The tiles of one map sorted next to each other draw in one call: a floor
/// of a YSort layer is a run of thousands.
void scene_walk::add_tiles(
    const std::vector<mesh_cell_ref>& cells, size_t& ci, tilemap_component& map, const view_2d& lv) {
  std::vector<tile_coord> run{{cells[ci].tile_x, cells[ci].tile_y}};
  const object* obj = cells[ci].obj;
  while (ci + 1 < cells.size() && cells[ci + 1].obj == obj && cells[ci + 1].cell_index == kTilemapTileCell) {
    ++ci;
    run.push_back({cells[ci].tile_x, cells[ci].tile_y});
  }
  const std::vector<tile_draw> tiles = tiles_at(map, run, tile_time_, lv.heading);
  f_.count(perf::counter_id::tiles_drawn, static_cast<double>(tiles.size()));
  append_tile_quads(
      r_, map, tiles, s_, lv, geometry_, shadows_, facing_scale(), f_.settings.ambient_occlusion);
}

/// As add_tiles(): a run of the map's wall faces draws in one call.
void scene_walk::add_walls(
    const std::vector<mesh_cell_ref>& cells, size_t& ci, tilemap_component& map, const view_2d& lv) {
  const object* obj = cells[ci].obj;
  const auto ref_of = [](const mesh_cell_ref& c) {
    return wall_ref{{c.tile_x, c.tile_y}, {static_cast<tile_face>(c.face), c.level}};
  };
  std::vector<wall_ref> run{ref_of(cells[ci])};
  while (ci + 1 < cells.size() && cells[ci + 1].obj == obj && cells[ci + 1].cell_index == kTilemapWallCell)
    run.push_back(ref_of(cells[++ci]));
  const std::vector<wall_draw> walls = walls_at(map, run, tile_time_, geometry_.solid_map == &map);
  f_.count(perf::counter_id::tiles_drawn, static_cast<double>(walls.size()));
  append_wall_quads(
      r_, map, walls, s_, lv, geometry_, facing_scale(), shadows_, obj, f_.settings.ambient_occlusion);
}

void scene_walk::add_whole_map(object& obj, tilemap_component& map, const view_2d& lv) {
  face_view shown = face_view_of(lv);
  shown.solid = geometry_.solid_map == &map;
  shown.screen = lv;
  std::optional<map_cull> cull;
  if (!volumes_->empty())
    shown.cull = &cull.emplace(volumes_->for_map(map));
  const std::vector<tile_coord>& chunks = tile_vis_[&obj];
  const std::vector<tile_draw> tiles = visible_tiles(map, chunks, view_rect_, tile_time_, shown);
  f_.count(perf::counter_id::tiles_drawn, static_cast<double>(tiles.size()));
  const auto append_floor = [&] {
    append_tile_quads(
        r_, map, tiles, s_, lv, geometry_, shadows_, facing_scale(), f_.settings.ambient_occlusion);
  };
  if (!map.has_structure()) {
    append_floor();
    return;
  }
  // A map with one sort entry draws its walls over its floor, and what is
  // under the floor before it.
  const auto built = shadow_walls_.find(&map);
  const bool covered = !shown.solid && built != shadow_walls_.end() && std::all_of(chunks.begin(), chunks.end(), [&](tile_coord c) {
    return std::binary_search(built->second.chunks.begin(), built->second.chunks.end(), c, by_xy);
  });
  std::vector<wall_draw> walls = covered ? filter_walls(built->second.walls, chunks, shown)
                                         : visible_walls(map, chunks, tile_time_, shown);
  const size_t under = order_walls(map, walls, lv.heading, lv.camera, side_eye_,
      {lv.depth_slope(), lv.pitch == view_pitch::side});
  f_.count(perf::counter_id::tiles_drawn, static_cast<double>(walls.size()));
  const auto split = walls.begin() + static_cast<std::ptrdiff_t>(under);
  const auto append_walls = [&](const std::vector<wall_draw>& faces) {
    append_wall_quads(
        r_, map, faces, s_, lv, geometry_, facing_scale(), shadows_, &obj, f_.settings.ambient_occlusion);
  };
  if (under > 0)
    append_walls({walls.begin(), split});
  append_floor();
  append_walls(under > 0 ? std::vector<wall_draw>{split, walls.end()} : walls);
}

/// The pipeline, textures and uniforms of a sprite with its own shader
/// (spec/07_rendering/DESIGN.md's "Sprite shaders" section). Without a
/// pipeline when the shader fails or has no form for this backend: the
/// built-in one then draws the sprite.
sprite_program scene_walk::custom_program(
    shader_asset& shader, const sprite_component& sprite, const resolved_surface_image& image) {
  sprite_program program;
  std::string error;
  if (runs_on(shader, f_.gpu)) {
    program.pipeline = pipeline_library::get(
        f_.gpu, pipeline_key(pipeline_kind::sprite, {shader.revision()}),
        [&] { return surface_geometry_pipeline_desc(&shader); },
        [&] {
          return "sprite shader \"" + shader.get_as<std::string>("path"_key, "") + "\" is drawn as the built-in one";
        },
        &error);
  }
  if (program.pipeline) {
    program_textures_ =
        build_geometry_textures(r_, shader, sprite, am_, s_, image.albedo, image.normal ? image.normal : flat_normal_, white_);
    program_uniforms_ = pack_geometry_uniforms(shader, sprite, f_.time(), f_.view.camera.x, f_.view.camera.y,
        float(f_.rw), float(f_.rh), f_.lights.primary(), image.uv);
    program.textures = program_textures_;
    program.uniforms = program_uniforms_;
  }
  if (f_.offscreen && f_.offscreen->view->report) {
    offscreen_report& report = *f_.offscreen->view->report;
    ++(program.pipeline ? report.shader_draws : report.shader_fallbacks);
    if (!program.pipeline)
      report.error = error;
  }
  return program;
}

/// Whether the sprite's own shader is still on its way. It then shows up with
/// it, as it does with its image, rather than drawn as the built-in one first.
/// An offscreen render is not repeated, so it draws what it has.
bool scene_walk::awaits_shader(const item_surface& surface) {
  if (!surface.custom_shader || f_.offscreen)
    return false;
  const shader_asset* shader = surface.sprite->resolved_shader(am_);
  return shader && shader->state() == "loading"_key;
}

void scene_walk::receive_shadow(const sprite_item& item, int cell_index, const transform2d& world, const view_2d& lv,
    const rect& uv, ImTextureID albedo) {
  object& obj = *item.at.obj;
  const vec2 floor = item.at.floor;
  const auto receive = [&](const transform2d& card) {
    shadows_->receive(make_shadow_receiver(
        *item.surface.sprite, cell_index, card, &obj, uv.min, uv.max, albedo, floor, item.surface.shown));
  };
  if (lv.pitch != view_pitch::side)
    receive(world);
  else if (in_focus_row(lv, world.apply(floor), lv.level_height))
    receive(shadow_plane_transform(lv, obj, lv.lift));
}

/// A piece of a sprite with a ground depth, corners @p p and uvs @p uv in the
/// order of `append_perspective_quad()`: one quad for its near end, one for
/// its top. Like a side wall it hides floor shadows and receives none.
void scene_walk::add_receding(const object& obj, const receding_card& card, const quad_material& material,
    const view_2d& draw, const vec2 (&p)[4], const vec2 (&uv)[4], const geometry_vertex& tmpl, bool mark_upright,
    std::optional<float> judged_x) {
  const auto add = [&](const vec2(&p)[4], const vec2(&uv)[4]) {
    geometry_vertex verts[4];
    shadow_receiver rec;
    rect bounds{p[0], p[0]};
    for (int i = 0; i < 4; ++i) {
      geometry_vertex& v = verts[i];
      v = tmpl;
      const receding_card::place at = card.at(p[i]);
      const vec2 clip = card.to_clip(draw, p[i]);
      v.x = clip.x;
      v.y = clip.y;
      v.w = draw.depth(at.ground.y);
      v.u = uv[i].x;
      v.v = uv[i].y;
      if (mark_upright) {
        v.height = at.z;
        v.upright = judged_x ? upright_offset_code(p[i].x - *judged_x) : tmpl.upright > 0.0f ? tmpl.upright : 1.0f;
      }
      bounds.min = {std::min(bounds.min.x, p[i].x), std::min(bounds.min.y, p[i].y)};
      bounds.max = {std::max(bounds.max.x, p[i].x), std::max(bounds.max.y, p[i].y)};
      rec.quad_clip[i] = clip;
      rec.quad_w[i] = v.w;
    }
    geometry_.append_quad(material, verts);
    if (!shadows_)
      return;
    rec.owner = &obj;
    rec.receives = false;
    rec.albedo = material.albedo;
    rec.uv_min = uv[0];
    rec.uv_max = uv[2];
    rec.quad = true;
    rec.local = bounds;
    shadows_->receive(rec);
  };
  const float edge = card.edge_y();
  if (!(p[0].y < edge && p[1].y < edge && p[2].y > edge && p[3].y > edge)) {
    add(p, uv);
    return;
  }
  const auto cut = [&](int top, int bottom) { // where a side crosses the edge
    const float t = (edge - p[top].y) / (p[bottom].y - p[top].y);
    return std::pair{p[top] + (p[bottom] - p[top]) * t, uv[top] + (uv[bottom] - uv[top]) * t};
  };
  const auto [left, uv_left] = cut(0, 3);
  const auto [right, uv_right] = cut(1, 2);
  add({p[0], p[1], right, left}, {uv[0], uv[1], uv_right, uv_left});
  add({left, right, p[2], p[3]}, {uv_left, uv_right, uv[2], uv[3]});
}

/// Everything about the sprite comes from its kept item: a sprite that did not
/// change costs a transform and four vertices (spec/66 REN-3).
void scene_walk::add_sprite(const mesh_cell_ref& cell, const view_2d& lv) {
  const sprite_item item = layer_->surfaced_item(cell.item, am_, lv_);
  const item_surface& surface = item.surface;
  if (!surface.sprite || awaits_shader(surface))
    return;
  const auto resolved = image_of(item);
  if (!resolved)
    return;
  const resolved_surface_image& image = *resolved;
  const color4 tint = surface.tint;
  const bool flat = surface.flat;

  sprite_program program;
  if (surface.custom_shader)
    if (shader_asset* shader = surface.sprite->resolved_shader(am_))
      program = custom_program(*shader, *surface.sprite, image);
  const quad_material material{image.albedo, image.normal, program.pipeline ? &program : nullptr};

  // The piece's corners and image UVs (sprite_component::cell_piece(): a
  // grid cell, or a sliced/tiled/filled piece, spec/44_game_ui 9.1),
  // its UVs lerped within the atlas image's own UV sub-rect.
  const mesh_piece piece =
      surface.cells == 1 ? surface.piece : surface.shown.place(surface.sprite->cell_piece(cell.cell_index));
  const view_2d draw = lv.facing_north();
  const vec2 floor = item.at.floor;
  const transform2d world = lv.view_transform(item.at.draw, !flat, floor);
  const vec2 uv_size{image.uv.max.x - image.uv.min.x, image.uv.max.y - image.uv.min.y};
  vec2 corners[4], uvs[4];
  for (int i = 0; i < 4; ++i) {
    corners[i] = world.apply(piece.p[i]);
    uvs[i] = {image.uv.min.x + uv_size.x * piece.uv[i].x, image.uv.min.y + uv_size.y * piece.uv[i].y};
  }

  geometry_vertex tmpl{};
  tmpl.emissive = surface.emissive; // spec/26_genie_app_and_demos G3
  tmpl.r = tint.r;
  tmpl.g = tint.g;
  tmpl.b = tint.b;
  tmpl.a = tint.a;
  tmpl.normal_x = surface.shown.mirrored ? -1.0f : 1.0f;
  if (flat)
    turn_normals(tmpl, lv.heading);
  // Upright sprites record where they stand, so the lighting pass can tell
  // whether a light is in front of or behind them (spec/33 section 3.6).
  const bool mark_upright = f_.settings.sprite_backlight && surface.receives && !flat;
  if (mark_upright)
    tmpl.upright = viewport::kStandingSprite;
  const std::optional<float> judged_x =
      surface.has_occluder ? own_occluder_center(*cell.obj, surface.width, lv) : std::nullopt;

  if (surface.depth > 0.0f) {
    if (const auto card = receding_card_of(*surface.sprite, surface.shown, world, floor, lv)) {
      add_receding(*cell.obj, *card, material, draw, corners, uvs, tmpl, mark_upright, judged_x);
      return;
    }
  }
  if (lv.needs_upright()) {
    append_perspective_quad(geometry_, material, draw, !flat, f_.settings.sprite_backlight && surface.receives,
        world.apply(floor), corners, uvs, tmpl, judged_x);
  } else {
    geometry_vertex verts[4];
    const float zoom = f_.view.zoom;
    const float base_y = mark_upright ? draw.to_clip(world.apply(floor)).y : 0.0f;
    const float judged_clip_x = mark_upright && judged_x ? draw.to_clip({*judged_x, 0.0f}).x : 0.0f;
    for (int i = 0; i < 4; ++i) {
      geometry_vertex& vert = verts[i];
      vert = tmpl;
      const vec2 at = draw.to_clip(corners[i]);
      vert.x = at.x;
      vert.y = at.y;
      vert.u = uvs[i].x;
      vert.v = uvs[i].y;
      if (mark_upright) {
        vert.height = (base_y - vert.y) * 0.5f * float(f_.rh) / zoom;
        vert.upright =
            judged_x ? upright_offset_code((vert.x - judged_clip_x) * 0.5f * float(f_.rw) / zoom) : tmpl.upright;
      }
    }
    geometry_.append_quad(material, verts);
  }
  if (shadows_) {
    rect uv{uvs[0], uvs[0]};
    for (const vec2& t : uvs) {
      uv.min = {std::min(uv.min.x, t.x), std::min(uv.min.y, t.y)};
      uv.max = {std::max(uv.max.x, t.x), std::max(uv.max.y, t.y)};
    }
    receive_shadow(item, cell.cell_index, world, lv, uv, image.albedo);
  }
}

} // namespace

void build_scene_geometry(viewport_frame& f) {
  // Animation, particles and video are ticked once per frame by
  // update_session(), not here.
  if (f.gs.asset_manager)
    scene_walk(f).run();
}

} // namespace bdg::genie::viewport

#endif // GENIE_SDL3_GPU_ENABLED || GENIE_SDL3_GL_ENABLED
