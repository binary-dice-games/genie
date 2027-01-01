// MIT License © 2026 Binary Dice Games
/// @file object.cpp
/// @brief Registers the Object prototype and implements object's
///        component/child helpers, world_transform(), and link_parents().
#include "src/scene/object.hpp"
#include "src/scene/text_component.hpp"
#include "src/net/net_attributes.hpp"
#include "src/animation/animatable.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/scene/ref_param.hpp"

#include "src/scene/layer.hpp"
#include "src/scene/pose_component.hpp"
#include "src/scene/scene.hpp"

#include "src/rmi/shared/ids.hpp"

#include <algorithm>
#include <functional>
#include <memory>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

// Shared by set_component()/remove_component() to invalidate the owning
// layer's component index (spec/04_scene_graph/DESIGN.md's "Component index"
// section) -- a no-op if the object isn't attached to a layer yet, since
// layer::link_objects() covers that case with its own coarse invalidate once it
// is.
layer* find_owning_layer(const dynamic& obj) {
  auto parent_ud = std::dynamic_pointer_cast<object_parent>(obj.getUserdata());
  return parent_ud ? parent_ud->owning_layer : nullptr;
}

} // namespace

namespace {

// Marks a collection set_collection_entry() created for one owner. Only
// that owner may insert into it in place: a prototype default never
// carries the mark, and a clone (which shares the userdata pointer but
// not the collection) names the original owner, so it copies once.
class collection_owner : public userdata {
 public:
  explicit collection_owner(const dynamic* o) : owner(o) {}
  const dynamic* owner;
};

/// The class of each `hot_component`, in its order.
constexpr key_t kHotClasses[kHotComponents] = {"PoseComponent"_key, "SpriteComponent"_key,
    "AnimatedSpriteComponent"_key, "TextComponent"_key, "TilemapComponent"_key, "ParticleEmitterComponent"_key,
    "OccluderComponent"_key, "VideoComponent"_key, "LightComponent"_key, "TileSpriteComponent"_key};

/// Tells an object its components collection changed.
void note_change(dynamic& owner, key_t field_name) {
  if (field_name != "components"_key)
    return;
  if (auto* obj = dynamic_cast<object*>(&owner))
    obj->components_changed();
}

} // namespace

void set_collection_entry(dynamic& owner, key_t field_name, key_t entry_key, dynamic_ptr entry) {
  note_change(owner, field_name);
  auto* existing = owner.findField<dynamic_ptr>(field_name);
  if (existing && *existing) {
    const auto ud = (*existing)->getUserdata();
    if (const auto* mark = dynamic_cast<const collection_owner*>(ud.get()); mark && mark->owner == &owner) {
      (**existing)[entry_key] = std::move(entry);
      return;
    }
  }
  dynamic_ptr fresh{key_t{0U}, {}};
  fresh->setUserdata(std::make_shared<collection_owner>(&owner));
  if (existing && *existing) {
    (*existing)->forEach([&](key_t k, const field& f) {
      if (f.is<dynamic_ptr>())
        fresh[k] = f.as<dynamic_ptr>();
    });
  }
  fresh[entry_key] = std::move(entry);
  owner[field_name] = fresh;
}

dynamic_ptr remove_collection_entry(dynamic& owner, key_t field_name, key_t entry_key) {
  auto* existing = owner.findField<dynamic_ptr>(field_name);
  if (!existing || !*existing)
    return {};
  note_change(owner, field_name);
  auto* entry_field = (*existing)->findField<dynamic_ptr>(entry_key);
  dynamic_ptr removed = entry_field ? *entry_field : dynamic_ptr{};
  (*existing)->erase(entry_key);
  return removed;
}

std::shared_ptr<object> object::create(const std::string& name) {
  auto obj = dynamic::instantiate<object>("genie"_key, "Object"_key);
  (*obj)["id"_key] = bison::rmi::shared::generate_id();
  (*obj)["name"_key] = name;
  return obj;
}

void object::set_component(key_t class_key, dynamic_ptr comp) {
  if (comp) {
    auto owner_ud = std::make_shared<component_owner>();
    owner_ud->owner = this;
    comp->setUserdata(std::move(owner_ud));
  }
  set_collection_entry(*this, "components"_key, class_key, std::move(comp));
  if (auto* owning_layer = find_owning_layer(*this)) {
    owning_layer->invalidate_component_index(/*resync_sprites=*/false);
    owning_layer->mark_dirty(*this);
  }
}

