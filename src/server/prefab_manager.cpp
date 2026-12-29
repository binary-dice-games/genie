// MIT License © 2026 Binary Dice Games
/// @file prefab_manager.cpp
/// @brief Implementation and registration of prefab_manager
///        (spec/24_prefabs/DESIGN.md sections 4-6).
#include "src/server/prefab_manager.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/baked/baked_file.hpp"
#include "src/baked/baked_prefab.hpp"
#include "src/baked/document_text.hpp"
#include "src/packaging/vfs.hpp"
#include "src/logging/genie_log.hpp"
#include "src/scene/field_codec.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object_ref.hpp"
#include "src/scene/prefab_codec.hpp"
#include "src/scene/prefab_links.hpp"
#include "src/scene/ref_param.hpp"
#include "src/scene/scene.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/toolchains/prefab_toolchain.hpp"
#endif // GENIE_PLAYER_ONLY

#include <context/file_service.hpp>

#include "src/rmi/shared/ids.hpp"

#include <algorithm>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <sstream>
#include <stdexcept>
#include <unordered_map>
#include <utility>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

constexpr size_t kMaxNesting = 16;
const bison::key_t kPic{"PrefabInstanceComponent"};

// ── small tree helpers ──────────────────────────────────────────────────────

hash_t pid(const object& o) {
  return o.get_as<bison::key_t>("prefab_node"_key, bison::key_t{0U}).id;
}

void set_pid(object& o, hash_t id) {
  o["prefab_node"_key] = bison::key_t{id};
}

hash_t fresh_id() {
  return bison::rmi::shared::generate_id().id;
}

std::string path_key(const std::vector<bison::key_t>& path) {
  std::string out;
  for (const auto& k : path)
    out += codec_key_name(k) + "/";
  return out;
}

object* parent_of(const object& o) {
  auto ud = std::dynamic_pointer_cast<object_parent>(o.getUserdata());
  return ud ? ud->parent : nullptr;
}

layer* layer_of(const object& o) {
  const object* top = &o;
  while (object* p = parent_of(*top))
    top = p;
  auto ud = std::dynamic_pointer_cast<object_parent>(top->getUserdata());
  return ud ? ud->owning_layer : nullptr;
}

dynamic* children_of(object& o) {
  auto* ch = o.findField<dynamic_ptr>("children"_key);
  return (ch && *ch) ? ch->get() : nullptr;
}

/// @brief The collection key and owning pointer of @p child under @p parent.
std::optional<std::pair<bison::key_t, dynamic_ptr>> child_entry(
    object& parent,
    const object& child) {
  dynamic* ch = children_of(parent);
  if (!ch)
    return std::nullopt;
  std::optional<std::pair<bison::key_t, dynamic_ptr>> out;
  ch->forEach([&](bison::key_t k, const field& f) {
    if (!out && f.is<dynamic_ptr>() && f.as<dynamic_ptr>().get() == &child)
      out = std::make_pair(k, f.as<dynamic_ptr>());
  });
  return out;
}

/// @brief A collection key under @p parent based on @p base that is free.
bison::key_t free_child_key(
    object& parent,
    const std::string& base,
    bison::key_t preferred) {
  dynamic* ch = children_of(parent);
  auto taken = [&](bison::key_t k) {
    return ch && ch->findField<dynamic_ptr>(k) != nullptr;
  };
  if (preferred.id != 0U && !taken(preferred))
    return preferred;
  if (!taken(bison::key_t{base}))
    return bison::key_t{base};
  for (int i = 1;; ++i) {
    std::string candidate = base + " (" + std::to_string(i) + ")";
    if (!taken(bison::key_t{candidate}))
      return bison::key_t{candidate};
  }
}

field clone_field(const field& f) {
  if (f.is<dynamic_ptr>() && f.as<dynamic_ptr>())
    return field{dynamic_ptr{f.as<dynamic_ptr>()->clone_ptr()}};
  return f;
}

void assign_field(dynamic& dst, bison::key_t k, const field& value) {
  // Assign the value only, keeping the destination's attributes and
  // bypassing field::operator=()'s stable-type check (a prototype default
  // can legitimately replace a value of the same field).
  static_cast<field_base&>(dst[k]) =
      static_cast<const field_base&>(clone_field(value));
}

bool structural(bison::key_t k) {
  return k == dynamic::CLASS || k == dynamic::PARENT ||
      k == dynamic::NAMESPACE || k == "components"_key || k == "children"_key ||
      k == "id"_key || k == "prefab_node"_key;
}

bison::key_t class_of(const dynamic& d) {
  return d.get_as<bison::key_t>(dynamic::CLASS, bison::key_t{0U});
}

/// @brief Copy @p src's held fields into @p dst, resetting fields only @p dst
///        holds to their prototype default, except where @p keep says so.
void sync_fields(
    dynamic& dst,
    const dynamic& src,
    const std::function<bool(bison::key_t)>& keep) {
  src.forEach([&](bison::key_t k, const field& f) {
    if (!structural(k) && !keep(k))
      assign_field(dst, k, f);
  });
  // Only fields src itself holds: findField() would also find prototype
  // defaults, so a field src leaves at its default would never be reset.
  std::unordered_set<hash_t> src_keys;
  src.forEach([&](bison::key_t k, const field&) { src_keys.insert(k.id); });
  std::vector<bison::key_t> only_dst;
  dst.forEach([&](bison::key_t k, const field&) {
    if (!structural(k) && !keep(k) && !src_keys.count(k.id))
      only_dst.push_back(k);
  });
  const bison::key_t klass = class_of(dst);
  for (bison::key_t k : only_dst)
    if (const field* proto = class_field_proto(klass, k))
      assign_field(dst, k, *proto);
}

/// @brief Every component of @p o as (collection key, component).
std::vector<std::pair<bison::key_t, dynamic_ptr>> components_of(
    const object& o) {
  std::vector<std::pair<bison::key_t, dynamic_ptr>> out;
  auto* cf = o.findField<dynamic_ptr>("components"_key);
  if (!cf || !*cf)
    return out;
  (*cf)->forEach([&](bison::key_t k, const field& f) {
    if (f.is<dynamic_ptr>() && f.as<dynamic_ptr>())
      out.emplace_back(k, f.as<dynamic_ptr>());
  });
  return out;
}

