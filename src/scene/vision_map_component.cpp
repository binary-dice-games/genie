// MIT License © 2026 Binary Dice Games
/// @file vision_map_component.cpp
#include "src/scene/vision_map_component.hpp"

#include "src/editor/editor_icons.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/scene/object.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scripting/script_attributes.hpp"

#include <cmath>
#include <string>
#include <utility>

namespace bdg::genie {

using namespace bdg::bison;

vec2 vision_map_component::cell_size() const {
  const vec2 size = read_vec2_or(cached_field(*this, cell_size_field_, "cell_size"_key), {16.0f, 16.0f});
  return {std::max(size.x, 1.0f), std::max(size.y, 1.0f)};
}

object* vision_map_component::owner() const {
  auto ud = std::dynamic_pointer_cast<component_owner>(getUserdata());
  return ud ? ud->owner : nullptr;
}

vision_grid vision_map_grid(const vision_map_component& comp, const object& owner) {
  if (auto* map = dynamic_cast<tilemap_component*>(owner.find_component("TilemapComponent"_key))) {
    const tileset_asset* ts = map->cached_tileset();
    // A map loaded from a file has no back-pointer until it is bound.
    if (!map->owner())
      map->bind_owner(const_cast<object&>(owner));
    return {map->grid(ts), map->world_transform(ts), map};
  }
  return {tile_grid{tile_orientation::Orthogonal, comp.cell_size()}, owner.world_transform(), nullptr};
}

namespace {

vision_map_component& self_of(dynamic& self) {
  return static_cast<vision_map_component&>(self);
}

tile_coord coord_of(const dynamic& p) {
  return {p.get_as<int32_t>("x"_key, 0), p.get_as<int32_t>("y"_key, 0)};
}

std::vector<tile_coord> cells_of(const dynamic& p) {
  const field* f = p.findField("cells"_key);
  if (!f)
    return {};
  if (f->is<std::vector<int32_t>>())
    return unpack_cells(f->as<std::vector<int32_t>>());
  if (f->is<std::vector<float>>()) {
    std::vector<int32_t> flat;
    for (float v : f->as<std::vector<float>>())
      flat.push_back(static_cast<int32_t>(std::floor(v)));
    return unpack_cells(flat);
  }
  return {};
}

template <typename T>
dynamic value_reply(T v) {
  dynamic r;
  r["value"_key] = std::move(v);
  return r;
}

template <typename Pred>
std::vector<int32_t> matching_cells(const vision_map_component& comp, Pred&& pred) {
  std::vector<tile_coord> cells;
  if (comp.memory())
    comp.memory()->for_each([&](tile_coord c, const vision_cell& v) {
      if (pred(v))
        cells.push_back(c);
    });
  return pack_cells(cells);
}

} // namespace

void register_vision_map_component() {
  auto proto = dynamic_ptr{"VisionMapComponent"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<ScriptAlias>("vision_map"));
  auto add = [&](auto key, auto value, const char* name, const char* description, int order) {
    proto->addField(
        key, field{value, attr<DisplayName>(name), attr<Description>(description), attr<Category>("Sight"), attr<Order>(order)});
  };
  add("cell_size"_rkey, std::vector<float>{16.0f, 16.0f}, "Cell Size",
      "Cell size in world units. A map on a tilemap object uses the tilemap's cells instead.", 0);
  add("channel"_rkey, int32_t{1}, "Channel", "Bit mask: which viewers reveal the map.", 1);
  add("memory_time"_rkey, 30.0f, "Memory Time", "Seconds for a cell's recency to fade after it is last seen.", 2);
  add("explore_threshold"_rkey, 0.2f, "Explore Threshold",
      "Fraction of a cell that must be seen to mark it explored.", 3);
  add("persist"_rkey, true, "Persist", "Keep the explored cells in save games.", 4);
  add("light_threshold"_rkey, 0.1f, "Light Threshold", "Light level from which a cell counts as illuminated.", 5);

  using method_fn = dynamic (*)(dynamic&, const dynamic&);
  auto add_method = [&](const char* name, std::vector<std::string> args, method_fn fn, const char* description) {
    register_key_name(hash(name), name);
    proto->addMethod(key_t{name},
        method{fn, attr<DisplayName>(name), attr<Description>(description), attr<ScriptArgs>(std::move(args))});
  };
  add_method("is_visible", {"x:int", "y:int"}, [](dynamic& self, const dynamic& p) {
    return value_reply(self_of(self).is_visible(coord_of(p)));
  }, "Whether the cell {x, y} is seen now.");
  add_method("is_explored", {"x:int", "y:int"}, [](dynamic& self, const dynamic& p) {
    return value_reply(self_of(self).is_explored(coord_of(p)));
  }, "Whether the cell {x, y} was ever seen.");
  add_method("is_illuminated", {"x:int", "y:int"}, [](dynamic& self, const dynamic& p) {
    return value_reply(self_of(self).is_illuminated(coord_of(p)));
  }, "Whether the cell {x, y} is lit, as of the last map update.");
  add_method("cell_state", {"x:int", "y:int"}, [](dynamic& self, const dynamic& p) {
    const vision_map_component& m = self_of(self);
    const vision_cell c = m.cell(coord_of(p));
    const float recency = m.memory() ? m.memory()->recency(c) : 0.0f;
    return value_reply(std::vector<float>{static_cast<float>(c.visible) / 255.0f,
        static_cast<float>(c.explored) / 255.0f, recency, static_cast<float>(c.illuminated) / 255.0f});
  }, "[visible, explored, recency, illuminated] of the cell, each 0-1.");
  add_method("visible_cells", {}, [](dynamic& self, const dynamic&) {
    return value_reply(matching_cells(self_of(self), [](const vision_cell& c) { return c.visible > 0; }));
  }, "The cells seen now, as [x0, y0, x1, y1, ...].");
  add_method("illuminated_cells", {}, [](dynamic& self, const dynamic&) {
    const float threshold = self_of(self).light_threshold();
    std::vector<tile_coord> cells;
    if (self_of(self).memory())
      self_of(self).memory()->for_each([&](tile_coord c, const vision_cell& v) {
        if (v.illuminated > 0 && static_cast<float>(v.illuminated) / 255.0f >= threshold)
          cells.push_back(c);
      });
    return value_reply(pack_cells(cells));
  }, "The lit cells near viewers and lights, as [x0, y0, ...].");
  add_method("explored_count", {}, [](dynamic& self, const dynamic&) {
    int32_t n = 0;
    if (self_of(self).memory())
      self_of(self).memory()->for_each([&](tile_coord, const vision_cell& v) { n += v.explored > 0 ? 1 : 0; });
    return value_reply(n);
  }, "Number of explored cells.");
  add_method("reveal", {"cells"}, [](dynamic& self, const dynamic& p) {
    if (auto& mem = self_of(self).memory())
      for (tile_coord c : cells_of(p)) {
        vision_cell v = mem->get(c);
        v.explored = 255;
        mem->set(c, v);
      }
    return dynamic{};
  }, "Marks cells [x0, y0, ...] as explored.");
  add_method("clear", {}, [](dynamic& self, const dynamic&) {
    if (auto& mem = self_of(self).memory())
      mem->clear();
    return dynamic{};
  }, "Forgets every cell.");

  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Vision Map Component"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Category>("Gameplay"));
  (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>(genie_icon("grid"), 20));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Per-cell memory of what viewers see, have seen, and what is lit."));
  dynamic::addClass("genie"_key, std::move(proto), "Component"_key,
      dynamic::make_factory<vision_map_component>("genie"_key, "VisionMapComponent"_key));
}

} // namespace bdg::genie