component* object::find_component(key_t class_key) const {
  for (size_t slot = 0; slot < kHotComponents; ++slot) {
    if (kHotClasses[slot] == class_key)
      return hot(slot);
  }
  return lookup_component(class_key, nullptr);
}

component* object::hot(size_t slot) const {
  field* comps_field = cached_field(*this, components_field_, "components"_key);
  const dynamic_ptr* comps =
      comps_field && comps_field->is<dynamic_ptr>() ? &comps_field->as<dynamic_ptr>() : nullptr;
  // A whole new collection written over the field.
  if ((comps ? comps->get() : nullptr) != hot_collection_.get()) {
    forget_hot();
    if (comps)
      hot_collection_ = *comps;
  }
  hot_entry& entry = hot_[slot];
  if (!(hot_known_ & (1u << slot))) {
    entry.found = lookup_component(kHotClasses[slot], &entry.held);
    hot_known_ |= static_cast<uint16_t>(1u << slot);
  }
  return entry.found;
}

component* object::lookup_component(key_t class_key, std::shared_ptr<dynamic>* held) const {
  field* comps_field = cached_field(*this, components_field_, "components"_key);
  auto* comps = (comps_field && comps_field->is<dynamic_ptr>()) ? &comps_field->as<dynamic_ptr>() : nullptr;
  if (!comps || !*comps)
    return nullptr;
  auto* comp_field = (*comps)->findField<dynamic_ptr>(class_key);
  if (comp_field && *comp_field) {
    if (held)
      *held = *comp_field;
    return dynamic_cast<component*>(comp_field->get());
  }
  // A subclass registered as also being @p class_key (component::alias_class()).
  if (!has_component_alias(class_key))
    return nullptr;
  component* found = nullptr;
  (*comps)->forEach([&](key_t, const field& f) {
    if (!found && f.is<dynamic_ptr>())
      if (auto* c = dynamic_cast<component*>(f.as<dynamic_ptr>().get()); c && c->alias_class() == class_key) {
        found = c;
        if (held)
          *held = f.as<dynamic_ptr>();
      }
  });
  return found;
}

void object::forget_hot() const {
  hot_.fill(hot_entry{});
  hot_collection_.reset();
  hot_known_ = 0;
  hot_typed_ = 0;
}

void object::components_changed() {
  forget_hot();
  if (layer* owning = owning_layer())
    owning->forget_surface(*this);
}

void object::remove_component(key_t class_key) {
  remove_collection_entry(*this, "components"_key, class_key);
  if (auto* owning_layer = find_owning_layer(*this)) {
    owning_layer->invalidate_component_index(/*resync_sprites=*/false);
    owning_layer->mark_dirty(*this);
  }
}

void object::add_child(key_t name, dynamic_ptr child) {
  layer* owning_layer = find_owning_layer(*this);
  // A replaced child leaves the layer's indexes first.
  if (auto* children = findField<dynamic_ptr>("children"_key); owning_layer && children && *children) {
    if (auto* old = (*children)->findField<dynamic_ptr>(name); old && *old && old->get() != child.get())
      if (auto* old_obj = dynamic_cast<object*>(old->get()))
        owning_layer->remove_subtree(*old_obj);
  }
  auto* new_child = dynamic_cast<object*>(child.get());
  set_collection_entry(*this, "children"_key, name, std::move(child));
  if (!new_child)
    return;
  const bool fresh = !subtree_linked_to_a_layer(*new_child);
  // Link the new subtree's parent/owning-layer back-pointers right away, as
  // layer::add_object() does: callers reaching this over RMI (or MCP)
  // have no other way to run link_parents(), and world_transform()/
  // scene::find_object() references depend on it. Only the new subtree:
  // O(subtree), not O(this object's subtree).
  auto ud = std::make_shared<object_parent>();
  ud->parent = this;
  ud->owning_layer = owning_layer;
  new_child->setUserdata(std::move(ud));
  link_parents(*new_child);
  if (!owning_layer)
    return;
  // A subtree that was in a layer may still be indexed where it was:
  // rebuild the index as before (spec/59_main_loop_performance section 3.4).
  if (fresh)
    owning_layer->attach_subtree(*new_child);
  else
    owning_layer->invalidate_component_index();
}

pose_component* object::pose() const {
  return component_as<pose_component>();
}

const object_parent* object::parent_data() const {
  auto ud = getUserdata();
  if (ud.get() != parent_ud_held_.get()) {
    parent_ud_ = dynamic_cast<const object_parent*>(ud.get());
    parent_ud_held_ = std::move(ud);
  }
  return parent_ud_;
}

object* object::linked_parent() const {
  const object_parent* data = parent_data();
  return data ? data->parent : nullptr;
}