std::unordered_set<hash_t> all_ids(object& root) {
  std::unordered_set<hash_t> out;
  for_each_subtree_object(root, [&](object& o) {
    if (pid(o) != 0U)
      out.insert(pid(o));
  });
  return out;
}

struct visited_node {
  object* node;
  std::vector<bison::key_t> path;
  object* owner;
};

/// @brief Every owned node of @p root (pre-order) with its path.
std::vector<visited_node> owned_nodes(
    object& root,
    const std::unordered_set<hash_t>& root_synced) {
  std::vector<visited_node> out;
  walk_prefab_subtree(
      root,
      root_synced,
      [&](object& n, const std::vector<bison::key_t>* path, object* owner) {
        if (path)
          out.push_back(visited_node{&n, *path, owner});
      });
  return out;
}

bool path_has_prefix(
    const std::vector<bison::key_t>& path,
    const std::vector<bison::key_t>& prefix) {
  if (prefix.size() > path.size())
    return false;
  for (size_t i = 0; i < prefix.size(); ++i)
    if (path[i].id != prefix[i].id)
      return false;
  return true;
}

bool matches(
    const override_record& r,
    const override_filter& f,
    bool component_record) {
  if (f.path && !path_has_prefix(r.path, *f.path))
    return false;
  if (f.path && f.exact_path && r.path.size() != f.path->size())
    return false;
  if (f.component && r.component.id != f.component->id)
    return false;
  if (f.field && (component_record || r.field.id != f.field->id))
    return false;
  return true;
}

/// @brief Detach @p child from its parent object (evicting it from @p lyr's
///        quad-tree first) and return its owning pointer.
dynamic_ptr detach_child(object& child, layer* lyr) {
  object* parent = parent_of(child);
  if (!parent)
    return dynamic_ptr{nullptr};
  auto entry = child_entry(*parent, child);
  if (!entry)
    return dynamic_ptr{nullptr};
  if (lyr)
    lyr->remove_subtree(child);
  remove_collection_entry(*parent, "children"_key, entry->first);
  return entry->second;
}

/// @brief Move the first-line-of-a-hierarchy records of nested instances to
///        those instances (used by unpack): a record `[r, ...rest]` of @p root
///        becomes `[...rest]` on the nested root owning id `r`.
void move_nested_records(object& root, prefab_instance_component& pic) {
  std::unordered_map<hash_t, object*> nested_roots;
  for (auto& v : owned_nodes(root, pic.synced_nodes()))
    if (v.path.size() == 1 && find_prefab_instance(*v.node))
      nested_roots[v.path[0].id] = v.node;
  for (override_kind kind :
       {override_kind::field,
        override_kind::added_component,
        override_kind::removed_component}) {
    for (const auto& r : pic.records(kind)) {
      if (r.path.size() < 2)
        continue;
      auto it = nested_roots.find(r.path[0].id);
      if (it == nested_roots.end())
        continue;
      override_record moved{
          std::vector<bison::key_t>(r.path.begin() + 1, r.path.end()),
          r.component,
          r.field};
      find_prefab_instance(*it->second)->add_record(kind, moved);
    }
  }
}

/// @brief An id for every node of a prefab tree that was not stored with one
///        (only referenced nodes are).
void assign_missing_object_ids(object& root) {
  for_each_subtree_object(root, [](object& o) {
    if (o.id().id == 0U)
      o["id"_key] = bison::key_t{fresh_id()};
  });
}

/**
 * @brief The in-place sync of section 6.5: bring instance @p inst (whose
 *        root is @p inst_root, owning @p inst_synced) up to date with @p e.
 *
 * Used both for scene instances and, inside expand(), for nested instances
 * in a prefab's own tree. The caller handles quad-tree eviction/rebuild.
 */
