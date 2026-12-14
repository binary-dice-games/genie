// MIT License © 2026 Binary Dice Games
/// @file network_component.cpp
/// @brief NetworkComponent registration and replicated-field resolution
///        (spec/39_networking/DESIGN.md sections 7 and 8.1).
#include "src/scene/network_component.hpp"
#include "src/animation/animatable.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/net/net_attributes.hpp"
#include "src/scene/object.hpp"
#include "src/scripting/script_attributes.hpp"

#include <algorithm>
#include <map>
#include <mutex>
#include <stdexcept>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

std::vector<std::string> split_classes(const std::string& text) {
  std::vector<std::string> out;
  size_t start = 0;
  while (start <= text.size()) {
    size_t comma = text.find(',', start);
    if (comma == std::string::npos)
      comma = text.size();
    std::string item = text.substr(start, comma - start);
    const auto first = item.find_first_not_of(" \t");
    const auto last = item.find_last_not_of(" \t");
    if (first != std::string::npos)
      out.push_back(item.substr(first, last - first + 1));
    start = comma + 1;
  }
  return out;
}

/// Calls @p fn on @p klass's prototype and each parent's, in "genie".
template <typename Fn>
void for_each_proto(key_t klass, Fn&& fn) {
  auto lp = dynamic::getRegistry().rlock();
  auto ns_it = lp->find("genie"_key);
  if (ns_it == lp->end())
    return;
  const auto& col = ns_it->second;
  for (int guard = 0; guard < 64 && klass.id != 0; ++guard) {
    auto it = col.find(klass);
    if (it == col.end() || !it->second)
      return;
    fn(*it->second);
    key_t parent = it->second->get_as<key_t>(key_t{dynamic::PARENT}, key_t{0U});
    if (parent.id == klass.id)
      return;
    klass = parent;
  }
}

bool reserved_key(key_t key) {
  if (key.id == dynamic::CLASS || key.id == dynamic::PARENT || key.id == dynamic::NAMESPACE)
    return true;
  if (auto s = lookup_registered_key_name(key.id))
    return s->size() >= 2 && (*s)[0] == '_' && (*s)[1] == '_';
  return false;
}

using field_cache = std::map<std::pair<uint32_t, bool>, std::vector<replicated_field_ref>>;
synchronized<field_cache>& class_cache() {
  static synchronized<field_cache> cache;
  return cache;
}

std::vector<replicated_field_ref> collect(key_t klass, bool all_serialized) {
  {
    auto lk = class_cache().rlock();
    auto it = lk->find({klass.id, all_serialized});
    if (it != lk->end())
      return it->second;
  }
  std::vector<replicated_field_ref> out;
  std::vector<uint32_t> seen;
  for_each_proto(klass, [&](const dynamic& proto) {
    proto.forEach([&](key_t key, const field& f) {
      if (reserved_key(key) || std::find(seen.begin(), seen.end(), key.id) != seen.end())
        return;
      seen.push_back(key.id);
      const bool interpolated = f.findAttribute<Interpolated>() != nullptr;
      if (all_serialized) {
        if (f.is<dynamic_ptr>())
          return; // structural: collections, nested objects
      } else if (!is_replicated_field(f)) {
        return;
      }
      out.push_back(replicated_field_ref{key_t{0U}, key, interpolated});
    });
  });
  std::sort(out.begin(), out.end(),
      [](const replicated_field_ref& a, const replicated_field_ref& b) { return a.field.id < b.field.id; });
  class_cache().wlock()->emplace(std::make_pair(klass.id, all_serialized), out);
  return out;
}

} // namespace

// ── network_component ──────────────────────────────────────────────────────

bool network_component::owner_authority() const {
  return get_as<key_t>("authority"_key, "Server"_key).id == "Owner"_key.id;
}

bool network_component::predicted() const {
  return get_as<key_t>("authority"_key, "Server"_key).id == "Predicted"_key.id;
}

int32_t network_component::owner() const {
  return get_as<int32_t>("owner"_key, 0);
}

void network_component::set_owner(int32_t peer) {
  (*this)["owner"_key] = peer;
}