key_t object::collection_entry() const {
  const object_parent* data = parent_data();
  return data ? data->entry : key_t{0U};
}

layer* object::owning_layer() const {
  const object_parent* data = parent_data();
  return data ? data->owning_layer : nullptr;
}

transform2d object::world_transform() const {
  transform2d local;
  if (auto* p = pose())
    local = p->local_transform();

  if (object* parent = linked_parent())
    return transform2d::compose(parent->world_transform(), local);
  return local;
}

facing object::world_facing() const {
  facing total = facing::south;
  for (const object* o = this; o; o = o->linked_parent())
    if (const auto* p = o->pose())
      total = total + p->facing();
  return total;
}

transform2d object::draw_transform() const {
  transform2d local;
  if (auto* p = pose()) {
    local = p->local_transform();
    const vec2 offset = p->draw_offset();
    local.tx += offset.x;
    local.ty += offset.y;
  }

  if (object* parent = linked_parent())
    return transform2d::compose(parent->draw_transform(), local);
  return local;
}

float height_of(const object& obj) {
  float out = 0.0f;
  object* cur = const_cast<object*>(&obj);
  while (cur) {
    if (auto* p = cur->pose())
      out += p->z();
    cur = cur->linked_parent();
  }
  return out;
}

std::vector<object*> object::ordered_children() const {
  std::vector<std::pair<key_t, object*>> found;
  if (const auto* children = findField<dynamic_ptr>("children"_key); children && *children)
    (*children)->forEachChild<object>([&](key_t key, object& child) { found.emplace_back(key, &child); });
  std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) {
    const int32_t order_a = a.second->sibling_order(), order_b = b.second->sibling_order();
    return order_a != order_b ? order_a < order_b : a.first.id < b.first.id;
  });
  std::vector<object*> out;
  out.reserve(found.size());
  for (const auto& [key, child] : found)
    out.push_back(child);
  return out;
}

object* object::find_child(const std::string& name) const {
  std::vector<object*> level = ordered_children();
  while (!level.empty()) {
    std::vector<object*> next;
    for (object* child : level) {
      if (const auto* n = child->findField<std::string>("name"_key); n && *n == name)
        return child;
      const std::vector<object*> below = child->ordered_children();
      next.insert(next.end(), below.begin(), below.end());
    }
    level = std::move(next);
  }
  return nullptr;
}

bool subtree_linked_to_a_layer(const object& root) {
  const auto ud = root.getUserdata();
  if (const auto* parent_ud = dynamic_cast<const object_parent*>(ud.get()); parent_ud && parent_ud->owning_layer)
    return true;
  auto* children = root.findField<dynamic_ptr>("children"_key);
  if (!children || !*children)
    return false;
  bool linked = false;
  (*children)->forEachChild<object>([&linked](key_t, object& child) {
    linked = linked || subtree_linked_to_a_layer(child);
  });
  return linked;
}

bool visible_in_tree(const object& obj) {
  const object* cur = &obj;
  while (cur) {
    if (!cur->visible())
      return false;
    cur = cur->linked_parent();
  }
  return true;
}

std::optional<texture_filter> filter_in_tree(const object& obj) {
  for (const object* cur = &obj; cur; cur = cur->linked_parent())
    if (const auto filter = cur->filter())
      return filter;
  return std::nullopt;
}

void link_parents(object& root) {
  auto root_ud = std::dynamic_pointer_cast<object_parent>(root.getUserdata());
  layer* owning_layer = root_ud ? root_ud->owning_layer : nullptr;

  // Components deserialized with a scene have no owner link yet.
  auto link_components = [](object& node) {
    node.components_changed();
    auto* comps = node.findField<dynamic_ptr>("components"_key);
    if (!comps || !*comps)
      return;
    (*comps)->forEach([&](key_t, const field& f) {
      if (!f.is<dynamic_ptr>() || !f.as<dynamic_ptr>())
        return;
      dynamic& comp = *f.as<dynamic_ptr>();
      auto ud = std::dynamic_pointer_cast<component_owner>(comp.getUserdata());
      if (ud && ud->owner == &node)
        return;
      auto owner = std::make_shared<component_owner>();
      owner->owner = &node;
      comp.setUserdata(std::move(owner));
    });
  };
  link_components(root);
  std::function<void(object&)> recurse = [&](object& node) {
    auto* children = node.findField<dynamic_ptr>("children"_key);
    if (!children || !*children)
      return;
    (*children)->forEachChild<object>([&](key_t, object& child) {
      auto parent_ud = std::make_shared<object_parent>();
      parent_ud->parent = &node;
      parent_ud->owning_layer = owning_layer;
      child.setUserdata(std::move(parent_ud));
      link_components(child);
      recurse(child);
    });
  };
  recurse(root);
}