void sync_into(object& inst_root, const prefab_manager::expanded& e) {
  auto* pic = find_prefab_instance(inst_root);
  if (!pic)
    return;
  const auto field_recs = pic->records(override_kind::field);
  const auto added_recs = pic->records(override_kind::added_component);
  const auto removed_recs = pic->records(override_kind::removed_component);
  auto has = [](const std::vector<override_record>& recs,
                const std::vector<bison::key_t>& path,
                bison::key_t comp,
                bison::key_t fld) {
    return std::any_of(recs.begin(), recs.end(), [&](const override_record& r) {
      return r.component.id == comp.id && r.field.id == fld.id &&
          path_key(r.path) == path_key(path);
    });
  };

  std::map<std::string, object*> inst_by_path;
  for (auto& v : owned_nodes(inst_root, pic->synced_nodes()))
    inst_by_path[path_key(v.path)] = v.node;

  const auto e_nodes = owned_nodes(*e.root, e.root_nodes);
  std::unordered_map<const object*, object*> e2i{{e.root.get(), &inst_root}};
  std::unordered_set<std::string> e_paths;
  std::vector<std::pair<const visited_node*, object*>> pairs;

  // Pass 1: match by path, move matched nodes whose prefab parent changed,
  // create nodes the prefab gained (pre-order, so parents exist first).
  for (const auto& v : e_nodes) {
    const std::string key = path_key(v.path);
    e_paths.insert(key);
    if (v.node == e.root.get()) {
      pairs.emplace_back(&v, &inst_root);
      continue;
    }
    object* e_parent = parent_of(*v.node);
    auto ip = e_parent ? e2i.find(e_parent) : e2i.end();
    if (ip == e2i.end())
      continue; // parent not mapped (cannot happen for owned nodes)
    object* i_parent = ip->second;
    const auto e_entry = child_entry(*e_parent, *v.node);
    const bison::key_t e_key = e_entry
        ? e_entry->first
        : bison::key_t{v.node->get_as<std::string>("name"_key)};

    if (auto it = inst_by_path.find(key); it != inst_by_path.end()) {
      object* inode = it->second;
      if (parent_of(*inode) != i_parent) {
        dynamic_ptr moved = detach_child(*inode, nullptr);
        if (moved) {
          i_parent->add_child(
              free_child_key(
                  *i_parent, inode->get_as<std::string>("name"_key), e_key),
              moved);
        }
      }
      e2i[v.node] = inode;
      pairs.emplace_back(&v, inode);
    } else {
      auto fresh = std::dynamic_pointer_cast<object>(
          std::shared_ptr<dynamic>(v.node->clone_ptr()));
      (*fresh)["children"_key] = dynamic_ptr{bison::key_t{0U}, {}};
      (*fresh)["id"_key] = bison::key_t{fresh_id()};
      relink_component_owners(*fresh);
      i_parent->add_child(
          free_child_key(
              *i_parent, fresh->get_as<std::string>("name"_key), e_key),
          dynamic_ptr{std::static_pointer_cast<dynamic>(fresh)});
      e2i[v.node] = fresh.get();
      inst_by_path[key] = fresh.get();
      pairs.emplace_back(&v, fresh.get());
    }
  }

  // Pass 2: content of every matched or created node.
  object_id_map to_instance; // prefab tree id -> instance id
  for (const auto& [v, inode] : pairs)
    to_instance[v->node->id().id] = inode->id().id;
  for (const auto& [v, inode] : pairs) {
    const auto& path = v->path;
    object& x = *v->node;
    sync_fields(*inode, x, [&](bison::key_t f) {
      return is_implicit_override(path, bison::key_t{0U}, f) ||
          has(field_recs, path, bison::key_t{0U}, f);
    });
    std::unordered_set<hash_t> e_comps;
    for (const auto& [ck, xc] : components_of(x)) {
      e_comps.insert(ck.id);
      if (ck == kPic && path.empty())
        continue; // the instance's own link
      if (has(added_recs, path, ck, bison::key_t{0U}))
        continue; // the instance's own component wins
      if (has(removed_recs, path, ck, bison::key_t{0U})) {
        if (inode->find_component(ck))
          inode->remove_component(ck);
        continue;
      }
      auto* ic = inode->find_component(ck);
      if (!ic || ck == kPic) {
        // Missing, or a nested root's link: copied whole, never overridden.
        inode->set_component(ck, dynamic_ptr{xc->clone_ptr()});
        continue;
      }
      sync_fields(*ic, *xc, [&](bison::key_t f) {
        return is_implicit_override(path, ck, f) ||
            has(field_recs, path, ck, f);
      });
    }
    for (const auto& [ck, ic] : components_of(*inode)) {
      if (e_comps.count(ck.id))
        continue;
      if ((ck == kPic && path.empty()) ||
          has(added_recs, path, ck, bison::key_t{0U}))
        continue;
      inode->remove_component(ck);
    }
  }

  // Pass 3: remove nodes the prefab no longer has, deepest first, moving
  // objects the instance added under them to the nearest surviving parent.
  std::vector<object*> removed;
  for (auto& v : owned_nodes(inst_root, pic->synced_nodes()))
    if (!e_paths.count(path_key(v.path)))
      removed.push_back(v.node);
  std::unordered_set<const object*> removed_set(removed.begin(), removed.end());
  for (auto it = removed.rbegin(); it != removed.rend(); ++it) {
    object* r = *it;
    object* up = parent_of(*r);
    while (up && removed_set.count(up))
      up = parent_of(*up);
    if (!up)
      continue;
    std::vector<object*> kids;
    if (dynamic* ch = children_of(*r))
      ch->forEachChild<object>([&](bison::key_t, object& c) {
        if (!removed_set.count(&c))
          kids.push_back(&c);
      });
    for (object* k : kids) {
      log_warning(
          kLogScene,
          "prefab: '" + k->get_as<std::string>("name"_key) +
              "' was added under a node its prefab removed; moved to the nearest parent");
      dynamic_ptr moved = detach_child(*k, nullptr);
      if (moved)
        up->add_child(
            free_child_key(
                *up, k->get_as<std::string>("name"_key), bison::key_t{0U}),
            moved);
    }
    detach_child(*r, nullptr);
  }

  // Pass 4: drop records whose target is gone.
  for (override_kind kind :
       {override_kind::field,
        override_kind::added_component,
        override_kind::removed_component}) {
    auto recs = pic->records(kind);
    const size_t before = recs.size();
    std::erase_if(recs, [&](const override_record& r) {
      return !e_paths.count(path_key(r.path));
    });
    if (recs.size() != before) {
      log_warning(
          kLogScene,
          "prefab: dropped override marks whose node left the prefab");
      pic->set_records(kind, recs);
    }
  }

  remap_object_refs(inst_root, to_instance);
  pic->set_synced_nodes(e.root_nodes);
  (*pic)["synced_revision"_key] = e.revision;
  link_parents(inst_root);
}

void collect_outermost(object& node, std::vector<object*>& out) {
  if (auto* pic = find_prefab_instance(node)) {
    out.push_back(&node);
    walk_prefab_subtree(
        node,
        pic->synced_nodes(),
        [&](object& n, const std::vector<bison::key_t>* path, object*) {
          if (!path)
            collect_outermost(
                n, out); // an added object may hold other instances
        });
    return;
  }
  if (dynamic* ch = children_of(node))
    ch->forEachChild<object>(
        [&](bison::key_t, object& c) { collect_outermost(c, out); });
}

layer* find_layer(scene& sc, std::optional<bison::key_t> layer_key) {
  auto* layers = sc.findField<dynamic_ptr>("layers"_key);
  if (!layers || !*layers)
    return nullptr;
  if (layer_key) {
    auto* f = (*layers)->findField<dynamic_ptr>(*layer_key);
    return f && *f ? dynamic_cast<layer*>(f->get()) : nullptr;
  }
  layer* first = nullptr;
  sc.for_each_layer_ordered([&](bison::key_t, layer& l) {
    if (!first)
      first = &l;
  });
  return first;
}

} // namespace

