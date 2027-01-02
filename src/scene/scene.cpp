// MIT License © 2026 Binary Dice Games
/// @file scene.cpp
/// @brief Registers the Scene prototype and implements scene's layer
///        collection and render-order cache.
#include "src/scene/scene.hpp"
#include "src/core/hash.hpp"
#include "src/logging/genie_log.hpp"
#include "src/baked/baked_file.hpp"
#include "src/baked/baked_scene.hpp"
#include "src/scene/scene_codec.hpp"
#include "src/scene/component.hpp"
#include "src/packaging/vfs.hpp"
#include "src/scene/agent_info_component.hpp"
#include "src/scene/sketch_layer.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/ref_param.hpp"

#include <context/file_service.hpp>

#include <algorithm>
#include <atomic>
#include <memory>
#include <set>
#include <stdexcept>
#include <utility>
#include <vector>

namespace bdg::genie {

std::uint64_t scene::next_serial() {
  static std::atomic<std::uint64_t> next{1};
  return next.fetch_add(1, std::memory_order_relaxed);
}

using namespace bdg::bison;

namespace {

// The owning dynamic_ptr of an object linked into a scene: the entry in its
// parent's "children" (or its layer's "objects") collection. find_object()
// only has a raw pointer, which can't be handed to an RMI session table.
dynamic_ptr owning_ptr(object& obj) {
  auto ud = std::dynamic_pointer_cast<object_parent>(obj.getUserdata());
  if (!ud)
    return dynamic_ptr{nullptr};
  dynamic* owner = ud->parent ? static_cast<dynamic*>(ud->parent)
                              : static_cast<dynamic*>(ud->owning_layer);
  if (!owner)
    return dynamic_ptr{nullptr};
  auto* coll = owner->findField<dynamic_ptr>(
      ud->parent ? "children"_key : "objects"_key);
  dynamic_ptr found{nullptr};
  if (coll && *coll) {
    (*coll)->forEach([&](key_t, const field& f) {
      if (f.is<dynamic_ptr>() && f.as<dynamic_ptr>().get() == &obj)
        found = f.as<dynamic_ptr>();
    });
  }
  return found;
}

/// @brief Resolve @p path against @p resource_dir with the same sandboxing
///        `wish::file_service::resolve_path()` uses everywhere else, or
///        throw. Mirrors `asset_manager::resolve_or_throw()`.
std::filesystem::path resolve_or_throw(const std::string& path, const std::filesystem::path& resource_dir) {
  auto resolved = wish::file_service::resolve_path(path, resource_dir, /*allow_absolute=*/false);
  if (resolved.empty()) {
    if (path.empty())
      throw std::runtime_error("genie::scene: path must not be empty");
    throw std::runtime_error("genie::scene: path escapes the resource directory: " + path);
  }
  return resolved;
}

// A component whose class this build lacks (a missing extension,
// spec/41_project_extensions section 5.5) loads as plain data: inactive, but
// kept by the next save. Name each such class once per load.
void warn_unknown_components(const scene& sc) {
  std::set<hash_t> warned;
  sc.for_each_layer_ordered([&](key_t, layer& l) {
    l.for_each_descendant([&](object& obj) {
      auto* comps = obj.findField<dynamic_ptr>("components"_key);
      if (!comps || !*comps)
        return;
      (*comps)->forEach([&](key_t, const field& f) {
        if (!f.is<dynamic_ptr>())
          return;
        const auto& comp = f.as<dynamic_ptr>();
        if (!comp || dynamic_cast<component*>(comp.get()))
          return;
        const key_t klass = comp->get_as<key_t>(dynamic::CLASS, key_t{0U});
        if (klass.id != 0U && warned.insert(klass.id).second)
          log_warning(kLogScene, "unknown component class '" +
              lookup_registered_key_name(klass.id).value_or(std::to_string(klass.id)) +
              "' is inactive (is its extension built in?)");
      });
    });
  });
}

} // namespace

void scene::add_layer(key_t name, dynamic_ptr child_layer) {
  // Persist the key's readable name with the layer (scene::load() re-registers it).
  if (child_layer && child_layer->get_as<std::string>("name"_key, std::string{}).empty())
    if (auto readable = lookup_registered_key_name(name.id))
      (*child_layer)["name"_key] = *readable;
  if (auto* l = dynamic_cast<layer*>(child_layer.get())) {
    l->set_owning_scene(this);
    l->link_objects(); // converts older poses now that the cell is known
  }
  set_collection_entry(*this, "layers"_key, name, std::move(child_layer));
  refresh_layers_order();
}

std::string scene::free_layer_key(const std::string& name) const {
  const auto taken = [this](const std::string& candidate) {
    bool found = false;
    for_each_layer_ordered([&](key_t k, layer&) {
      // Scene files name a key by its registered name, so that counts too.
      const auto readable = lookup_registered_key_name(k.id);
      found = found || k == key_t{candidate} || (readable && *readable == candidate);
    });
    return found;
  };
  std::string out = name;
  for (int i = 2; taken(out); ++i)
    out = name + " " + std::to_string(i);
  return out;
}

void scene::remove_layer(key_t name) {
  if (auto* layers = findField<dynamic_ptr>("layers"_key); layers && *layers) {
    if (auto* entry = (*layers)->findField<dynamic_ptr>(name); entry && *entry) {
      if (auto* l = dynamic_cast<layer*>(entry->get()))
        l->set_owning_scene(nullptr);
    }
  }
  remove_collection_entry(*this, "layers"_key, name);
  refresh_layers_order();
  reindex_objects();
}

void scene::refresh_layers_order() {
  auto* layers = findField<dynamic_ptr>("layers"_key);
  if (!layers || !*layers)
    return;

  std::vector<std::pair<key_t, int32_t>> entries;
  (*layers)->forEach([&](key_t k, const field& f) {
    if (!f.is<dynamic_ptr>())
      return;
    const auto& child = f.as<dynamic_ptr>();
    int32_t order = 0;
    if (child) {
      if (auto* of = child->findField<int32_t>("order"_key))
        order = *of;
    }
    entries.emplace_back(k, order);
  });

  std::stable_sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) { return a.second < b.second; });

  auto cache = dynamic_ptr{key_t{0U}, {}};
  for (size_t i = 0; i < entries.size(); ++i) {
    cache[i] = static_cast<int32_t>(entries[i].first.id);
  }
  (*this)["__layers_order__"_key] = cache;
}

