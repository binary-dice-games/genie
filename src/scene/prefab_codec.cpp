// MIT License © 2026 Binary Dice Games
/// @file prefab_codec.cpp
/// @brief Implementation of the object subtree <-> prefab JSON codec.
#include "src/scene/prefab_codec.hpp"
#include "src/scene/scene_migrate.hpp"
#include "src/logging/genie_log.hpp"
#include "src/scene/object_ref.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;

std::string child_key_name(bison::key_t key, const std::string& name);

namespace {

const bison::key_t kNs{"genie"};

bool is_structural(bison::key_t k) {
  return k == dynamic::CLASS || k == dynamic::PARENT ||
      k == dynamic::NAMESPACE || k == "components"_key || k == "children"_key ||
      k == "id"_key;
}

bison::key_t class_of(const dynamic& d) {
  return d.get_as<bison::key_t>(dynamic::CLASS, bison::key_t{0U});
}

json fields_json(const dynamic& d, bison::key_t klass) {
  json out = json::object();
  d.forEach([&](bison::key_t k, const field& f) {
    if (is_structural(k))
      return;
    out[codec_key_name(k)] = field_to_value(f, class_field_proto(klass, k));
  });
  return out;
}

void read_fields(dynamic& d, bison::key_t klass, const json& node) {
  auto it = node.find("fields");
  if (it == node.end())
    return;
  if (!it->is_object())
    throw std::runtime_error("prefab: \"fields\" must be an object");
  for (const auto& [name, value] : it->items()) {
    const bison::key_t k = codec_parse_key(name);
    if (is_structural(k))
      continue;
    d[k] = value_to_field(value, class_field_proto(klass, k));
  }
}

json object_json(const object& obj, const node_options& options) {
  const bison::key_t klass = class_of(obj);
  json node = json::object();
  node["class"] = codec_key_name(klass.id != 0U ? klass : "Object"_key);
  node["fields"] = fields_json(obj, klass);
  if (const auto id = obj.id();
      id.id != 0U && (options.all_ids || options.referenced.count(id.id)))
    node["id"] = codec_key_name(id);
  // "prefab_node" is promoted to the "node" key for readability.
  if (node["fields"].contains("prefab_node")) {
    node["node"] = node["fields"]["prefab_node"];
    node["fields"].erase("prefab_node");
  }

  json comps = json::array();
  if (auto* cf = obj.findField<dynamic_ptr>("components"_key); cf && *cf) {
    std::vector<std::pair<std::string, json>> sorted;
    (*cf)->forEach([&](bison::key_t key, const field& f) {
      if (!f.is<dynamic_ptr>() || !f.as<dynamic_ptr>())
        return;
      const dynamic& comp = *f.as<dynamic_ptr>();
      const bison::key_t ck = class_of(comp);
      json c = json::object();
      c["class"] = codec_key_name(ck);
      if (key.id != ck.id)
        c["key"] = codec_key_name(key);
      c["fields"] = fields_json(comp, ck);
      sorted.emplace_back(codec_key_name(key), std::move(c));
    });
    std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) {
      return a.first < b.first;
    });
    for (auto& [n, c] : sorted)
      comps.push_back(std::move(c));
  }
  node["components"] = std::move(comps);

  json children = json::array();
  if (auto* ch = obj.findField<dynamic_ptr>("children"_key); ch && *ch) {
    struct entry {
      int32_t order;
      std::string key;
      json value;
    };
    std::vector<entry> sorted;
    (*ch)->forEachChild<object>([&](bison::key_t key, object& child) {
      json c = object_json(child, options);
      c["key"] = child_key_name(key, child.get_as<std::string>("name"_key, std::string{}));
      sorted.push_back(
          {child.get_as<int32_t>("sibling_order"_key, 0),
           codec_key_name(key),
           std::move(c)});
    });
    std::sort(sorted.begin(), sorted.end(), [](const entry& a, const entry& b) {
      return a.order != b.order ? a.order < b.order : a.key < b.key;
    });
    for (auto& e : sorted)
      children.push_back(std::move(e.value));
  }
  node["children"] = std::move(children);
  return node;
}