// ── free helpers ─────────────────────────────────────────────────────────────

void assign_missing_prefab_ids(object& root) {
  std::function<void(object&)> visit = [&](object& node) {
    dynamic* ch = children_of(node);
    if (!ch)
      return;
    ch->forEachChild<object>([&](bison::key_t k, object& child) {
      if (pid(child) == 0U) {
        const std::string seed =
            codec_key_name(bison::key_t{pid(node)}) + "/" + codec_key_name(k);
        set_pid(child, hash(seed.c_str()));
      }
      visit(child);
    });
  };
  visit(root);
}

std::vector<object*> outermost_instances(scene& sc) {
  std::vector<object*> out;
  sc.for_each_layer_ordered([&](bison::key_t, layer& l) {
    auto* objects = l.findField<dynamic_ptr>("objects"_key);
    if (objects && *objects)
      (*objects)->forEachChild<object>(
          [&](bison::key_t, object& o) { collect_outermost(o, out); });
  });
  return out;
}

// ── prefab_manager ───────────────────────────────────────────────────────────

prefab_manager_ptr prefab_manager::instantiate(
    std::filesystem::path resource_dir,
    asset_manager_ptr assets,
    scene_manager_ptr scenes,
    event_manager_ptr events) {
  return std::make_shared<prefab_manager>(
      dynamic::instantiate("genie"_key, "__GeniePrefabManager"_key),
      std::move(resource_dir),
      std::move(assets),
      std::move(scenes),
      std::move(events));
}

prefab_manager::prefab_manager(
    dynamic&& base,
    std::filesystem::path resource_dir,
    asset_manager_ptr assets,
    scene_manager_ptr scenes,
    event_manager_ptr events)
    : dynamic(std::move(base)),
      resource_dir_(std::move(resource_dir)),
      assets_(std::move(assets)),
      scenes_(std::move(scenes)),
      events_(std::move(events)) {}

std::filesystem::path prefab_manager::resolve(const std::string& path) const {
  auto resolved = wish::file_service::resolve_path(
      path, resource_dir_, /*allow_absolute=*/false);
  if (resolved.empty())
    throw std::runtime_error(
        "genie::prefab_manager: invalid or out-of-sandbox path: " + path);
  return resolved;
}

std::shared_ptr<prefab_asset> prefab_manager::load_prefab(
    const std::string& path) const {
  if (!assets_)
    throw std::runtime_error("genie::prefab_manager: no asset manager");
  auto a = std::dynamic_pointer_cast<prefab_asset>(
      assets_->load_sync(path, "PrefabAsset"_key));
  if (!a || a->state() != "loaded"_key)
    throw std::runtime_error(
        "genie::prefab_manager: cannot load prefab '" + path + "'");
  return a;
}

prefab_manager::expanded prefab_manager::expand(const std::string& path) const {
  std::vector<std::string> stack;
  return expand_impl(path, stack);
}

prefab_manager::expanded prefab_manager::expand_impl(
    const std::string& path,
    std::vector<std::string>& stack) const {
  if (std::find(stack.begin(), stack.end(), path) != stack.end()) {
    std::string chain;
    for (const auto& p : stack)
      chain += p + " -> ";
    throw std::runtime_error(
        "genie::prefab_manager: cyclic prefab nesting: " + chain + path);
  }
  if (stack.size() >= kMaxNesting)
    throw std::runtime_error(
        "genie::prefab_manager: prefab nesting deeper than 16 at '" + path +
        "'");

  auto asset = load_prefab(path);
  expanded out;
  out.root = asset->root_copy();
  if (!out.root)
    throw std::runtime_error(
        "genie::prefab_manager: prefab '" + path + "' is empty");
  if (out.root->find_component(kPic)) {
    log_warning(
        kLogScene,
        "prefab '" + path +
            "': its root is linked to another prefab (variants are not supported); "
            "ignoring that link");
    out.root->remove_component(kPic);
  }
  assign_missing_prefab_ids(*out.root);
  assign_missing_object_ids(*out.root);

  stack.push_back(path);
  std::string revision = asset->revision();
  // Bring every nested instance directly in this prefab up to date; each
  // one's own nested instances are handled by its expansion.
  std::vector<object*> nested;
  walk_prefab_subtree(
      *out.root,
      all_ids(*out.root),
      [&](object& n, const std::vector<bison::key_t>* p, object* owner) {
        if (p && !p->empty() && owner == out.root.get() &&
            find_prefab_instance(n))
          nested.push_back(&n);
      });
  for (object* n : nested) {
    const std::string inner = find_prefab_instance(*n)->prefab_path();
    expanded inner_e = expand_impl(inner, stack);
    sync_into(*n, inner_e);
    revision += "|" + inner_e.revision;
  }
  stack.pop_back();

  out.revision =
      nested.empty() ? asset->revision() : prefab_content_hash(revision);
  for (auto& v : owned_nodes(*out.root, all_ids(*out.root)))
    if (!v.path.empty() && v.owner == out.root.get())
      out.root_nodes.insert(v.path.back().id);
  return out;
}

void prefab_manager::check_nesting(const std::string& path, object& tree)
    const {
  std::vector<std::string> stack{path};
  for_each_subtree_object(tree, [&](object& o) {
    if (&o == &tree)
      return;
    if (auto* pic = find_prefab_instance(o))
      expand_impl(pic->prefab_path(), stack);
  });
}

std::shared_ptr<object> prefab_manager::make_instance(
    const std::string& path) const {
  expanded e = expand(path);
  std::shared_ptr<object> root = e.root;
  assign_fresh_object_ids(*root);
  // A top-level instance is no node of any other prefab (yet).
  set_pid(*root, 0U);
  auto pic = dynamic::create_instance("genie"_key, kPic);
  (*pic)["prefab"_key] = path;
  root->set_component(kPic, pic);
  auto* link = find_prefab_instance(*root);
  link->set_synced_nodes(e.root_nodes);
  (*link)["synced_revision"_key] = e.revision;
  link_parents(*root);
  return root;
}

