// MIT License © 2026 Binary Dice Games
/// @file animatable.cpp
#include "src/animation/animatable.hpp"

#include "src/assets/asset_ref.hpp"
#include "src/scene/object_path.hpp"
#include "src/scene/component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scripting/script_attributes.hpp"

#include <algorithm>
#include <map>
#include <mutex>
#include <unordered_set>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

dynamic_ptr class_prototype(key_t ns, key_t klass) {
  auto registry = dynamic::getRegistry().rlock();
  auto ns_it = registry->find(ns);
  if (ns_it == registry->end())
    return {};
  auto it = ns_it->second.find(klass);
  return it != ns_it->second.end() ? it->second : dynamic_ptr{};
}

/// @brief @p target's class prototypes, most derived first.
std::vector<dynamic_ptr> class_chain(const dynamic& target) {
  std::vector<dynamic_ptr> chain;
  const key_t ns = target.as<key_t>(dynamic::NAMESPACE);
  for (key_t cur = target.as<key_t>(dynamic::CLASS); cur.id != 0U;) {
    auto proto = class_prototype(ns, cur);
    if (!proto)
      break;
    chain.push_back(proto);
    cur = proto->as<key_t>(dynamic::PARENT);
  }
  return chain;
}

bool shown_in_inspector(const field& f) {
  if (f.findAttribute<NotAnimatable>() || f.findAttribute<Obsolete>() || f.findAttribute<ScriptReadOnly>())
    return false;
  // Hidden fields the Inspector still edits: asset drop slots and opted-in
  // custom rows.
  return !f.findAttribute<Hidden>() || f.findAttribute<AssetRef>() || f.findAttribute<ObjectPath>() || f.findAttribute<Animatable>();
}

} // namespace

std::optional<anim_type> anim_type_of(const field& value) {
  if (value.is<float>())
    return anim_type::Float;
  if (value.is<int32_t>())
    return value.findAttribute<Enum>() || value.findAttribute<EnumFlags>() ? anim_type::Key : anim_type::Int;
  if (value.is<std::vector<float>>())
    return anim_type::Vector;
  if (value.is<bool>())
    return anim_type::Bool;
  if (value.is<std::string>())
    return anim_type::String;
  if (value.is<key_t>())
    return anim_type::Key;
  return std::nullopt;
}

std::vector<animatable_field> animatable_fields(const dynamic& target) {
  const auto chain = class_chain(target);
  for (const auto& proto : chain)
    if ((*proto)[dynamic::CLASS].findAttribute<NotAnimatable>() ||
        (*proto)[dynamic::CLASS].findAttribute<Hidden>())
      return {};

  std::vector<std::pair<int32_t, animatable_field>> found;
  std::unordered_set<hash_t> seen;
  for (const auto& proto : chain) {
    proto->forEach([&](key_t key, const field& f) {
      if (key == dynamic::CLASS || key == dynamic::PARENT || key == dynamic::NAMESPACE)
        return;
      if (!seen.insert(key.id).second || !shown_in_inspector(f))
        return;
      if (auto type = anim_type_of(f)) {
        const auto* order = f.findAttribute<Order>();
        found.push_back({order ? order->priority() : 0, animatable_field{key, *type, &f}});
      }
    });
  }
  std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
  std::vector<animatable_field> out;
  out.reserve(found.size());
  for (auto& [order, f] : found)
    out.push_back(f);
  return out;
}

std::optional<animatable_field> find_animatable_field(const dynamic& target, key_t key) {
  // Binding asks every frame: keep each class's list. Prototypes live as long
  // as the registry, so the cached field pointers stay valid.
  static std::mutex mutex;
  static std::map<std::pair<hash_t, hash_t>, std::vector<animatable_field>> cache;
  std::lock_guard lock(mutex);
  const std::pair<hash_t, hash_t> id{
      target.as<key_t>(dynamic::NAMESPACE).id, target.as<key_t>(dynamic::CLASS).id};
  auto it = cache.find(id);
  if (it == cache.end())
    it = cache.emplace(id, animatable_fields(target)).first;
  for (const auto& f : it->second)
    if (f.key == key)
      return f;
  return std::nullopt;
}

bool write_animated_field(object& obj, component* comp, key_t key, const field& value) {
  dynamic& target = comp ? static_cast<dynamic&>(*comp) : static_cast<dynamic&>(obj);
  const auto info = find_animatable_field(target, key);
  if (!info)
    return false;

  std::string setter;
  if (const auto* s = info->proto->findAttribute<ScriptSetter>())
    setter = s->method();
  else if (const auto* ref = info->proto->findAttribute<AssetRef>())
    setter = ref->setter();

  const method* m = setter.empty() ? nullptr : target.findMethod(key_t{setter});
  if (m) {
    std::vector<std::string> args;
    if (const auto* names = m->findAttribute<ScriptArgs>()) {
      for (const std::string& entry : names->names())
        args.push_back(entry.substr(0, entry.find(':')));
    } else if (info->proto->findAttribute<AssetRef>()) {
      args.push_back("name");
    }
    dynamic params;
    if (value.is<std::vector<float>>() && args.size() > 1) {
      const auto v = value.get_as<std::vector<float>>();
      for (size_t i = 0; i < args.size() && i < v.size(); ++i)
        params[key_t{args[i]}] = v[i];
    } else if (args.size() == 1) {
      static_cast<field_base&>(params[key_t{args[0]}]) = static_cast<const field_base&>(value);
    } else {
      m = nullptr;
    }
    if (m)
      target.call(key_t{setter}, params);
  }
  if (!m)
    static_cast<field_base&>(target[key]) = static_cast<const field_base&>(value);

  auto ud = std::dynamic_pointer_cast<object_parent>(obj.getUserdata());
  if (ud && ud->owning_layer)
    ud->owning_layer->mark_dirty(obj);
  return true;
}

} // namespace bdg::genie
