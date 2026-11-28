// MIT License © 2026 Binary Dice Games
/// @file layer.cpp
/// @brief Registers the Layer prototype in the "genie" bison namespace and
///        implements its quad-tree culling index (spec/07_rendering/DESIGN.md's
///        "Quad-tree culling" section).
#include "src/scene/layer.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/scene/ref_param.hpp"

#include "src/scene/mesh_component.hpp"

#include <algorithm>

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
  // Every structural attach (new top-level object, scene::load()
  // deserializing straight into "objects", an editor reparent-in) funnels
  // through this function, so it's the one hook that safely catches
  // component-index staleness on the attach side -- see
  // spec/04_scene_graph/DESIGN.md's "Component index" section.
  invalidate_component_index();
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
  remove_subtree_components(obj);
}

void layer::remove_subtree_components(object& obj) {
  // Nothing has been queried (and therefore indexed) yet -- the eventual
  // first rebuild_component_index() call will already be correct since it
  // walks whatever is attached at that time, which no longer includes obj.
  if (!component_index_built_)
    return;

  auto* comps = obj.findField<dynamic_ptr>("components"_key);
  if (comps && *comps) {
    (*comps)->forEach([this](key_t class_key, const field& f) {
      if (!f.is<dynamic_ptr>())
        return;
      auto* c = dynamic_cast<component*>(f.as<dynamic_ptr>().get());
      if (!c)
        return;
      auto it = component_index_.find(class_key);
      if (it == component_index_.end())
        return;
      auto& vec = it->second;
      vec.erase(std::remove_if(vec.begin(), vec.end(), [c](const component_entry& e) { return e.comp == c; }),
          vec.end());
    });
  }

  auto* children = obj.findField<dynamic_ptr>("children"_key);
  if (!children || !*children)
    return;
  (*children)->forEachChild<object>([this](key_t, object& child) { remove_subtree_components(child); });
}

void layer::invalidate_component_index() {
  component_index_built_ = false;
}

void layer::rebuild_component_index() {
  if (component_index_built_)
    return;
  component_index_.clear();
  for_each_descendant([this](object& obj) {
    auto* comps = obj.findField<dynamic_ptr>("components"_key);
    if (!comps || !*comps)
      return;
    (*comps)->forEach([this, &obj](key_t class_key, const field& f) {
      if (!f.is<dynamic_ptr>())
        return;
      if (auto* c = dynamic_cast<component*>(f.as<dynamic_ptr>().get()))
        component_index_[class_key].push_back(component_entry{&obj, c});
    });
  });
  component_index_built_ = true;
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
          attr<Category>("Content")});
  proto->addField(
      "name"_rkey,
      field{
          std::string{},
          attr<DisplayName>("Name"),
          attr<Description>("Readable name of the layer's key in its scene, saved with the scene so a "
                            "reloaded scene shows (and scripts can address) the layer by name."),
          attr<Hidden>(),
          attr<Category>("Layout")});
  proto->addField(
      "order"_rkey,
      field{
          int32_t{0},
          attr<DisplayName>("Order"),
          attr<Description>("Depth-sort key within the owning scene. Lower values render first."),
          attr<Category>("Layout")});
  proto->addField(
      "visible"_rkey,
      field{
          true,
          attr<DisplayName>("Visible"),
          attr<Description>("Whether this layer is rendered."),
          attr<Category>("Behavior")});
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