std::shared_ptr<object> prefab_manager::instantiate_prefab(
    const std::string& path,
    bison::key_t scene_name,
    std::optional<bison::key_t> layer_key,
    object* parent,
    const std::string& name,
    std::optional<std::array<float, 3>> position) {
  auto sc = scenes_ ? scenes_->find(scene_name) : nullptr;
  if (!sc)
    throw std::runtime_error(
        "genie::prefab_manager: no loaded scene with that name");
  layer* lyr = parent ? nullptr : find_layer(*sc, layer_key);
  if (!parent && !lyr)
    throw std::runtime_error("genie::prefab_manager: no such layer");

  std::shared_ptr<object> root = make_instance(path);
  if (!name.empty())
    (*root)["name"_key] = name;
  if (position) {
    auto* pose = root->find_component("PoseComponent"_key);
    if (!pose) {
      root->set_component(
          "PoseComponent"_key,
          dynamic::create_instance("genie"_key, "PoseComponent"_key));
      pose = root->find_component("PoseComponent"_key);
    }
    (*pose)["position"_key] =
        std::vector<float>{(*position)[0], (*position)[1], (*position)[2]};
  }
  link_parents(*root);

  const std::string base = root->get_as<std::string>("name"_key);
  dynamic_ptr ptr{std::static_pointer_cast<dynamic>(root)};
  if (parent) {
    parent->add_child(free_child_key(*parent, base, bison::key_t{0U}), ptr);
  } else {
    auto* objects = lyr->findField<dynamic_ptr>("objects"_key);
    bison::key_t key{base};
    for (int i = 1;
         objects && *objects && (*objects)->findField<dynamic_ptr>(key);
         ++i)
      key = bison::key_t{base + " (" + std::to_string(i) + ")"};
    lyr->add_object(key, ptr);
  }
  sc->index_subtree(*root);
  return root;
}

std::shared_ptr<prefab_asset> prefab_manager::create_from_object(
    object& obj,
    const std::string& path,
    bool overwrite) {
  if (is_locked_prefab_node(obj))
    throw std::runtime_error(
        "genie::prefab_manager: an object inside a prefab instance cannot become a prefab; "
        "unpack the instance first");
  const auto old_text = read_file(path);
  if (old_text && !overwrite)
    throw std::runtime_error(
        "genie::prefab_manager: '" + path + "' already exists");
  if (find_prefab_instance(obj))
    unpack(obj, false);

  // Every node no nested instance owns becomes a node of the new prefab.
  for_each_subtree_object(obj, [](object& o) {
    if (pid(o) == 0U)
      set_pid(o, fresh_id());
  });
  std::unordered_set<hash_t> mine;
  for (auto& v : owned_nodes(obj, all_ids(obj)))
    if (!v.path.empty() && v.owner == &obj)
      mine.insert(v.path.back().id);

  auto copy = std::dynamic_pointer_cast<object>(
      std::shared_ptr<dynamic>(obj.clone_ptr()));
  // The root's position is where the subtree sits in this scene, not part of
  // the template: the prefab's root is at the origin. The source object
  // keeps its position, which is an implicit override of an instance root
  // (is_implicit_override()).
  if (auto* pose = copy->find_component("PoseComponent"_key))
    (*pose)["position"_key] = std::vector<float>{0.0f, 0.0f, 0.0f};
  write_prefab(path, to_prefab_text(*copy));
  expanded e;
  try {
    e = expand(path);
  } catch (const std::exception&) {
    if (old_text)
      write_prefab(path, *old_text);
    else
      delete_prefab(path);
    throw;
  }

  auto pic = dynamic::create_instance("genie"_key, kPic);
  (*pic)["prefab"_key] = path;
  obj.set_component(kPic, pic);
  auto* link = find_prefab_instance(obj);
  link->set_synced_nodes(mine);
  (*link)["synced_revision"_key] = e.revision;
  return load_prefab(path);
}

void prefab_manager::unpack(object& root, bool completely) {
  auto* pic = find_prefab_instance(root);
  auto loc = locate_prefab_node(root);
  if (!pic || !loc || loc->outermost != &root)
    throw std::runtime_error(
        "genie::prefab_manager: not an outermost prefab instance root");
  move_nested_records(root, *pic);
  std::vector<object*> nested;
  for (auto& v : owned_nodes(root, pic->synced_nodes())) {
    if (v.path.empty() || v.owner != &root)
      continue;
    set_pid(*v.node, 0U);
    if (find_prefab_instance(*v.node))
      nested.push_back(v.node);
  }
  root.remove_component(kPic);
  set_pid(root, 0U);
  if (completely)
    for (object* n : nested)
      unpack(*n, true);
}

bool prefab_manager::sync_instance(object& root, bool force) {
  auto* pic = find_prefab_instance(root);
  if (!pic)
    return false;
  expanded e = expand(pic->prefab_path());
  if (!force && pic->get_as<std::string>("synced_revision"_key) == e.revision)
    return false;
  layer* lyr = layer_of(root);
  if (lyr)
    lyr->remove_subtree(root);
  sync_into(root, e);
  if (lyr) {
    lyr->mark_dirty(root);
    lyr->invalidate_component_index();
  }
  return true;
}

size_t prefab_manager::sync_scene(scene& sc, bool force) {
  size_t count = 0;
  for (object* top : outermost_instances(sc)) {
    try {
      if (sync_instance(*top, force))
        ++count;
    } catch (const std::exception& ex) {
      log_warning(
          kLogScene,
          "prefab instance '" + top->get_as<std::string>("name"_key) +
              "' left as saved: " + ex.what());
    }
  }
  if (count)
    sc.reindex_objects();
  return count;
}

size_t prefab_manager::sync_all(bool force) {
  size_t count = 0;
  if (scenes_)
    scenes_->for_each_scene(
        [&](bison::key_t, scene& sc) { count += sync_scene(sc, force); });
  if (count && events_)
    events_->send("on_editor_scene_changed"_key, bison::key_t{0U}, nullptr);
  return count;
}