std::shared_ptr<object> read_object(
    const json& node,
    const node_options& options) {
  if (!node.is_object())
    throw std::runtime_error("prefab: an object node must be a JSON object");
  bison::key_t klass =
      codec_parse_key(node.value("class", std::string{"Object"}));
  std::shared_ptr<object> obj;
  if (auto inst = dynamic::create_instance(kNs, klass))
    obj = std::dynamic_pointer_cast<object>(std::shared_ptr<dynamic>(inst));
  if (!obj) {
    log_warning(
        kLogScene,
        "prefab: unknown object class '" + codec_key_name(klass) +
            "', using Object");
    klass = "Object"_key;
    obj = dynamic::instantiate<object>(kNs, klass);
  }
  read_fields(*obj, klass, node);
  if (auto n = node.find("node"); n != node.end())
    (*obj)["prefab_node"_key] =
        value_to_field(*n, class_field_proto(klass, "prefab_node"_key));
  bison::key_t id{0U};
  if (auto it = node.find("id"); it != node.end())
    id = codec_parse_key(it->get<std::string>());
  (*obj)["id"_key] = id;

  if (auto cs = node.find("components"); cs != node.end() && cs->is_array()) {
    for (const auto& c : *cs) {
      const bison::key_t ck = codec_parse_key(c.value("class", std::string{}));
      auto inst = dynamic::create_instance(kNs, ck);
      // Not every unregistered class comes back null, so check that the
      // class really exists.
      const bool known = inst && dynamic_cast<component*>(inst.get());
      if (!known) {
        if (!options.keep_unknown_components) {
          log_warning(
              kLogScene,
              "prefab: skipping unknown component class '" +
                  codec_key_name(ck) + "'");
          continue;
        }
        inst = dynamic_ptr{bison::key_t{0U}, {}};
        (*inst)[dynamic::NAMESPACE] = kNs;
        (*inst)[dynamic::CLASS] = ck;
      }
      read_fields(*inst, ck, c);
      const bison::key_t key =
          c.contains("key") ? codec_parse_key(c["key"].get<std::string>()) : ck;
      if (known)
        obj->set_component(key, dynamic_ptr{std::shared_ptr<dynamic>(inst)});
      else
        set_collection_entry(
            *obj,
            "components"_key,
            key,
            dynamic_ptr{std::shared_ptr<dynamic>(inst)});
    }
  }
  if (auto ch = node.find("children"); ch != node.end() && ch->is_array()) {
    for (const auto& c : *ch) {
      auto child = read_object(c, options);
      const bison::key_t key = c.contains("key")
          ? codec_parse_key(c["key"].get<std::string>())
          : bison::key_t{child->get_as<std::string>("name"_key)};
      set_collection_entry(
          *obj,
          "children"_key,
          key,
          dynamic_ptr{std::static_pointer_cast<dynamic>(child)});
    }
  }
  return obj;
}

} // namespace

std::string child_key_name(bison::key_t key, const std::string& name) {
  if (!name.empty() && key.id == bison::key_t{name}.id)
    register_key_name(key.id, name);
  return codec_key_name(key);
}

json object_to_node(const object& obj, const node_options& options) {
  return object_json(obj, options);
}

std::shared_ptr<object> object_from_node(
    const json& node,
    const node_options& options) {
  return read_object(node, options);
}

void relink_component_owners(object& root) {
  for_each_subtree_object(root, [](object& o) {
    auto* cf = o.findField<dynamic_ptr>("components"_key);
    if (!cf || !*cf)
      return;
    (*cf)->forEach([&](bison::key_t, const field& f) {
      if (f.is<dynamic_ptr>() && f.as<dynamic_ptr>()) {
        auto owner = std::make_shared<component_owner>();
        owner->owner = &o;
        f.as<dynamic_ptr>()->setUserdata(std::move(owner));
      }
    });
  });
}

json to_prefab_json(const object& root) {
  node_options options;
  options.referenced = referenced_object_ids(root);
  json doc = json::object();
  doc["genie_prefab"] = kPrefabFormatVersion;
  doc["root"] = object_json(root, options);
  return doc;
}

std::string to_prefab_text(const object& root) {
  return to_prefab_json(root).dump(2) + "\n";
}

std::shared_ptr<object> from_prefab_json(const json& source) {
  json doc = source;
  migrate_prefab_document(doc); // spec/56_scene_grid
  if (!doc.is_object() || !doc.contains("genie_prefab") ||
      !doc.contains("root"))
    throw std::runtime_error(
        "prefab: not a prefab document (missing \"genie_prefab\" or \"root\")");
  if (!doc["genie_prefab"].is_number_integer() ||
      doc["genie_prefab"].get<int>() > kPrefabFormatVersion)
    throw std::runtime_error("prefab: unsupported format version");
  auto root = read_object(doc["root"], node_options{});
  link_parents(*root);
  return root;
}

std::shared_ptr<object> from_prefab_text(const std::string& text) {
  json doc;
  try {
    doc = json::parse(text);
  } catch (const std::exception& e) {
    throw std::runtime_error(
        std::string("prefab: malformed JSON: ") + e.what());
  }
  return from_prefab_json(doc);
}

} // namespace bdg::genie