genie::net_id network_component::id() const {
  const field* f = findField("net_id"_key);
  if (!f || !f->is<std::vector<int32_t>>())
    return {};
  const auto& v = f->as<std::vector<int32_t>>();
  if (v.size() < 2)
    return {};
  return {static_cast<uint32_t>(v[0]), static_cast<uint32_t>(v[1])};
}

void network_component::set_id(const genie::net_id& id) {
  (*this)["net_id"_key] = std::vector<int32_t>{static_cast<int32_t>(id.origin), static_cast<int32_t>(id.serial)};
}

bool network_component::interpolate() const {
  return get_as<bool>("interpolate"_key, true);
}

bool network_component::transfer_to_host_on_leave() const {
  return get_as<key_t>("on_owner_leave"_key, "Destroy"_key).id == "TransferToHost"_key.id;
}

std::vector<std::string> network_component::include_classes() const {
  return split_classes(get_as<std::string>("include"_key, std::string{}));
}

std::vector<std::string> network_component::exclude_classes() const {
  return split_classes(get_as<std::string>("exclude"_key, std::string{}));
}

object* network_component::owning_object() const {
  if (object_)
    return object_;
  auto ud = std::dynamic_pointer_cast<component_owner>(getUserdata());
  return ud ? ud->owner : nullptr;
}

// ── Field resolution ───────────────────────────────────────────────────────

std::vector<replicated_field_ref> class_replicated_fields(key_t klass) {
  return collect(klass, false);
}

std::vector<replicated_field_ref> class_serialized_fields(key_t klass) {
  return collect(klass, true);
}

std::vector<replicated_field_ref> replicated_fields(const object& obj) {
  std::vector<replicated_field_ref> out;
  auto* net = dynamic_cast<network_component*>(obj.find_component("NetworkComponent"_key));
  if (!net)
    return out;
  out = class_replicated_fields(obj.get_as<key_t>(key_t{dynamic::CLASS}, "Object"_key));
  std::vector<uint32_t> include;
  std::vector<uint32_t> exclude;
  for (const auto& name : net->include_classes())
    include.push_back(key_t{name}.id);
  for (const auto& name : net->exclude_classes())
    exclude.push_back(key_t{name}.id);
  const field* comps = obj.findField("components"_key);
  if (!comps || !comps->is<dynamic_ptr>() || !comps->as<dynamic_ptr>())
    return out;
  comps->as<dynamic_ptr>()->forEach([&](key_t comp_key, const field& f) {
    if (!f.is<dynamic_ptr>() || !f.as<dynamic_ptr>())
      return;
    const key_t klass = f.as<dynamic_ptr>()->get_as<key_t>(key_t{dynamic::CLASS}, comp_key);
    if (klass == "NetworkComponent"_key || klass == "ScriptComponent"_key)
      return;
    if (std::find(exclude.begin(), exclude.end(), klass.id) != exclude.end())
      return;
    const bool included = std::find(include.begin(), include.end(), klass.id) != include.end();
    std::vector<replicated_field_ref> fields = class_replicated_fields(klass);
    if (included) {
      // Every serialized field, keeping Interpolated flags from the class.
      auto all = class_serialized_fields(klass);
      for (auto& ref : all)
        for (const auto& r : fields)
          if (r.field == ref.field)
            ref.interpolated = r.interpolated;
      fields = std::move(all);
    }
    for (auto ref : fields) {
      ref.component = comp_key;
      out.push_back(ref);
    }
  });
  return out;
}

void check_net_attributes(key_t ns) {
  auto lp = dynamic::getRegistry().rlock();
  auto ns_it = lp->find(ns);
  if (ns_it == lp->end())
    return;
  for (const auto& [klass, proto] : ns_it->second) {
    if (!proto)
      continue;
    proto->forEach([&](key_t key, const field& f) {
      if (f.findAttribute<Interpolated>() == nullptr)
        return;
      if (f.is<float>() || f.is<std::vector<float>>())
        return;
      auto cls = lookup_registered_key_name(klass.id);
      auto fld = lookup_registered_key_name(key.id);
      throw std::invalid_argument("Interpolated is only allowed on float and float vector fields: " +
                                  (cls ? *cls : std::to_string(klass.id)) + "." +
                                  (fld ? *fld : std::to_string(key.id)));
    });
  }
}

// ── Registration ───────────────────────────────────────────────────────────

