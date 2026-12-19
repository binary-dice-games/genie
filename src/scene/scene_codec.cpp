// MIT License © 2026 Binary Dice Games
/// @file scene_codec.cpp
/// @brief Implementation of the scene <-> scene source JSON codec.
#include "src/scene/scene_codec.hpp"
#include "src/baked/baked_scene.hpp"
#include "src/logging/genie_log.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/prefab_codec.hpp"
#include "src/scene/scene_migrate.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

const bison::key_t kNs{"genie"};
const node_options kSceneNodes{/*all_ids=*/true,
                               /*keep_unknown_components=*/true,
                               /*referenced=*/{}};

bool is_structural(bison::key_t k) {
  return k == dynamic::CLASS || k == dynamic::PARENT ||
      k == dynamic::NAMESPACE || k == "layers"_key || k == "objects"_key ||
      k == "__layers_order__"_key;
}

json fields_json(const dynamic& d, bison::key_t klass) {
  json out = json::object();
  d.forEach([&](bison::key_t k, const field& f) {
    if (!is_structural(k))
      out[codec_key_name(k)] = field_to_value(f, class_field_proto(klass, k));
  });
  return out;
}

void read_fields(dynamic& d, bison::key_t klass, const json& node) {
  auto it = node.find("fields");
  if (it == node.end())
    return;
  for (const auto& [name, value] : it->items()) {
    const bison::key_t k = codec_parse_key(name);
    if (!is_structural(k))
      d[k] = value_to_field(value, class_field_proto(klass, k));
  }
}

struct ordered_node {
  int32_t order;
  std::string key;
  json value;
};

/// @p nodes as an array ordered by their order field, then key.
json sorted_array(std::vector<ordered_node>& nodes) {
  std::sort(nodes.begin(), nodes.end(), [](const auto& a, const auto& b) {
    return a.order != b.order ? a.order < b.order : a.key < b.key;
  });
  json out = json::array();
  for (auto& n : nodes)
    out.push_back(std::move(n.value));
  return out;
}

json layer_json(bison::key_t key, const layer& lyr) {
  const auto klass = lyr.get_as<bison::key_t>(dynamic::CLASS, "Layer"_key);
  json node = json::object();
  node["class"] = codec_key_name(klass);
  node["key"] = codec_key_name(key);
  node["fields"] = fields_json(lyr, klass);

  std::vector<ordered_node> objects;
  if (auto* coll = lyr.findField<dynamic_ptr>("objects"_key); coll && *coll) {
    (*coll)->forEachChild<object>([&](bison::key_t k, object& obj) {
      json o = object_to_node(obj, kSceneNodes);
      o["key"] = child_key_name(k, obj.get_as<std::string>("name"_key, std::string{}));
      objects.push_back(
          {obj.get_as<int32_t>("sibling_order"_key, 0),
           codec_key_name(k),
           std::move(o)});
    });
  }
  node["objects"] = sorted_array(objects);
  return node;
}

} // namespace

json to_scene_json(const scene& sc) {
  json doc = json::object();
  doc["genie_scene"] = baked::kSceneDocumentVersion;
  doc["fields"] = fields_json(sc, "Scene"_key);
  std::vector<ordered_node> layers;
  if (auto* coll = sc.findField<dynamic_ptr>("layers"_key); coll && *coll) {
    (*coll)->forEachChild<layer>([&](bison::key_t k, layer& l) {
      layers.push_back(
          {l.get_as<int32_t>("order"_key, 0),
           codec_key_name(k),
           layer_json(k, l)});
    });
  }
  doc["layers"] = sorted_array(layers);
  return doc;
}

std::string to_scene_text(const scene& sc) {
  return to_scene_json(sc).dump(2) + "\n";
}

scene_ptr from_scene_json(const json& source, const tileset_lookup& tileset_of) {
  baked::validate_scene_document(source);
  json doc = source;
  const bool side_scroller = migrate_scene_document(doc);
  auto sc = std::dynamic_pointer_cast<scene>(std::shared_ptr<dynamic>(
      dynamic::create_instance(kNs, "Scene"_key)));
  if (!sc)
    throw std::runtime_error("scene: the Scene class is not registered");
  read_fields(*sc, "Scene"_key, doc);

  for (const auto& node : doc.value("layers", json::array())) {
    bison::key_t klass =
        codec_parse_key(node.value("class", std::string{"Layer"}));
    auto inst = dynamic::create_instance(kNs, klass);
    if (!inst || !dynamic_cast<layer*>(inst.get())) {
      log_warning(
          kLogScene,
          "scene: unknown layer class '" + codec_key_name(klass) +
              "', using Layer");
      klass = "Layer"_key;
      inst = dynamic::create_instance(kNs, klass);
    }
    auto& lyr = static_cast<layer&>(*inst);
    read_fields(lyr, klass, node);
    for (const auto& o : node.value("objects", json::array())) {
      auto obj = object_from_node(o, kSceneNodes);
      const bison::key_t key = o.contains("key")
          ? codec_parse_key(o["key"].get<std::string>())
          : bison::key_t{obj->get_as<std::string>("name"_key)};
      lyr.add_object(
          key, dynamic_ptr{std::static_pointer_cast<dynamic>(obj)});
    }
    const bison::key_t key = node.contains("key")
        ? codec_parse_key(node["key"].get<std::string>())
        : bison::key_t{lyr.get_as<std::string>("name"_key)};
    sc->add_layer(key, dynamic_ptr{std::shared_ptr<dynamic>(inst)});
  }
  if (side_scroller && !convert_side_scroller(*sc, tileset_of))
    log_warning(kLogScene, "scene: a planar side-scroller with a non-orthogonal tilemap stays in the floor plane");
  return sc;
}

} // namespace bdg::genie