std::vector<object*> prefab_manager::find_instances(
    const std::string& path) const {
  std::vector<object*> out;
  if (!scenes_)
    return out;
  scenes_->for_each_scene([&](bison::key_t, scene& sc) {
    sc.for_each_layer_ordered([&](bison::key_t, layer& l) {
      l.for_each_descendant([&](object& o) {
        if (auto* pic = find_prefab_instance(o);
            pic && pic->prefab_path() == path)
          out.push_back(&o);
      });
    });
  });
  return out;
}

scene* prefab_manager::scene_of(const object& obj) const {
  scene* found = nullptr;
  if (!scenes_)
    return nullptr;
  const bison::key_t id = obj.id();
  scenes_->for_each_scene([&](bison::key_t, scene& sc) {
    if (!found && sc.find_object(id) == &obj)
      found = &sc;
  });
  return found;
}

size_t prefab_manager::apply(object& node, const override_filter& filter) {
  auto loc = locate_prefab_node(node);
  if (!loc)
    throw std::runtime_error(
        "genie::prefab_manager: the object is not part of a prefab instance");
  object& inst = *loc->outermost;
  auto* pic = find_prefab_instance(inst);
  const std::string path = pic->prefab_path();
  auto asset = load_prefab(path);
  auto tree = asset->root_copy();
  if (!tree)
    throw std::runtime_error(
        "genie::prefab_manager: prefab '" + path + "' is empty");
  assign_missing_prefab_ids(*tree);
  assign_missing_object_ids(*tree);

  std::map<std::string, object*> target_by_path;
  for (auto& v : owned_nodes(*tree, all_ids(*tree)))
    target_by_path[path_key(v.path)] = v.node;
  std::map<std::string, object*> inst_by_path;
  for (auto& v : owned_nodes(inst, pic->synced_nodes()))
    inst_by_path[path_key(v.path)] = v.node;
  // The nested instance (in the prefab's own tree) a deep path belongs to.
  auto nested_of = [&](const override_record& r)
      -> std::pair<prefab_instance_component*, override_record> {
    if (r.path.size() < 2)
      return {nullptr, r};
    auto it = target_by_path.find(path_key({r.path[0]}));
    if (it == target_by_path.end())
      return {nullptr, r};
    return {
        find_prefab_instance(*it->second),
        override_record{
            std::vector<bison::key_t>(r.path.begin() + 1, r.path.end()),
            r.component,
            r.field}};
  };

  // Snapshot the instance's marks so a refused apply leaves them as they were.
  const std::string saved_lists[3] = {
      pic->get_as<std::string>("overrides"_key),
      pic->get_as<std::string>("added_components"_key),
      pic->get_as<std::string>("removed_components"_key)};
  auto restore_marks = [&] {
    (*pic)["overrides"_key] = saved_lists[0];
    (*pic)["added_components"_key] = saved_lists[1];
    (*pic)["removed_components"_key] = saved_lists[2];
  };

  size_t applied = 0;
  // Field overrides.
  {
    auto recs = pic->records(override_kind::field);
    std::vector<override_record> kept;
    for (const auto& r : recs) {
      if (!matches(r, filter, false)) {
        kept.push_back(r);
        continue;
      }
      auto ti = target_by_path.find(path_key(r.path));
      auto ii = inst_by_path.find(path_key(r.path));
      if (ti == target_by_path.end() || ii == inst_by_path.end())
        continue; // stale mark: drop
      dynamic* src = r.component.id == 0U
          ? static_cast<dynamic*>(ii->second)
          : ii->second->find_component(r.component);
      dynamic* dst = r.component.id == 0U
          ? static_cast<dynamic*>(ti->second)
          : ti->second->find_component(r.component);
      if (!src || !dst)
        continue;
      if (const field* value = src->findField(r.field))
        assign_field(*dst, r.field, *value);
      if (auto [npic, local] = nested_of(r); npic)
        npic->add_record(override_kind::field, local);
      ++applied;
    }
    pic->set_records(override_kind::field, kept);
  }
  // Added / removed components.
  for (override_kind kind :
       {override_kind::added_component, override_kind::removed_component}) {
    auto recs = pic->records(kind);
    std::vector<override_record> kept;
    for (const auto& r : recs) {
      if (!matches(r, filter, true)) {
        kept.push_back(r);
        continue;
      }
      auto ti = target_by_path.find(path_key(r.path));
      auto ii = inst_by_path.find(path_key(r.path));
      if (ti == target_by_path.end() || ii == inst_by_path.end())
        continue;
      if (kind == override_kind::added_component) {
        if (auto* c = ii->second->find_component(r.component))
          ti->second->set_component(r.component, dynamic_ptr{c->clone_ptr()});
      } else {
        ti->second->remove_component(r.component);
      }
      if (auto [npic, local] = nested_of(r); npic) {
        const override_kind opposite = kind == override_kind::added_component
            ? override_kind::removed_component
            : override_kind::added_component;
        if (!npic->remove_record(opposite, local))
          npic->add_record(kind, local);
      }
      ++applied;
    }
    pic->set_records(kind, kept);
  }
  // Added objects (whole subtrees), unless only a component/field is meant.
  if (!filter.component && !filter.field) {
    std::vector<std::pair<object*, object*>>
        added; // (instance parent, added object)
    walk_prefab_subtree(
        inst,
        pic->synced_nodes(),
        [&](object& n, const std::vector<bison::key_t>* p, object*) {
          if (p)
            return;
          object* parent = parent_of(n);
          if (!parent)
            return;
          auto parent_loc = locate_prefab_node(*parent);
          if (!parent_loc || parent_loc->outermost != &inst)
            return;
          if (filter.path && !path_has_prefix(parent_loc->path, *filter.path))
            return;
          added.emplace_back(parent, &n);
        });
    for (auto [iparent, obj] : added) {
      auto parent_loc = locate_prefab_node(*iparent);
      auto ti = target_by_path.find(path_key(parent_loc->path));
      if (ti == target_by_path.end())
        continue;
      for_each_subtree_object(*obj, [](object& o) {
        if (pid(o) == 0U)
          set_pid(o, fresh_id());
      });
      auto entry = child_entry(*iparent, *obj);
      auto copy = std::dynamic_pointer_cast<object>(
          std::shared_ptr<dynamic>(obj->clone_ptr()));
      ti->second->add_child(
          free_child_key(
              *ti->second,
              obj->get_as<std::string>("name"_key),
              entry ? entry->first : bison::key_t{0U}),
          dynamic_ptr{std::static_pointer_cast<dynamic>(copy)});
      ++applied;
    }
  }
  if (applied == 0)
    return 0;
  object_id_map to_tree; // instance id -> prefab tree id
  for (const auto& [node_path, inode] : inst_by_path)
    if (auto it = target_by_path.find(node_path); it != target_by_path.end())
      to_tree[inode->id().id] = it->second->id().id;
  remap_object_refs(*tree, to_tree);

  try {
    check_nesting(path, *tree); // before anything is written
    write_prefab(path, to_prefab_text(*tree));
  } catch (...) {
    restore_marks();
    throw;
  }
  sync_all();
  return applied;
}