void register_object() {
  auto proto = dynamic_ptr{"Object"_rkey, {}};
  // Every field/method of this class and its subclasses is reachable from
  // game scripts (spec/23_scripting/DESIGN.md section 7.4).
  (*proto)[dynamic::CLASS].addAttribute(attr<Scriptable>());
  proto->addField(
      "components"_rkey,
      field{
          dynamic_ptr{key_t{0U}, {}},
          attr<DisplayName>("Components"),
          attr<Description>("Attached components, keyed by their registered class name."),
          attr<Category>("Content"),
          // Structural -- already represented by the Inspector's per-component
          // sections, not a raw editable field (see inspector_window.cpp).
          attr<Hidden>(),
          attr<ScriptReadOnly>()});
  proto->addField(
      "children"_rkey,
      field{
          dynamic_ptr{key_t{0U}, {}},
          attr<DisplayName>("Children"),
          attr<Description>("Nested child objects."),
          attr<Category>("Content"),
          // Structural -- already represented by the Hierarchy window's own
          // tree, not a raw editable field (see inspector_window.cpp).
          attr<Hidden>(),
          attr<ScriptReadOnly>()});
  proto->addField(
      "name"_rkey,
      field{
          std::string{""},
          attr<Replicated>(),
          attr<DisplayName>("Name"),
          attr<Description>("Name for lookup/debugging."),
          attr<Category>("Identity"),
          // Edited in the Inspector's header row, not as a table field.
          attr<Hidden>()});
  proto->addField(
      "visible"_rkey,
      field{
          true,
          attr<Replicated>(),
          attr<DisplayName>("Visible"),
          attr<Description>("Hides this object and everything under it. Physics, audio and scripts keep "
                            "running."),
          attr<Category>("Identity"),
          // Edited in the Inspector's header row and the Hierarchy's eye.
          attr<Hidden>(),
          attr<Animatable>()});
  proto->addField(
      "sibling_order"_rkey,
      field{
          int32_t{0},
          attr<DisplayName>("Sibling Order"),
          attr<Description>("Position among its siblings in the Hierarchy (ascending). Editor "
                            "bookkeeping only; the scene graph itself is unordered."),
          attr<Category>("Identity"),
          attr<Hidden>()});
  proto->addField(
      "id"_rkey,
      field{
          key_t{0U},
          attr<DisplayName>("ID"),
          attr<Description>("Stable identifier assigned once, at creation, by object::create(). "
                            "Addresses this object from outside the scene graph (the editor, "
                            "gameplay scripts) even after it moves to a different parent -- unlike "
                            "a \"children\"-collection key, which changes on reparent. Never "
                            "reassigned; resolved via scene::find_object()."),
          attr<Category>("Identity"),
          // Shown read-only in the Inspector's header line.
          attr<Hidden>(),
          attr<ScriptReadOnly>()});
  proto->addField(
      "prefab_node"_rkey,
      field{
          key_t{0U},
          attr<DisplayName>("Prefab Node"),
          attr<Description>("This object's node id within the prefab it came from (0 = not from a "
                            "prefab, e.g. an object added to an instance). Managed by prefab_manager "
                            "(spec/24_prefabs/DESIGN.md section 3); never reassigned by a prefab sync."),
          attr<Category>("Identity"),
          attr<Hidden>(),
          attr<ScriptReadOnly>()});
  proto->addField(
      "tags"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Tags"),
          attr<Description>("Comma-separated gameplay tags (e.g. \"player, enemy\"), matched by scripts' "
                            "has_tag() and genie.scene.find_by_tag()."),
          attr<Category>("Identity")});
  proto->addField(
      "texture_filter"_rkey,
      field{
          "Inherit"_rkey,
          attr<DisplayName>("Texture Filter"),
          attr<Description>("How the images of this object and its children are sampled. \"Nearest\": whole "
                            "texels, for pixel art at whole-number zooms. \"Linear\": smooth. \"PixelArt\": sharp "
                            "texels with antialiased edges, for pixel art in perspective or isometric views, "
                            "rotated or at any zoom. \"Inherit\": as the parent, the layer, the project's "
                            "render.texture_filter, then the atlas."),
          attr<Enum>(Enum::table{{"Inherit", 0}, {"Nearest", 1}, {"Linear", 2}, {"PixelArt", 3}}),
          attr<Category>("Rendering")});
  proto->addMethod(
      "has_tag"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            std::string tags = "," + self.get_as<std::string>("tags"_key) + ",";
            tags.erase(std::remove(tags.begin(), tags.end(), ' '), tags.end());
            dynamic result;
            result["value"_key] = tags.find("," + p.get_as<std::string>("tag"_key) + ",") != std::string::npos;
            return result;
          },
          attr<DisplayName>("has_tag"),
          attr<ScriptArgs>(std::vector<std::string>{"tag:str"}),
          attr<Description>("Whether \"tags\" contains \"tag\". Returns \"value\" (bool).")});
  // RMI instantiation hook (bison's HOOK_CONSTRUCT): an Object a client
  // creates with instantiate() gets the same stable "id" object::create()
  // assigns in-process, plus an optional "name" from the instantiate params.
  proto->addMethod(
      "__construct"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            if (self.get_as<key_t>("id"_key, key_t{0U}) == key_t{0U})
              self["id"_key] = bison::rmi::shared::generate_id();
            if (const auto* name = p.findField<std::string>("name"_key))
              self["name"_key] = *name;
            return dynamic{};
          },
          attr<DisplayName>("__construct"),
          attr<Description>(
              "Assign a stable \"id\" when instantiated over RMI. Params: optional \"name\" "
              "(string).")});
  proto->addMethod(
      "set_component"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<object&>(self).set_component(
                key_param(p, "class"_key),
                resolve_ref_param(p, "component"_key));
            return dynamic{};
          },
          attr<DisplayName>("set_component"),
          attr<Description>(
              "Attach or replace a component, keyed by its own registered class. Params: "
              "\"class\" (key_t, e.g. \"PoseComponent\"), \"component\" (object).")});
  proto->addMethod(
      "find_component"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            if (auto* comps = self.findField<dynamic_ptr>("components"_key); comps && *comps) {
              if (auto* comp_field = (*comps)->findField<dynamic_ptr>(
                      key_param(p, "class"_key));
                  comp_field && *comp_field)
                set_ref_result(result, "component"_key, *comp_field);
            }
            return result;
          },
          attr<DisplayName>("find_component"),
          attr<ScriptArgs>(std::vector<std::string>{"class:key"}),
          attr<Description>("Look up a previously attached component by its registered class. Params: "
                            "\"class\" (key_t). Returns \"component\" (object, the live instance), "
                            "absent if none is attached.")});
  proto->addMethod(
      "remove_component"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<object&>(self).remove_component(
                key_param(p, "class"_key));
            return dynamic{};
          },
          attr<DisplayName>("remove_component"),
          attr<ScriptArgs>(std::vector<std::string>{"class:key"}),
          attr<Description>(
              "Detach a previously attached component, keyed by its own registered "
              "class. No-op if none is attached. Params: \"class\" (key_t).")});
  proto->addMethod(
      "add_child"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<object&>(self).add_child(
                key_param(p, "name"_key), resolve_ref_param(p, "child"_key));
            return dynamic{};
          },
          attr<DisplayName>("add_child"),
          attr<Description>(
              "Attach or replace a named child object. Params: \"name\" (key_t), \"child\" "
              "(object).")});
  proto->addMethod(
      "world_transform"_rkey,
      method{
          [](dynamic& self, const dynamic&) -> dynamic {
            transform2d t = static_cast<object&>(self).world_transform();
            dynamic result;
            result["m00"_key] = t.m00;
            result["m01"_key] = t.m01;
            result["m10"_key] = t.m10;
            result["m11"_key] = t.m11;
            result["tx"_key] = t.tx;
            result["ty"_key] = t.ty;
            return result;
          },
          attr<DisplayName>("world_transform"),
          attr<Description>("This object's world transform: its own PoseComponent's local transform "
                            "(identity if none) composed with every ancestor's, up to the root. "
                            "Requires link_parents() to have run since the tree was last structurally "
                            "changed. Returns the 3x2 matrix as \"m00\"/\"m01\"/\"m10\"/\"m11\"/\"tx\"/"
                            "\"ty\" (float).")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Object"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("object")));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("A scene graph entity: components plus nested children."));
  // "Object" is itself one of the Hierarchy window's "Create" picker
  // entries (the plain base type) -- every entry needs a Category to sort
  // into, same as any registered subclass (see object.hpp's "Subclassing
  // for scripting/extension" doc comment).
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("General"));
  dynamic::addClass(
      "genie"_key, std::move(proto), key_t{0U}, dynamic::make_factory<object>("genie"_key, "Object"_key));
}

} // namespace bdg::genie