void scene::for_each_layer_ordered(const std::function<void(key_t, layer&)>& fn) const {
  auto* layers = findField<dynamic_ptr>("layers"_key);
  if (!layers || !*layers)
    return;

  if (auto* cache = findField<dynamic_ptr>("__layers_order__"_key); cache && *cache) {
    (*cache)->forEach([&](key_t, const field& entry) {
      if (!entry.is<int32_t>())
        return;
      key_t child_key{static_cast<hash_t>(entry.as<int32_t>())};
      auto* layer_field = (*layers)->findField<dynamic_ptr>(child_key);
      if (!layer_field || !*layer_field)
        return;
      if (auto* l = dynamic_cast<layer*>(layer_field->get())) {
        l->set_owning_scene(this);
        fn(child_key, *l);
      }
    });
    return;
  }

  (*layers)->forEachChild<layer>([&](key_t key, layer& l) {
    l.set_owning_scene(this);
    fn(key, l);
  });
}

void scene::save(const std::string& path, const std::filesystem::path& resource_dir) const {
  auto resolved = resolve_or_throw(path, resource_dir);

  std::string error;
  if (!baked::write_file(resolved, baked::encode_scene(to_scene_json(*this)), error))
    throw std::runtime_error("genie::scene: failed to write " + path + ": " + error);
}