size_t prefab_manager::revert(object& node, const override_filter& filter) {
  auto loc = locate_prefab_node(node);
  if (!loc)
    throw std::runtime_error(
        "genie::prefab_manager: the object is not part of a prefab instance");
  object& inst = *loc->outermost;
  auto* pic = find_prefab_instance(inst);
  size_t reverted = 0;
  for (override_kind kind :
       {override_kind::field,
        override_kind::added_component,
        override_kind::removed_component}) {
    auto recs = pic->records(kind);
    const size_t before = recs.size();
    std::erase_if(recs, [&](const override_record& r) {
      return matches(r, filter, kind != override_kind::field);
    });
    reverted += before - recs.size();
    pic->set_records(kind, recs);
  }
  if (!filter.component && !filter.field) {
    std::vector<object*> added;
    walk_prefab_subtree(
        inst,
        pic->synced_nodes(),
        [&](object& n, const std::vector<bison::key_t>* p, object*) {
          if (p)
            return;
          object* parent = parent_of(n);
          auto parent_loc = parent ? locate_prefab_node(*parent) : std::nullopt;
          if (!parent_loc || parent_loc->outermost != &inst)
            return;
          if (filter.path && !path_has_prefix(parent_loc->path, *filter.path))
            return;
          added.push_back(&n);
        });
    layer* lyr = layer_of(inst);
    for (object* a : added)
      detach_child(*a, lyr);
    reverted += added.size();
  }
  sync_instance(inst, /*force=*/true);
  if (scene* sc = scene_of(inst))
    sc->reindex_objects();
  return reverted;
}

std::optional<std::string> prefab_manager::read_file(
    const std::string& path) const {
  auto bytes = vfs::read_all(resolve(path));
  if (!bytes)
    return std::nullopt;
  try {
    return baked::document_text(baked::decode_prefab(
        reinterpret_cast<const uint8_t*>(bytes->data()), bytes->size()));
  } catch (const std::exception& e) {
    log_warning(kLogScene, "prefab '" + path + "': " + e.what());
    return std::nullopt;
  }
}

void prefab_manager::write_prefab(
    const std::string& path,
    const std::string& text) {
  std::vector<uint8_t> bytes;
  try {
    bytes = baked::encode_prefab(baked::prefab_document_from_text(text));
  } catch (const std::exception& e) {
    throw std::runtime_error(
        "genie::prefab_manager: written prefab is invalid: " + path + ": " +
        e.what());
  }
  const auto resolved = resolve(path);
  std::error_code ec;
  std::filesystem::create_directories(resolved.parent_path(), ec);
  std::string error;
  if (!baked::write_file(resolved, bytes, error))
    throw std::runtime_error("genie::prefab_manager: " + error);
#ifndef GENIE_PLAYER_ONLY
  // The project's source is the JSON; the baked file above is what the
  // "prefab" toolchain would write from it (spec/40_binary_baked_assets).
  if (assets_ && !assets_->source_dir().empty() &&
      !toolchains::save_prefab_source(assets_->sources(), path, text, error))
    log_error(kLogAssets, error);
#endif // GENIE_PLAYER_ONLY
  auto a = std::dynamic_pointer_cast<prefab_asset>(
      assets_->load_sync(path, "PrefabAsset"_key));
  if (a) {
    auto lk = a->write_lock();
    if (!a->set_baked(std::string(bytes.begin(), bytes.end())))
      throw std::runtime_error(
          "genie::prefab_manager: written prefab is invalid: " + path);
    (*a)["state"_key] = "loaded"_key;
  }
}

void prefab_manager::delete_prefab(const std::string& path) {
  std::error_code ec;
  std::filesystem::remove(resolve(path), ec);
#ifndef GENIE_PLAYER_ONLY
  // The JSON source and its meta too, or the next rebake restores the file.
  if (assets_)
    toolchains::delete_prefab_source(assets_->sources(), path);
#endif // GENIE_PLAYER_ONLY
  if (assets_)
    assets_->unload(path, "PrefabAsset"_key);
}

// ── registration ─────────────────────────────────────────────────────────────

namespace {

object* object_param(const dynamic& p, bison::key_t key) {
  auto ptr = resolve_ref_param(p, key);
  auto* o = dynamic_cast<object*>(ptr.get());
  if (!o)
    throw std::runtime_error("genie::prefab_manager: missing object parameter");
  return o;
}

std::vector<bison::key_t> path_param(const dynamic& p) {
  std::vector<bison::key_t> out;
  if (auto* s = p.findField<std::string>("path"_key)) {
    std::istringstream in(*s);
    std::string tok;
    while (std::getline(in, tok, '/'))
      if (!tok.empty() && tok != ".")
        out.push_back(codec_parse_key(tok));
  }
  return out;
}

override_filter filter_param(const dynamic& p) {
  override_filter f;
  if (p.findField("path"_key))
    f.path = path_param(p);
  if (p.findField("component"_key))
    f.component = key_param(p, "component"_key);
  if (p.findField("field"_key))
    f.field = key_param(p, "field"_key);
  return f;
}

} // namespace

