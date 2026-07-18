// MIT License © 2026 Binary Dice Games
/// @file layer.cpp
/// @brief Registers the Layer prototype in the "genie" bison namespace and
///        implements its quad-tree culling index (DESIGN.md §7.2-7.3).
#include "src/scene/layer.hpp"

#include "src/scene/mesh_component.hpp"

namespace bdg::genie {

using namespace bdg::bison;

void layer::add_object(key_t name, dynamic_ptr obj) {
  set_collection_entry(*this, "objects"_key, name, std::move(obj));
  link_objects();
}

void layer::link_objects() {
  auto* objects = findField<dynamic_ptr>("objects"_key);
  if (!objects || !*objects)
    return;
  (*objects)->forEachChild<object>([this](key_t, object& root_obj) {
    auto ud = std::make_shared<object_parent>();
    ud->parent = nullptr;
    ud->owning_layer = this;
    root_obj.setUserdata(std::move(ud));
    link_parents(root_obj);
  });
}

void layer::insert_object_cells(object& obj) {
  auto* mesh = dynamic_cast<mesh_component*>(obj.find_component("MeshComponent"_key));
  if (!mesh)
    return;

  transform2d world = obj.world_transform();
  int count = mesh->cell_count();
  auto& ids = object_entries_[&obj];
  ids.reserve(static_cast<std::size_t>(count));
  for (int i = 0; i < count; ++i) {
    rect world_aabb = world.transform_rect(mesh->local_cell_rect(i));
    ids.push_back(quad_tree_.insert(world_aabb, mesh_cell_ref{&obj, static_cast<std::uint16_t>(i)}));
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
  auto* children = obj.findField<dynamic_ptr>("children"_key);
  if (!children || !*children)
    return;
  (*children)->forEachChild<object>([this](key_t, object& child) { mark_subtree_dirty(child); });
}

void layer::mark_dirty(object& obj) {
  mark_subtree_dirty(obj);
}

void layer::rebuild_quad_tree() {
  if (!built_) {
    quad_tree_.clear();
    object_entries_.clear();
    dirty_objects_.clear();
    auto* objects = findField<dynamic_ptr>("objects"_key);
    if (objects && *objects)
      (*objects)->forEachChild<object>([this](key_t, object& root_obj) { insert_subtree(root_obj); });
    built_ = true;
    return;
  }

  if (dirty_objects_.empty())
    return;

  for (object* obj : dirty_objects_) {
    if (auto it = object_entries_.find(obj); it != object_entries_.end()) {
      for (entry_id id : it->second)
        quad_tree_.remove(id);
      object_entries_.erase(it);
    }
    insert_object_cells(*obj);
  }
  dirty_objects_.clear();
}

void layer::remove_subtree_cells(object& obj) {
  if (auto it = object_entries_.find(&obj); it != object_entries_.end()) {
    for (entry_id id : it->second)
      quad_tree_.remove(id);
    object_entries_.erase(it);
  }
  dirty_objects_.erase(&obj);
  auto* children = obj.findField<dynamic_ptr>("children"_key);
  if (!children || !*children)
    return;
  (*children)->forEachChild<object>([this](key_t, object& child) { remove_subtree_cells(child); });
}

void layer::remove_subtree(object& obj) {
  remove_subtree_cells(obj);
}

std::vector<mesh_cell_ref> layer::query(const rect& world_rect) {
  rebuild_quad_tree();
  std::vector<mesh_cell_ref> out;
  quad_tree_.query(world_rect, out);
  return out;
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

void register_layer() {
  auto proto = dynamic_ptr{"Layer"_key, {}};
  proto->addField(
      "objects"_key,
      field{
          dynamic_ptr{key_t{0U}, {}},
          attr<DisplayName>("Objects"),
          attr<Description>("Nested objects belonging to this layer."),
          attr<Category>("Content")});
  proto->addField(
      "order"_key,
      field{
          int32_t{0},
          attr<DisplayName>("Order"),
          attr<Description>("Depth-sort key within the owning scene. Lower values render first."),
          attr<Category>("Layout")});
  proto->addField(
      "visible"_key,
      field{
          true,
          attr<DisplayName>("Visible"),
          attr<Description>("Whether this layer is rendered."),
          attr<Category>("Behavior")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Layer"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("A depth-ordered group of objects."));
  dynamic::addClass("genie"_key, std::move(proto), key_t{0U}, dynamic::make_factory<layer>("genie"_key, "Layer"_key));
}

} // namespace bdg::genie
