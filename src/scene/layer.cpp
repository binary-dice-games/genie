// MIT License © 2026 Binary Dice Games
/// @file layer.cpp
/// @brief Registers the Layer prototype in the "genie" bison namespace and
///        implements its quad-tree culling index (spec/07_rendering/DESIGN.md's
///        "Quad-tree culling" section).
#include "src/scene/layer.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/scene/agent_info_component.hpp"
#include "src/scene/pose_component.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/scene/ref_param.hpp"

#include "src/scene/sprite_component.hpp"
#include "src/scene/sort_order.hpp"
#include "src/scene/text_component.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/tilemap_draw.hpp"
#include "src/scene/scene.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <set>
#include <stdexcept>

namespace bdg::genie {

using namespace bdg::bison;

void layer::add_object(key_t name, dynamic_ptr obj) {
  if (!accepts_objects())
    throw std::logic_error("genie::layer: this layer kind holds no objects");
  // A replaced entry leaves the culling and component indexes first.
  if (auto* objects = findField<dynamic_ptr>("objects"_key); objects && *objects) {
    if (auto* old = (*objects)->findField<dynamic_ptr>(name); old && *old && old->get() != obj.get())
      if (auto* old_obj = dynamic_cast<object*>(old->get()))
        remove_subtree(*old_obj);
  }
  auto* root = dynamic_cast<object*>(obj.get());
  set_collection_entry(*this, "objects"_key, name, std::move(obj));
  if (!root)
    return;
  const bool fresh = !subtree_linked_to_a_layer(*root);
  auto ud = std::make_shared<object_parent>();
  ud->owning_layer = this;
  ud->entry = name;
  root->setUserdata(std::move(ud));
  link_parents(*root);
  // A subtree that was in a layer may still be indexed where it was:
  // rebuild the index as before (spec/59_main_loop_performance section 3.4).
  if (fresh)
    attach_subtree(*root);
  else {
    invalidate_component_index();
    if (scene* sc = const_cast<scene*>(owning_scene_))
      sc->index_subtree(*root);
  }
}

namespace {

template <typename Fn>
void for_each_subtree(object& root, const Fn& fn) {
  fn(root);
  auto* children = root.findField<dynamic_ptr>("children"_key);
  if (children && *children)
    (*children)->forEachChild<object>([&fn](key_t, object& child) { for_each_subtree(child, fn); });
}

} // namespace

std::uint64_t layer::next_component_generation() {
  static std::atomic<std::uint64_t> counter{0};
  return counter.fetch_add(1, std::memory_order_relaxed) + 1;
}

template <typename Fn>
void layer::change_structure(Fn index_change) {
  scene* sc = const_cast<scene*>(owning_scene_);
  const bool current = sc && sc->object_index_current();
  component_generation_ = next_component_generation();
  if (!sc)
    return;
  index_change(*sc);
  if (current)
    sc->mark_object_index_current();
}

void layer::attach_subtree(object& root) {
  change_structure([&root](scene& sc) { sc.index_subtree(root); });
  for_each_subtree(root, [this](object& obj) { queue_sprite_sync(obj); });
  if (component_index_built_) {
    // A subtree removed earlier may be the one coming back.
    drop_removed_components();
    append_subtree_components(root);
  }
}

void layer::append_subtree_components(object& obj) {
  ++object_count_;
  if (auto* comps = obj.findField<dynamic_ptr>("components"_key); comps && *comps) {
    (*comps)->forEach([this, &obj](key_t class_key, const field& f) {
      if (!f.is<dynamic_ptr>())
        return;
      if (auto* c = dynamic_cast<component*>(f.as<dynamic_ptr>().get())) {
        component_index_[class_key].push_back(component_entry{&obj, c});
        // Also under the base class it stands in for (component::alias_class()).
        if (const key_t alias = c->alias_class(); alias.id != 0 && alias != class_key)
          component_index_[alias].push_back(component_entry{&obj, c});
      }
    });
  }
  auto* children = obj.findField<dynamic_ptr>("children"_key);
  if (!children || !*children)
    return;
  (*children)->forEachChild<object>([this](key_t, object& child) { append_subtree_components(child); });
}

void layer::link_objects() {
  auto* objects = findField<dynamic_ptr>("objects"_key);
  if (!objects || !*objects)
    return;
  (*objects)->forEachChild<object>([this](key_t key, object& root_obj) {
    auto ud = std::make_shared<object_parent>();
    ud->parent = nullptr;
    ud->owning_layer = this;
    ud->entry = key;
    root_obj.setUserdata(std::move(ud));
    link_parents(root_obj);
  });
  // Every structural attach (new top-level object, scene::load()
  // deserializing straight into "objects", an editor reparent-in) funnels
  // through this function, so it's the one hook that safely catches
  // component-index staleness on the attach side -- see
  // spec/04_scene_graph/DESIGN.md's "Component index" section.
  invalidate_component_index();
}

rect layer::cull_rect(const view_2d& view, const rect& world_rect) {
  rebuild_quad_tree();
  // From the side the ground rows are depth, not screen height.
  if (view.level_height <= 0.0f || view.pitch == view_pitch::side)
    return world_rect;
  return view.raised_reach(world_rect, lowest_height_, highest_height_);
}

void layer::insert_text(object& obj) {
  if (auto* text = obj.component_as<text_component>()) {
    const rect box = obj.draw_transform().transform_rect(text->local_rect());
    text_entries_[&obj] = text_tree_.insert(box, &obj);
  }
}

void layer::insert_object_cells(object& obj) {
  const float height = placed_height(obj);
  lowest_height_ = std::min(lowest_height_, height);
  highest_height_ = std::max(highest_height_, height);
  insert_text(obj);
  // A tilemap indexes one entry per stored chunk
  // (spec/30_tilemaps/DESIGN.md section 4.2).
  if (auto* map = obj.component_as<tilemap_component>()) {
    map->bind_owner(obj);
    auto& ids = object_entries_[&obj].ids;
    // A volume map's chunk may hold walls only: index every surface's.
    std::set<std::pair<int, int>> chunks;
    // Of a direction set, every page's: a turned view needs no new entries.
    for (const std::string& page : map->shown_pages())
      for (const face_ref& at : map->filled(page))
        for (tile_coord chunk : map->chunk_coords(page, at))
          chunks.insert({chunk.x, chunk.y});
    tilemap_entries& entries = tilemap_entries_[&obj];
    entries.rise_levels = tilemap_rise_levels(*map);
    entries.chunks.clear();
    for (const auto& [cx, cy] : chunks) {
      const rect box = tilemap_chunk_world_rect(*map, {cx, cy}, entries.rise_levels);
      widest_extent_ = std::max({widest_extent_, box.max.x - box.min.x, box.max.y - box.min.y});
      const entry_id id = quad_tree_.insert(
          box, mesh_cell_ref{&obj, kTilemapChunkCell, static_cast<std::int16_t>(cx), static_cast<std::int16_t>(cy)});
      ids.push_back(id);
      entries.chunks.emplace(std::pair{cx, cy}, id);
    }
  }
  auto* mesh = obj.component_as<sprite_component>();
  if (!mesh)
    return;
  mesh->bind_owner(obj); // so piece changes re-index it (mark_owner_dirty())

  int count = mesh->cell_count();
  object_entry& entry = object_entries_[&obj];
  auto& ids = entry.ids;
  ids.reserve(ids.size() + static_cast<std::size_t>(count));
  if (free_placements_.empty()) {
    entry.item = static_cast<std::uint32_t>(placements_.size());
    placements_.emplace_back();
  } else {
    entry.item = free_placements_.back();
    free_placements_.pop_back();
  }
  item_placement& at = placements_[entry.item].at;
  at = read_placement(obj);
  const transform2d& world = at.draw;
  const vec2 floor = world.apply(at.floor);
  for (int i = 0; i < count; ++i) {
    rect world_aabb = world.transform_rect(mesh->local_cull_rect(i));
    widest_extent_ = std::max({widest_extent_, std::abs(world_aabb.min.x - floor.x),
        std::abs(world_aabb.max.x - floor.x), std::abs(world_aabb.min.y - floor.y),
        std::abs(world_aabb.max.y - floor.y)});
    mesh_cell_ref cell{&obj, static_cast<std::uint16_t>(i)};
    cell.item = entry.item;
    ids.push_back(quad_tree_.insert(world_aabb, cell));
  }
}

void layer::insert_subtree(object& obj) {
  insert_object_cells(obj);
  auto* children = obj.findField<dynamic_ptr>("children"_key);
  if (!children || !*children)
    return;
  (*children)->forEachChild<object>([this](key_t, object& child) { insert_subtree(child); });
}

void layer::mark_subtree_dirty(object& obj) {
  dirty_objects_.insert(&obj);
  queue_sprite_sync(obj);
  auto* children = obj.findField<dynamic_ptr>("children"_key);
  if (!children || !*children)
    return;
  (*children)->forEachChild<object>([this](key_t, object& child) { mark_subtree_dirty(child); });
}

void layer::mark_dirty(object& obj) {
  mark_subtree_dirty(obj);
}

void layer::mark_tilemap_chunks_dirty(object& obj, const std::vector<tile_coord>& chunks) {
  // Before the first build, and for an object re-inserted anyway, there is
  // nothing to patch.
  if (!built_ || dirty_objects_.count(&obj))
    return;
  if (!tilemap_entries_.count(&obj)) {
    dirty_objects_.insert(&obj);
    return;
  }
  auto& dirty = dirty_chunks_[&obj];
  for (tile_coord c : chunks)
    dirty.insert({c.x, c.y});
}

void layer::forget_object_entries(object& obj) {
  if (auto it = object_entries_.find(&obj); it != object_entries_.end()) {
    for (entry_id id : it->second.ids)
      quad_tree_.remove(id);
    if (it->second.item != kNoItem) {
      kept_placement& kept = placements_[it->second.item];
      if (kept.surface != kNoItem) {
        surfaces_[kept.surface] = {};
        free_surfaces_.push_back(kept.surface);
      }
      kept = {};
      free_placements_.push_back(it->second.item);
    }
    object_entries_.erase(it);
  }
  tilemap_entries_.erase(&obj);
  dirty_chunks_.erase(&obj);
  if (auto it = text_entries_.find(&obj); it != text_entries_.end()) {
    text_tree_.remove(it->second);
    text_entries_.erase(it);
  }
}

void layer::update_tilemap_chunks(object& obj, const std::set<std::pair<int32_t, int32_t>>& chunks) {
  auto* map = obj.component_as<tilemap_component>();
  auto entries = tilemap_entries_.find(&obj);
  if (!map || entries == tilemap_entries_.end() || tilemap_rise_levels(*map) != entries->second.rise_levels) {
    // Every chunk's entry changes: re-insert the map.
    forget_object_entries(obj);
    insert_object_cells(obj);
    return;
  }
  auto& ids = object_entries_[&obj].ids;
  const std::vector<std::string> pages = map->shown_pages();
  for (const auto& [cx, cy] : chunks) {
    if (auto it = entries->second.chunks.find({cx, cy}); it != entries->second.chunks.end()) {
      quad_tree_.remove(it->second);
      ids.erase(std::find(ids.begin(), ids.end(), it->second));
      entries->second.chunks.erase(it);
    }
    if (std::none_of(pages.begin(), pages.end(), [&, &x = cx, &y = cy](const auto& p) { return map->has_chunk({x, y}, p); }))
      continue;
    const rect box = tilemap_chunk_world_rect(*map, {cx, cy}, entries->second.rise_levels);
    widest_extent_ = std::max({widest_extent_, box.max.x - box.min.x, box.max.y - box.min.y});
    const entry_id id = quad_tree_.insert(
        box, mesh_cell_ref{&obj, kTilemapChunkCell, static_cast<std::int16_t>(cx), static_cast<std::int16_t>(cy)});
    ids.push_back(id);
    entries->second.chunks.emplace(std::pair{cx, cy}, id);
  }
}

void layer::rebuild_quad_tree() {
  if (!built_) {
    quad_tree_.clear();
    object_entries_.clear();
    placements_.clear();
    free_placements_.clear();
    surfaces_.clear();
    free_surfaces_.clear();
    tilemap_entries_.clear();
    dirty_chunks_.clear();
    dirty_objects_.clear();
    text_tree_.clear();
    text_entries_.clear();
    texts_stale_ = false;
    lowest_height_ = highest_height_ = 0.0f;
    widest_extent_ = 0.0f;
    auto* objects = findField<dynamic_ptr>("objects"_key);
    if (objects && *objects)
      (*objects)->forEachChild<object>([this](key_t, object& root_obj) { insert_subtree(root_obj); });
    placements_.shrink_to_fit();
    built_ = true;
    return;
  }

  if (dirty_objects_.empty() && dirty_chunks_.empty())
    return;

  for (object* obj : dirty_objects_) {
    forget_object_entries(*obj);
    insert_object_cells(*obj);
  }
  dirty_objects_.clear();
  auto dirty_chunks = std::move(dirty_chunks_);
  dirty_chunks_.clear();
  for (auto& [obj, chunks] : dirty_chunks)
    update_tilemap_chunks(*obj, chunks);
}

void layer::remove_subtree_cells(object& obj) {
  forget_object_entries(obj);
  dirty_objects_.erase(&obj);
  sprite_sync_.erase(&obj);
  auto* children = obj.findField<dynamic_ptr>("children"_key);
  if (!children || !*children)
    return;
  (*children)->forEachChild<object>([this](key_t, object& child) { remove_subtree_cells(child); });
}

void layer::remove_subtree(object& obj) {
  change_structure([&obj](scene& sc) { sc.unindex_subtree(obj); });
  remove_subtree_cells(obj);
  remove_subtree_components(obj);
}

void layer::remove_subtree_components(object& obj) {
  // Nothing has been queried (and therefore indexed) yet -- the eventual
  // first rebuild_component_index() call will already be correct since it
  // walks whatever is attached at that time, which no longer includes obj.
  if (!component_index_built_)
    return;
  if (object_count_ > 0)
    --object_count_;

  auto* comps = obj.findField<dynamic_ptr>("components"_key);
  if (comps && *comps) {
    (*comps)->forEach([this](key_t, const field& f) {
      if (!f.is<dynamic_ptr>())
        return;
      if (auto* c = dynamic_cast<component*>(f.as<dynamic_ptr>().get()))
        removed_components_.insert(c);
    });
  }

  auto* children = obj.findField<dynamic_ptr>("children"_key);
  if (!children || !*children)
    return;
  (*children)->forEachChild<object>([this](key_t, object& child) { remove_subtree_components(child); });
}

void layer::invalidate_component_index(bool resync_sprites) {
  component_index_built_ = false;
  // No object came or went, so the id index stays right.
  change_structure([](scene&) {});
  if (resync_sprites) {
    queue_all_sprite_sync();
    texts_stale_ = true;
  }
}

void layer::drop_removed_components() {
  if (removed_components_.empty())
    return;
  for (auto& [class_key, entries] : component_index_)
    std::erase_if(entries, [this](const component_entry& e) { return removed_components_.count(e.comp) != 0; });
  removed_components_.clear();
}

void layer::rebuild_component_index() {
  if (component_index_built_) {
    drop_removed_components();
    return;
  }
  removed_components_.clear();
  component_index_.clear();
  object_count_ = 0;
  if (auto* objects = findField<dynamic_ptr>("objects"_key); objects && *objects)
    (*objects)->forEachChild<object>([this](key_t, object& root_obj) { append_subtree_components(root_obj); });
  component_index_built_ = true;
}

void layer::query_texts(const rect& world_rect, std::vector<object*>& out) {
  rebuild_quad_tree();
  if (texts_stale_) {
    texts_stale_ = false;
    text_tree_.clear();
    text_entries_.clear();
    for_each_component<text_component>("TextComponent"_key, [this](object& obj, text_component&) { insert_text(obj); });
  }
  text_tree_.query(world_rect, out);
}

std::vector<mesh_cell_ref> layer::query(const rect& world_rect) {
  std::vector<mesh_cell_ref> out;
  query(world_rect, out);
  return out;
}

void layer::query(const rect& world_rect, std::vector<mesh_cell_ref>& out) {
  rebuild_quad_tree();
  out.clear();
  quad_tree_.query(world_rect, out);
}

sprite_item layer::surfaced_item(std::uint32_t index, asset_manager& assets, const view_2d& view) {
  if (const std::uint64_t loads = atlas_asset::load_count(); loads != atlas_loads_) {
    atlas_loads_ = loads;
    ++surface_epoch_;
  }
  kept_placement& place = placements_[index];
  if (place.surface == kNoItem) {
    if (free_surfaces_.empty()) {
      place.surface = static_cast<std::uint32_t>(surfaces_.size());
      surfaces_.emplace_back();
    } else {
      place.surface = free_surfaces_.back();
      free_surfaces_.pop_back();
    }
  }
  kept_surface& kept = surfaces_[place.surface];
  item_surface& surface = kept.value;
  object& obj = *place.at.obj;
  const int turn = view_turn(view.heading);
  if (kept.epoch != surface_epoch_ || (surface.shown.set && !surface.flat && kept.turn != turn)) {
    surface = read_surface(obj, assets, view);
    kept.turn = turn;
    // An image that is not there yet is looked for again.
    const bool found = surface.shown.entry || surface.has_video || !surface.sprite;
    kept.epoch = found ? surface_epoch_ : 0;
  }
  if (checks_sprite_items()) {
    item_placement now = read_placement(obj);
    read_order(now);
    std::string what = difference(placement(index), now);
    if (what.empty()) {
      what = difference(surface, read_surface(obj, assets, view));
      // The loader thread may have published an atlas between the two reads;
      // the next draw reads the surface again, so nothing was forgotten.
      if (atlas_asset::started_load_count() != atlas_loads_)
        what.clear();
    }
    if (!what.empty())
      throw std::logic_error("layer: the kept sprite of \"" + obj.get_as<std::string>("name"_key, "") +
          "\" is out of date: " + what + " changed without component::note_field_write()");
  }
  return {place.at, surface};
}

void layer::for_each_descendant(const std::function<void(object&)>& fn) const {
  auto* objects = findField<dynamic_ptr>("objects"_key);
  if (!objects || !*objects)
    return;
  std::function<void(object&)> visit = [&fn, &visit](object& obj) {
    fn(obj);
    auto* children = obj.findField<dynamic_ptr>("children"_key);
    if (!children || !*children)
      return;
    (*children)->forEachChild<object>([&visit](key_t, object& child) { visit(child); });
  };
  (*objects)->forEachChild<object>([&visit](key_t, object& root_obj) { visit(root_obj); });
}

float layer::camera_distance() const {
  float d = cached_field_or<float>(*this, camera_distance_field_, bison::key_t{"camera_distance"}, 1.0f);
  if (std::isnan(d))
    return 1.0f;
  return std::clamp(d, kMinCameraDistance, std::numeric_limits<float>::max());
}

vec2 layer::sort_axis() const {
  vec2 axis = read_vec2_or(cached_field(*this, sort_axis_field_, "sort_axis"_key), {0.0f, 1.0f});
  const float len = std::sqrt(axis.x * axis.x + axis.y * axis.y);
  if (!std::isfinite(len) || len < 1e-6f)
    return {0.0f, 1.0f};
  return {axis.x / len, axis.y / len};
}

vec2 layer::layer_to_view(vec2 point, vec2 camera) const {
  if (screen_space())
    return camera + point;
  const float scale = parallax_scale();
  // Exact on the reference plane, so nothing there shifts as the camera pans.
  return scale == 1.0f ? point : camera + (point - camera) * scale;
}

vec2 layer::view_to_layer(vec2 point, vec2 camera) const {
  if (screen_space())
    return point - camera;
  const float scale = parallax_scale();
  return scale == 1.0f ? point : camera + (point - camera) / scale;
}

view_2d layer_view(const view_2d& base, const layer& lyr) {
  if (lyr.screen_space())
    return base.fixed_to_camera();
  view_2d view = base.for_scale(lyr.parallax_scale());
  if (!lyr.perspective_enabled())
    view.perspective = 0.0f;
  if (lyr.backdrop()) {
    // Planar coordinates, screen right and up, in either pitch (spec/55).
    if (base.pitch == view_pitch::side)
      view.camera = {base.turn_vector(base.camera).x, base.lift};
    view.pitch = view_pitch::top;
    view.heading = view_heading::north;
    view.perspective = view.lift = view.horizon = view.level_height = 0.0f;
    view.near_row.reset();
  }
  return view;
}

namespace {

dynamic vec2_result(vec2 v) {
  dynamic result;
  result["x"_key] = v.x;
  result["y"_key] = v.y;
  return result;
}

} // namespace

std::string layer_display_name(const layer& lyr, bison::key_t key) {
  std::string name = lyr.get_as<std::string>("name"_key, std::string{});
  if (name.empty())
    if (auto readable = lookup_registered_key_name(key.id))
      name = *readable;
  return name;
}

void register_layer() {
  auto proto = dynamic_ptr{"Layer"_rkey, {}};
  // Every field/method of this class and its subclasses is reachable from
  // game scripts (spec/23_scripting/DESIGN.md section 7.4).
  (*proto)[dynamic::CLASS].addAttribute(attr<Scriptable>());
  proto->addField(
      "objects"_rkey,
      field{
          dynamic_ptr{key_t{0U}, {}},
          attr<DisplayName>("Objects"),
          attr<Description>("Nested objects belonging to this layer."),
          attr<Category>("Content"), attr<Order>(0),
          // Structural -- shown by the Hierarchy window's tree, not as a raw
          // Inspector field (same as Object's "children").
          attr<Hidden>()});
  proto->addField(
      "name"_rkey,
      field{
          std::string{},
          attr<DisplayName>("Name"),
          attr<Description>("Readable name of the layer's key in its scene, saved with the scene so a "
                            "reloaded scene shows (and scripts can address) the layer by name."),
          
          attr<Category>("Layout"), attr<Order>(1)});
  proto->addField(
      "order"_rkey,
      field{
          int32_t{0},
          attr<DisplayName>("Order"),
          attr<Description>("Depth-sort key within the owning scene. Lower values render first."),
          attr<Category>("Layout"), attr<Order>(2)});
  proto->addField(
      "visible"_rkey,
      field{
          true,
          attr<DisplayName>("Visible"),
          attr<Description>("Whether this layer is rendered."),
          attr<Category>("Behavior"), attr<Order>(3)});
  proto->addField(
      "locked"_rkey,
      field{
          false,
          attr<DisplayName>("Locked"),
          attr<Description>("Editor lock: the layer and every object in it cannot be edited (no "
                            "selection in the Scene view, gizmo, Inspector edits, create, delete or "
                            "reparent) until it is unlocked. Has no effect on the running game."),
          attr<Category>("Behavior"), attr<Order>(4)});
  proto->addField(
      "camera_distance"_rkey,
      field{
          1.0f,
          attr<DisplayName>("Camera Distance"),
          attr<Description>("Distance from the camera relative to the reference plane (1). Farther layers "
                            "(> 1) move less and look smaller when the camera moves; nearer layers (< 1) "
                            "move more and look bigger."),
          attr<Range>(0.01, 1000.0),
          attr<Category>("Parallax"), attr<Order>(5)});
  proto->addField(
      "screen_space"_rkey,
      field{
          false,
          attr<DisplayName>("Screen Space"),
          attr<Description>("Fixed to the camera: ignores the camera position (keeps its zoom) and the "
                            "camera distance. For a sky backdrop or a HUD."),
          attr<Category>("Parallax"), attr<Order>(6)});
  proto->addField(
      "perspective"_rkey,
      field{
          true,
          attr<DisplayName>("Perspective"),
          attr<Description>("The camera's ground perspective tilts this layer. Turn it off for a layer that "
                            "must stay flat on screen, such as a HUD or backdrop (screen-space layers are "
                            "never tilted)."),
          attr<Category>("Parallax"), attr<Order>(7)});
  proto->addField(
      "backdrop"_rkey,
      field{
          false,
          attr<DisplayName>("Backdrop"),
          attr<Description>("A parallax background in planar coordinates (screen right and up) "
                            "in either view pitch, never tilted."),
          attr<Category>("Parallax"), attr<Order>(8)});
  proto->addField(
      "after_post_processing"_rkey,
      field{
          false,
          attr<DisplayName>("After Post-Processing"),
          attr<Description>("Screen-space layers only: drawn over the camera's finished post-processing "
                            "(a HUD that stays crisp). Always drawn above post-processed layers."),
          attr<Category>("Rendering"), attr<Order>(7)});
  proto->addField(
      "texture_filter"_rkey,
      field{
          "Inherit"_rkey,
          attr<DisplayName>("Texture Filter"),
          attr<Description>("How the images of this layer are sampled, unless a component says otherwise. "
                            "\"Nearest\": whole texels, for pixel art at whole-number zooms (a HUD). "
                            "\"Linear\": smooth. \"PixelArt\": sharp texels with antialiased edges, for pixel "
                            "art in perspective or isometric views. \"Inherit\": the project's "
                            "render.texture_filter, then the atlas."),
          attr<Enum>(Enum::table{{"Inherit", 0}, {"Nearest", 1}, {"Linear", 2}, {"PixelArt", 3}}),
          attr<Category>("Rendering"), attr<Order>(7)});
  proto->addField(
      "sort_mode"_rkey,
      field{
          "Index"_rkey,
          attr<DisplayName>("Sort Mode"),
          attr<Description>("How objects in this layer are ordered: \"Index\" (hierarchy order, the "
                            "default), \"YSort\" (lower sort point in front) or \"Axis\" (along "
                            "\"sort_axis\"). Objects sort with their children as one group; a pose's "
                            "\"sort_order\" wins over position in every mode."),
          attr<Enum>(Enum::table{{"Index", 1}, {"YSort", 2}, {"Axis", 3}}),
          attr<Category>("Sorting"), attr<Order>(8)});
  add_agent_text_fields(*proto); // description / tags / notes for AI agents (spec 31)
  proto->addField(
      "sort_axis"_rkey,
      field{
          std::vector<float>{0.0f, 1.0f},
          attr<DisplayName>("Sort Axis"),
          attr<Description>("Axis for the \"Axis\" sort mode: a larger projection of the sort point on it "
                            "is drawn in front. (0, 1) is YSort."),
          attr<Category>("Sorting"), attr<Order>(9)});
  // Register the mode names so the Inspector and saved scenes show them.
  (void)"Index"_rkey;
  (void)"YSort"_rkey;
  (void)"Axis"_rkey;
  (void)"Nearest"_rkey;
  (void)"Linear"_rkey;
  (void)"PixelArt"_rkey;
  proto->addMethod(
      "parallax_scale"_rkey,
      method{
          [](dynamic& self, const dynamic&) -> dynamic {
            dynamic result;
            result["value"_key] = static_cast<layer&>(self).parallax_scale();
            return result;
          },
          attr<DisplayName>("parallax_scale"),
          attr<Description>("1 / camera_distance, or 1 for a screen-space layer. Returns \"value\" (float).")});
  proto->addMethod(
      "layer_to_view"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            return vec2_result(static_cast<layer&>(self).layer_to_view(
                vec2{p.get_as<float>("x"_key, 0.0f), p.get_as<float>("y"_key, 0.0f)},
                vec2{p.get_as<float>("camera_x"_key, 0.0f), p.get_as<float>("camera_y"_key, 0.0f)}));
          },
          attr<DisplayName>("layer_to_view"),
          attr<ScriptArgs>(std::vector<std::string>{"x:float", "y:float", "camera_x:float", "camera_y:float"}),
          attr<Description>("Where a point of this layer appears on the reference plane for a camera at "
                            "(camera_x, camera_y). Params: \"x\", \"y\", \"camera_x\", \"camera_y\" "
                            "(float). Returns \"x\"/\"y\" (float).")});
  proto->addMethod(
      "view_to_layer"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            return vec2_result(static_cast<layer&>(self).view_to_layer(
                vec2{p.get_as<float>("x"_key, 0.0f), p.get_as<float>("y"_key, 0.0f)},
                vec2{p.get_as<float>("camera_x"_key, 0.0f), p.get_as<float>("camera_y"_key, 0.0f)}));
          },
          attr<DisplayName>("view_to_layer"),
          attr<ScriptArgs>(std::vector<std::string>{"x:float", "y:float", "camera_x:float", "camera_y:float"}),
          attr<Description>("Inverse of layer_to_view: the point of this layer that appears at reference-plane "
                            "point (x, y) for a camera at (camera_x, camera_y). Params and result as "
                            "layer_to_view.")});
  proto->addMethod(
      "add_object"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<layer&>(self).add_object(
                key_param(p, "name"_key), resolve_ref_param(p, "object"_key));
            return dynamic{};
          },
          attr<DisplayName>("add_object"),
          attr<Description>(
              "Attach or replace a named top-level object. Params: \"name\" (key_t), "
              "\"object\" (object).")});
  proto->addMethod(
      "remove_subtree"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            if (auto* obj = dynamic_cast<object*>(
                    resolve_ref_param(p, "object"_key).get()))
              static_cast<layer&>(self).remove_subtree(*obj);
            return dynamic{};
          },
          attr<DisplayName>("remove_subtree"),
          attr<Description>(
              "Evict an object's own mesh cells, plus every descendant's, from this "
              "layer's culling index. Call before erasing the object from its parent's "
              "collection. Params: \"object\" (object).")});
  proto->addMethod(
      "query"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            rect world_rect{{p.as<float>("min_x"_key), p.as<float>("min_y"_key)},
                {p.as<float>("max_x"_key), p.as<float>("max_y"_key)}};
            auto cells = static_cast<layer&>(self).query(world_rect);
            dynamic result{key_t{0U}};
            for (std::size_t i = 0; i < cells.size(); ++i) {
              dynamic entry;
              entry["object_id"_key] = cells[i].obj ? cells[i].obj->id() : key_t{0U};
              entry["cell_index"_key] = int32_t{cells[i].cell_index};
              result[i] = std::make_shared<dynamic>(std::move(entry));
            }
            return result;
          },
          attr<DisplayName>("query"),
          attr<Description>("Overlapping mesh cells for a world-space rect, lazily building/rebuilding "
                            "the culling index first. Params: \"min_x\"/\"min_y\"/\"max_x\"/\"max_y\" "
                            "(float). Returns an array of {\"object_id\" (key_t), \"cell_index\" "
                            "(int32_t)}.")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Layer"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("layers")));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("A depth-ordered group of objects."));
  dynamic::addClass("genie"_key, std::move(proto), key_t{0U}, dynamic::make_factory<layer>("genie"_key, "Layer"_key));
}

} // namespace bdg::genie