void register_prefab_manager() {
  auto proto = dynamic_ptr{"__GeniePrefabManager"_rkey, {}};
  proto->addMethod(
      "instantiate"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            auto& mgr = static_cast<prefab_manager&>(self);
            object* parent = nullptr;
            if (p.findField("parent"_key))
              parent = object_param(p, "parent"_key);
            std::optional<bison::key_t> layer_key;
            if (p.findField("layer"_key))
              layer_key = key_param(p, "layer"_key);
            std::optional<std::array<float, 3>> pos;
            if (auto* v = p.findField<std::vector<float>>("position"_key);
                v && v->size() >= 2)
              pos = std::array<float, 3>{(*v)[0], (*v)[1], v->size() >= 3 ? (*v)[2] : 0.0f};
            const bison::key_t scene_name = key_param(p, "scene"_key);
            auto obj = mgr.instantiate_prefab(
                p.get_as<std::string>("prefab"_key),
                scene_name,
                layer_key,
                parent,
                p.get_as<std::string>("name"_key, std::string{}),
                pos);
            dynamic result;
            set_ref_result(
                result,
                "object"_key,
                dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
            result["id"_key] = obj->id();
            return result;
          },
          attr<DisplayName>("instantiate"),
          attr<Description>(
              "Create a linked instance of a prefab in a loaded scene. Params: \"prefab\" (string "
              "path), \"scene\" (key_t), optional \"layer\" (key_t), \"parent\" (object), \"name\" "
              "(string), \"position\" ([x, y] or [x, y, z]). Returns \"object\" (the new root) and \"id\".")});
  proto->addMethod(
      "create_from_object"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            auto& mgr = static_cast<prefab_manager&>(self);
            auto a = mgr.create_from_object(
                *object_param(p, "object"_key),
                p.get_as<std::string>("prefab"_key),
                p.get_as<bool>("overwrite"_key, false));
            dynamic result;
            set_ref_result(
                result,
                "asset"_key,
                dynamic_ptr{std::static_pointer_cast<dynamic>(a)});
            return result;
          },
          attr<DisplayName>("create_from_object"),
          attr<Description>(
              "Save an object's subtree as a .prefab and link the object to it. Params: \"object\" "
              "(object), \"prefab\" (string path), optional \"overwrite\" (bool). Returns \"asset\".")});
  proto->addMethod(
      "apply"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            result["count"_key] =
                static_cast<int32_t>(static_cast<prefab_manager&>(self).apply(
                    *object_param(p, "object"_key), filter_param(p)));
            return result;
          },
          attr<DisplayName>("apply"),
          attr<Description>(
              "Write an instance's overrides into its prefab and update every instance. Params: "
              "\"object\" (any object of the instance), optional \"path\" (string, node ids joined "
              "by '/'), \"component\" (key_t), \"field\" (key_t). Returns \"count\".")});
  proto->addMethod(
      "revert"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            result["count"_key] =
                static_cast<int32_t>(static_cast<prefab_manager&>(self).revert(
                    *object_param(p, "object"_key), filter_param(p)));
            return result;
          },
          attr<DisplayName>("revert"),
          attr<Description>(
              "Drop an instance's overrides and restore the prefab's values. Same params as apply. "
              "Returns \"count\".")});
  proto->addMethod(
      "unpack"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<prefab_manager&>(self).unpack(
                *object_param(p, "object"_key),
                p.get_as<bool>("completely"_key, false));
            return dynamic{};
          },
          attr<DisplayName>("unpack"),
          attr<Description>(
              "Break an outermost instance's link to its prefab, keeping its objects and values. "
              "Params: \"object\" (the instance root), optional \"completely\" (bool).")});
  proto->addMethod(
      "sync_all"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            result["count"_key] = static_cast<int32_t>(
                static_cast<prefab_manager&>(self).sync_all(
                    p.get_as<bool>("force"_key, false)));
            return result;
          },
          attr<DisplayName>("sync_all"),
          attr<Description>(
              "Bring every out-of-date instance in every loaded scene up to date with its prefab. "
              "Optional \"force\" (bool). Returns \"count\".")});
  proto->addMethod(
      "overrides"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            object* o = object_param(p, "object"_key);
            auto loc = locate_prefab_node(*o);
            dynamic result;
            if (!loc)
              return result;
            auto* pic = find_prefab_instance(*loc->outermost);
            result["prefab"_key] = pic->prefab_path();
            result["overrides"_key] = pic->get_as<std::string>("overrides"_key);
            result["added_components"_key] =
                pic->get_as<std::string>("added_components"_key);
            result["removed_components"_key] =
                pic->get_as<std::string>("removed_components"_key);
            std::string path;
            for (const auto& k : loc->path)
              path += (path.empty() ? "" : "/") + codec_key_name(k);
            result["path"_key] = path;
            result["root"_key] = loc->outermost->id();
            (void)self;
            return result;
          },
          attr<DisplayName>("overrides"),
          attr<Description>(
              "Prefab link of an object: \"prefab\", \"root\" (outermost instance id), \"path\" (the "
              "object's node path), and the instance's \"overrides\"/\"added_components\"/"
              "\"removed_components\" record lists. Empty if the object is not in an instance.")});
  proto->addMethod(
      "find_instances"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            auto found = static_cast<prefab_manager&>(self).find_instances(
                p.get_as<std::string>("prefab"_key));
            std::vector<int32_t> ids;
            for (object* o : found)
              ids.push_back(static_cast<int32_t>(o->id().id));
            dynamic result;
            result["ids"_key] = ids;
            return result;
          },
          attr<DisplayName>("find_instances"),
          attr<Description>(
              "Object ids (as int32 hashes) of every loaded instance root of a prefab. Params: "
              "\"prefab\" (string path). Returns \"ids\".")});
  dynamic::addClass("genie"_key, std::move(proto));
}

} // namespace bdg::genie
