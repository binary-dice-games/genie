// MIT License © 2026 Binary Dice Games
/// @file scene.cpp
/// @brief Registers the Scene prototype and implements scene's layer
///        collection and render-order cache.
#include "src/scene/scene.hpp"

#include <algorithm>
#include <utility>
#include <vector>

namespace bdg::genie {

using namespace bdg::bison;

void scene::add_layer(key_t name, dynamic_ptr child_layer) {
  set_collection_entry(*this, "layers"_key, name, std::move(child_layer));
  refresh_layers_order();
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
      if (auto* l = dynamic_cast<layer*>(layer_field->get()))
        fn(child_key, *l);
    });
    return;
  }

  (*layers)->forEachChild<layer>(fn);
}

void register_scene() {
  auto proto = dynamic_ptr{"Scene"_key, {}};
  proto->addField(
      "layers"_key,
      field{
          dynamic_ptr{key_t{0U}, {}},
          attr<DisplayName>("Layers"),
          attr<Description>("Depth-ordered layers making up this scene."),
          attr<Category>("Content")});
  proto->addField(
      "name"_key,
      field{
          std::string{""},
          attr<DisplayName>("Name"),
          attr<Description>("Name for lookup/debugging."),
          attr<Category>("Identity")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Scene"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>("The top-level scene graph root."));
  dynamic::addClass("genie"_key, std::move(proto), key_t{0U}, dynamic::make_factory<scene>("genie"_key, "Scene"_key));
}

} // namespace bdg::genie