scene_ptr scene::load(const std::string& path, const std::filesystem::path& resource_dir) {
  auto resolved = resolve_or_throw(path, resource_dir);

  auto bytes = vfs::read_all(resolved);
  if (!bytes)
    throw std::runtime_error("genie::scene: failed to open file for reading: " + path);

  scene_ptr loaded;
  try {
    loaded = from_scene_json(
        baked::decode_scene(reinterpret_cast<const uint8_t*>(bytes->data()), bytes->size()));
  } catch (const std::exception& e) {
    throw std::runtime_error("genie::scene: failed to load scene file " + path + ": " + e.what());
  }

  // link_objects() sets every root object's owning-layer back-pointer and
  // runs link_parents() on its subtree, so both world_transform() and
  // pose_component's dirty-tracking setters work immediately post-load.
  loaded->for_each_layer_ordered([](key_t key, layer& l) {
    l.link_objects();
    // Layer keys are one-way hashes; the saved name makes them readable again.
    auto readable = l.get_as<std::string>("name"_key, std::string{});
    if (!readable.empty())
      register_key_name(key.id, readable);
  });
  loaded->reindex_objects();
  warn_unknown_components(*loaded);
  clamp_sketch_limits(*loaded);
  loaded->set_source_path(path);

  return loaded;
}

float scene::depth_coordinate(const object& obj) const {
  if (vertical_physics())
    return obj.world_transform().ty;
  return height_of(obj);
}

int32_t scene::slice_of(const object& obj) const {
  return slice_at(depth_coordinate(obj));
}

std::uint64_t scene::component_generation() const {
  std::uint64_t h = kHashSeed;
  const auto mix = [&h](std::uint64_t v) { h = hash_combine(h, v); };
  for_each_layer_ordered([&](key_t, layer& lyr) {
    mix(reinterpret_cast<std::uintptr_t>(&lyr));
    mix(lyr.component_generation());
    mix(lyr.visible() ? 1u : 0u);
  });
  return h;
}

scene::~scene() {
  auto* layers = findField<dynamic_ptr>("layers"_key);
  if (!layers || !*layers)
    return;
  (*layers)->forEachChild<layer>([this](key_t, layer& l) {
    if (l.owning_scene() == this)
      l.set_owning_scene(nullptr);
  });
}

void scene::reindex_objects() {
  ++index_rebuilds_;
  object_index_.clear();
  for_each_layer_ordered([this](key_t, layer& lyr) {
    lyr.for_each_descendant([this](object& obj) {
      auto id = obj.id();
      if (id.id != 0U)
        object_index_[id] = &obj;
    });
  });
  mark_object_index_current();
}

namespace {

void for_each_in_subtree(object& root, const std::function<void(object&)>& fn) {
  fn(root);
  auto* children = root.findField<dynamic_ptr>("children"_key);
  if (!children || !*children)
    return;
  (*children)->forEachChild<object>([&fn](key_t, object& child) { for_each_in_subtree(child, fn); });
}

} // namespace

void scene::index_subtree(object& root) {
  for_each_in_subtree(root, [this](object& obj) {
    if (const auto id = obj.id(); id.id != 0U)
      object_index_[id] = &obj;
  });
}

void scene::unindex_subtree(object& root) {
  for_each_in_subtree(root, [this](object& obj) {
    if (auto it = object_index_.find(obj.id()); it != object_index_.end() && it->second == &obj)
      object_index_.erase(it);
  });
}

object* scene::find_object(key_t id) const {
  auto it = object_index_.find(id);
  return it != object_index_.end() ? it->second : nullptr;
}

std::vector<std::string> scene::packages() const {
  std::vector<std::string> out;
  const auto* f = findField<dynamic_ptr>("packages"_key);
  if (!f || !*f)
    return out;
  for (size_t i = 0;; ++i) {
    const field* e = (*f)->findField(key_t{static_cast<hash_t>(i)});
    if (!e)
      break;
    if (const auto* s = e->get<std::string>())
      out.push_back(*s);
  }
  return out;
}

void scene::set_packages(const std::vector<std::string>& names) {
  auto list = dynamic_ptr{key_t{0U}, {}};
  std::vector<std::string> seen;
  for (const auto& n : names) {
    if (n.empty() || std::find(seen.begin(), seen.end(), n) != seen.end())
      continue;
    (*list)[key_t{static_cast<hash_t>(seen.size())}] = n;
    seen.push_back(n);
  }
  (*this)["packages"_key] = list;
}