void register_network_component() {
  auto proto = dynamic_ptr{"NetworkComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("network"));
  proto->addField("authority"_rkey,
      field{"Server"_rkey, attr<DisplayName>("Authority"),
          attr<Description>("Who decides this object's replicated values: Server (the host), Owner (the app "
                            "that spawned it, or was given ownership) or Predicted (the host, while the owner "
                            "simulates ahead of it from its own input)."),
          attr<Enum>(Enum::table{{"Server", 0}, {"Owner", 1}, {"Predicted", 2}}), attr<Category>("Network"),
          attr<Order>(0)});
  proto->addField("owner"_rkey,
      field{int32_t{0}, attr<DisplayName>("Owner"),
          attr<Description>("Owner peer id (0 = the host). Set by the network manager at spawn or "
                            "ownership transfer."),
          attr<Category>("Network"), attr<Order>(1), attr<ScriptReadOnly>()});
  proto->addField("net_id"_rkey,
      field{std::vector<int32_t>{0, 0}, attr<DisplayName>("Net Id"),
          attr<Description>("Network-wide identity (origin peer, serial). Set by the network manager."),
          attr<Category>("Network"), attr<Order>(2), attr<ScriptReadOnly>()});
  proto->addField("include"_rkey,
      field{std::string{}, attr<DisplayName>("Include"),
          attr<Description>("Comma-separated component classes to replicate in addition to their defaults "
                            "(every serialized field of a class that marks none)."),
          attr<Category>("Network"), attr<Order>(3)});
  proto->addField("exclude"_rkey,
      field{std::string{}, attr<DisplayName>("Exclude"),
          attr<Description>("Comma-separated component classes not to replicate."), attr<Category>("Network"),
          attr<Order>(4)});
  proto->addField("interpolate"_rkey,
      field{true, attr<DisplayName>("Interpolate"),
          attr<Description>("Show remote motion smoothly (interpolate Interpolated fields such as the pose)."),
          attr<Category>("Network"), attr<Order>(5)});
  proto->addField("on_owner_leave"_rkey,
      field{"Destroy"_rkey, attr<DisplayName>("On Owner Leave"),
          attr<Description>("What happens to an Owner-authority object when its owner disconnects."),
          attr<Enum>(Enum::table{{"Destroy", 0}, {"TransferToHost", 1}}), attr<Category>("Network"),
          attr<Order>(6)});
  proto->addMethod("is_authority"_rkey,
      method{[](dynamic& self, const dynamic&) -> dynamic {
               auto& nc = static_cast<network_component&>(self);
               auto h = nc.host();
               object* obj = nc.owning_object();
               dynamic out;
               out["value"_key] = (h && obj) ? h->component_is_authority(*obj) : true;
               return out;
             },
          attr<DisplayName>("is_authority"),
          attr<Description>("True when this app decides the object's replicated values.")});
  proto->addMethod("is_owner"_rkey,
      method{[](dynamic& self, const dynamic&) -> dynamic {
               auto& nc = static_cast<network_component&>(self);
               auto h = nc.host();
               object* obj = nc.owning_object();
               dynamic out;
               out["value"_key] = (h && obj) ? h->component_is_owner(*obj) : true;
               return out;
             },
          attr<DisplayName>("is_owner"), attr<Description>("True when this app owns the object.")});
  proto->addMethod("request_ownership"_rkey,
      method{[](dynamic& self, const dynamic&) -> dynamic {
               auto& nc = static_cast<network_component&>(self);
               if (auto h = nc.host())
                 if (object* obj = nc.owning_object())
                   h->component_request_ownership(*obj);
               return dynamic{};
             },
          attr<DisplayName>("request_ownership"),
          attr<Description>("Ask the host to make this app the owner (DESIGN 10.3).")});
  (*proto)[dynamic::CLASS].addAttribute(attr<NotAnimatable>());
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Network"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Network"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("component"), 20));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Replicates this object over a network session: its replicated fields, spawn and "
                        "destroy (spec/39_networking)."));
  dynamic::addClass("genie"_key, std::move(proto), "Component"_key,
      dynamic::make_factory<network_component>("genie"_key, "NetworkComponent"_key));
}

} // namespace bdg::genie
