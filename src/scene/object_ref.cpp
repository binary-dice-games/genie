// MIT License © 2026 Binary Dice Games
/// @file object_ref.cpp
/// @brief Implementation of the object reference helpers.
#include "src/scene/object_ref.hpp"
#include "src/scene/field_codec.hpp"
#include "src/scene/object.hpp"
#include "src/scene/prefab_codec.hpp"

#include "src/rmi/shared/ids.hpp"

#include <vector>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

/// Calls fn(component, key, value) for every set ObjectRef field of @p obj.
template <typename F>
void for_each_ref(object& obj, F&& fn) {
  auto* comps = obj.findField<dynamic_ptr>("components"_key);
  if (!comps || !*comps)
    return;
  (*comps)->forEach([&](bison::key_t, const field& f) {
    if (!f.is<dynamic_ptr>() || !f.as<dynamic_ptr>())
      return;
    dynamic& comp = *f.as<dynamic_ptr>();
    const auto klass = comp.get_as<bison::key_t>(dynamic::CLASS, bison::key_t{0U});
    std::vector<std::pair<bison::key_t, bison::key_t>> refs;
    comp.forEach([&](bison::key_t k, const field& value) {
      if (!value.is<bison::key_t>() || value.as<bison::key_t>().id == 0U)
        return;
      const field* proto = class_field_proto(klass, k);
      if (proto && proto->findAttribute<ObjectRef>())
        refs.emplace_back(k, value.as<bison::key_t>());
    });
    for (const auto& [k, id] : refs)
      fn(comp, k, id);
  });
}

} // namespace

void remap_object_refs(object& root, const object_id_map& ids) {
  if (ids.empty())
    return;
  for_each_subtree_object(root, [&](object& o) {
    for_each_ref(o, [&](dynamic& comp, bison::key_t k, bison::key_t id) {
      if (auto it = ids.find(id.id); it != ids.end())
        comp[k] = bison::key_t{it->second};
    });
  });
}

void assign_fresh_object_ids(object& root) {
  object_id_map ids;
  for_each_subtree_object(root, [&](object& o) {
    const bison::key_t fresh = rmi::shared::generate_id();
    if (o.id().id != 0U)
      ids[o.id().id] = fresh.id;
    o["id"_key] = fresh;
  });
  remap_object_refs(root, ids);
}

std::unordered_set<hash_t> referenced_object_ids(const object& root) {
  std::unordered_set<hash_t> out;
  for_each_subtree_object(const_cast<object&>(root), [&](object& o) {
    for_each_ref(o, [&](dynamic&, bison::key_t, bison::key_t id) { out.insert(id.id); });
  });
  return out;
}

} // namespace bdg::genie