void register_scene() {
  auto proto = dynamic_ptr{"Scene"_rkey, {}};
  // Every field/method of this class and its subclasses is reachable from
  // game scripts (spec/23_scripting/DESIGN.md section 7.4).
  (*proto)[dynamic::CLASS].addAttribute(attr<Scriptable>());
  proto->addField(
      "layers"_rkey,
      field{
          dynamic_ptr{key_t{0U}, {}},
          attr<DisplayName>("Layers"),
          attr<Description>("Depth-ordered layers making up this scene."),
          attr<Hidden>(), // structural: edited by the Hierarchy, not as a raw Inspector field
          attr<Category>("Content"), attr<Order>(0)});
  proto->addField(
      "active_sketch"_rkey,
      field{
          std::string{},
          attr<DisplayName>("Active Sketch"),
          attr<Description>("Name of the sketch layer being edited (editor state saved with the scene)."),
          attr<Hidden>(),
          attr<Category>("Sketch"), attr<Order>(1)});
  proto->addField(
      "name"_rkey,
      field{
          std::string{""},
          attr<DisplayName>("Name"),
          attr<Description>("Name for lookup/debugging."),
          attr<Category>("Identity"), attr<Order>(2)});
  add_agent_text_fields(*proto); // description / tags / notes for AI agents (spec 31)
  proto->addField(
      "packages"_rkey,
      field{
          dynamic_ptr{key_t{0U}, {}},
          attr<DisplayName>("Packages"),
          attr<Description>("Packages linked to this scene: with its own package and the startup package, the "
                            "only packages it may use (spec/36_asset_packages)."),
          attr<Hidden>(), // edited by the Inspector's package list, not as a raw field
          attr<Category>("Packages"), attr<Order>(3)});
  proto->addField(
      "physics_plane"_rkey,
      field{"Floor"_key, attr<DisplayName>("Physics Plane"),
          attr<Description>("The plane the game is played in. \"Floor\" (x, y) for top-down games, "
                            "\"Vertical\" (x, z, gravity down) for side-scrollers."),
          attr<Enum>(Enum::table{{"Floor", 0}, {"Vertical", 1}}), attr<Category>("Space"), attr<Order>(11)});
  proto->addField(
      "cell_size"_rkey,
      field{float{32.0f}, attr<DisplayName>("Cell Size"),
          attr<Description>("The edge of the scene grid's cubic cell, in world units: a level is one cell tall "
                            "and every tilemap's cells lie on this grid (spec/56_scene_grid)."),
          attr<Category>("Space"), attr<Order>(12)});
  proto->addField(
      "isometric_cell_width"_rkey,
      field{int32_t{0}, attr<DisplayName>("Isometric Cell Width"),
          attr<Description>("For isometric art on whole pixels: the width of one cell's diamond in pixels, a "
                            "multiple of 4, e.g. 128 for 128x64 art. Replaces Cell Size, which becomes this width "
                            "divided by 1.4142. 0 uses Cell Size (spec/75_buildings)."),
          attr<Category>("Space"), attr<Order>(13)});
  proto->addField(
      "gravity"_rkey,
      field{float{980.0f}, attr<DisplayName>("Gravity"),
          attr<Description>("The downward acceleration in world units per second squared. Vertical plane: of "
                            "every rigid body (times its Gravity Scale). Floor plane: of a FloorAgentComponent "
                            "falling off a ledge to the floor below (spec/54_tilemap_levels); 0 drops it at once."),
          attr<Category>("Space"), attr<Order>(14)});
  proto->addField(
      "nav_grid_cell_size"_rkey,
      field{
          float{32.0f},
          attr<DisplayName>("Nav Grid Cell Size"),
          attr<Description>("World-unit size of one navigation-mesh grid cell (nav_manager::bake())."),
          attr<Category>("Navigation"), attr<Order>(4)});
  proto->addField(
      "nav_jump_height"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Nav Jump Height"),
          attr<Description>("Vertical plane only: maximum vertical rise a jump edge may cover, world units."),
          attr<Category>("Navigation"), attr<Order>(6)});
  proto->addField(
      "nav_jump_distance"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Nav Jump Distance"),
          attr<Description>("Vertical plane only: maximum horizontal reach a jump edge may cover, world units."),
          attr<Category>("Navigation"), attr<Order>(7)});
  proto->addField(
      "nav_agent_radius"_rkey,
      field{
          float{0.0f},
          attr<DisplayName>("Nav Agent Radius"),
          attr<Description>("Grows every blocked cell outward by this many world units at bake time."),
          attr<Category>("Navigation"), attr<Order>(8)});
  proto->addField(
      "nav_bounds_margin"_rkey,
      field{
          float{64.0f},
          attr<DisplayName>("Nav Bounds Margin"),
          attr<Description>("World units added around the auto-derived bake bounds (the union of every "
                            "blocking/terrain shape's AABB)."),
          attr<Category>("Navigation"), attr<Order>(9)});
  proto->addMethod(
      "add_layer"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<scene&>(self).add_layer(
                key_param(p, "name"_key), resolve_ref_param(p, "layer"_key));
            return dynamic{};
          },
          attr<DisplayName>("add_layer"),
          attr<Description>(
              "Attach or replace a named layer. Params: \"name\" (key_t), \"layer\" "
              "(object).")});
  proto->addMethod(
      "reindex_objects"_rkey,
      method{
          [](dynamic& self, const dynamic&) -> dynamic {
            static_cast<scene&>(self).reindex_objects();
            return dynamic{};
          },
          attr<DisplayName>("reindex_objects"),
          attr<Description>("Rebuild the \"id\" -> object lookup index (find_object()) by walking every "
                            "layer's full object subtree. Call after any structural change to this "
                            "scene's object tree (an object created, removed, or moved to a different "
                            "parent).")});
  proto->addMethod(
      "find_object"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            if (auto* found = static_cast<scene&>(self).find_object(
                    key_param(p, "id"_key))) {
              // Non-owning: found is a raw pointer into this scene's own
              // tree, wrapped in a no-op-deleter dynamic_ptr purely so it
              // fits the method-return convention -- matches
              // scene_path.hpp's resolve_object() contract (resolve, use
              // immediately, never retain past the current call).
              if (in_rmi_dispatch())
                set_ref_result(result, "object"_key, owning_ptr(*found));
              else
                result["object"_key] = dynamic_ptr{std::shared_ptr<dynamic>(
                    static_cast<dynamic*>(found), [](dynamic*) {})};
            }
            return result;
          },
          attr<DisplayName>("find_object"),
          attr<Description>("O(1) lookup of a previously-reindex_objects()-indexed object by its stable "
                            "\"id\" field. Params: \"id\" (key_t). Returns \"object\" (object, a "
                            "non-owning reference -- do not retain past this call), absent if unknown.")});
  proto->addMethod(
      "cell_of"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            const grid_cell c = static_cast<scene&>(self).cell_of(
                p.get_as<float>("x"_key, 0.0f), p.get_as<float>("y"_key, 0.0f), p.get_as<float>("z"_key, 0.0f));
            dynamic result;
            result["x"_key] = c.x;
            result["y"_key] = c.y;
            result["z"_key] = c.z;
            return result;
          },
          attr<DisplayName>("cell_of"),
          attr<Description>("The scene grid cell holding a world point (spec/56_scene_grid). Params: \"x\", "
                            "\"y\", \"z\" (float, world units). Returns \"x\" (column), \"y\" (depth row), "
                            "\"z\" (level) as int32.")});
  proto->addMethod(
      "slice_of"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            auto ref = resolve_ref_param(p, "object"_key);
            if (auto* obj = dynamic_cast<object*>(ref.get()))
              result["value"_key] = static_cast<scene&>(self).slice_of(*obj);
            return result;
          },
          attr<DisplayName>("slice_of"),
          attr<Description>("The slice an object is in: its level in the floor plane, its depth row in the "
                            "vertical plane (spec/56_scene_grid 3.3). It picks the "
                            "object's physics world and navigation slice. Params: \"object\" (object). Returns "
                            "\"value\" (int32), absent for an unknown object.")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Scene"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("scene")));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("The top-level scene graph root."));
  dynamic::addClass("genie"_key, std::move(proto), key_t{0U}, dynamic::make_factory<scene>("genie"_key, "Scene"_key));
}

} // namespace bdg::genie
