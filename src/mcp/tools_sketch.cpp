// MIT License © 2026 Binary Dice Games
/// @file tools_sketch.cpp
/// @brief Read-only MCP tools over sketch layers, and `get_selection`
///        (spec/32_sketch_layer/DESIGN.md sections 8 and 9). Nothing here
///        mutates the scene or the undo stack.
#include "src/editor/editor_manager.hpp"
#include "src/mcp/field_json.hpp"
#include "src/mcp/tool_helpers.hpp"
#include "src/mcp/tool_registry.hpp"
#include "src/render/png_encode.hpp"
#include "src/scene/field_codec.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/sketch_draw.hpp"
#include "src/scene/sketch_layer.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"
#include "src/sketch/sketch_geometry.hpp"
#include "src/sketch/sketch_palette.hpp"
#include "src/sketch/sketch_raster.hpp"
#include "src/sketch/sketch_symbols.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace bdg::genie::mcp {

using namespace bdg::bison;

namespace {

json obj_schema(json props = json::object(), std::vector<std::string> required = {}) {
  json s = {{"type", "object"}, {"properties", std::move(props)}};
  if (!required.empty())
    s["required"] = required;
  return s;
}

const json kSceneProp = {{"type", "string"}, {"description", "Scene name; defaults to the active scene."}};
const json kSketchProp = {{"type", "string"},
    {"description", "Sketch layer name as the user sees it (case-insensitive)."}};

std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return std::tolower(c); });
  return s;
}

std::vector<std::string> split_tags(const std::string& csv) {
  std::vector<std::string> out;
  std::stringstream ss(csv);
  std::string t;
  while (std::getline(ss, t, ',')) {
    std::size_t a = t.find_first_not_of(" \t");
    std::size_t b = t.find_last_not_of(" \t");
    if (a != std::string::npos)
      out.push_back(lower(t.substr(a, b - a + 1)));
  }
  return out;
}

json rect_json(const rect& r) {
  return json::array({r.min.x, r.min.y, r.max.x, r.max.y});
}

json vec_json(vec2 v) {
  return json::array({v.x, v.y});
}

const char* kind_name(sketch_kind k) {
  static const char* names[] = {
      "Freehand", "Line", "Arrow", "Rectangle", "Ellipse", "Polygon", "CellShape", "Text", "Symbol"};
  return names[static_cast<std::size_t>(k)];
}

std::optional<sketch_kind> kind_from_name(const std::string& n) {
  for (int i = 0; i <= static_cast<int>(sketch_kind::Symbol); ++i)
    if (lower(kind_name(static_cast<sketch_kind>(i))) == lower(n))
      return static_cast<sketch_kind>(i);
  return std::nullopt;
}

/// The scene's sketch layer called @p name, or `not_found` listing the names.
sketch_layer& require_sketch(const scene_handle& sc, const std::string& name, std::string* canonical = nullptr) {
  if (auto* l = find_sketch_layer(*sc.sc, name)) {
    if (canonical)
      for (auto& [n, ptr] : sketch_layers(*sc.sc))
        if (ptr == l)
          *canonical = n;
    return *l;
  }
  json names = json::array();
  std::string want = lower(name);
  std::vector<std::string> close;
  for (auto& [n, l] : sketch_layers(*sc.sc)) {
    names.push_back(n);
    std::string ln = lower(n);
    if (ln.find(want) != std::string::npos || want.find(ln) != std::string::npos)
      close.push_back(n);
  }
  std::string hint = "sketches: " + names.dump();
  if (!close.empty())
    hint = "closest: " + json(close).dump() + "; " + hint;
  throw tool_error("not_found", "no sketch named '" + name + "'", hint);
}

/// Sketches a call targets: `sketch`, `sketches`, else every sketch of the scene.
std::vector<std::pair<std::string, sketch_layer*>> target_sketches(const scene_handle& sc, const json& a) {
  std::vector<std::pair<std::string, sketch_layer*>> out;
  std::vector<std::string> names;
  if (a.contains("sketch") && a["sketch"].is_string())
    names.push_back(a["sketch"].get<std::string>());
  if (a.contains("sketches") && a["sketches"].is_array())
    for (const auto& n : a["sketches"])
      if (n.is_string())
        names.push_back(n.get<std::string>());
  if (names.empty())
    return sketch_layers(*sc.sc);
  for (const auto& n : names) {
    std::string canon;
    sketch_layer& l = require_sketch(sc, n, &canon);
    out.emplace_back(canon, &l);
  }
  return out;
}

/// Adds the sheet @p l is drawn on to @p out: `view`, and for a side sketch
/// `depth` and what its x and y mean in the world.
void add_plane_json(const sketch_layer& l, json& out) {
  const sketch_plane plane = l.plane();
  out["view"] = sketch_view_name(plane.view);
  if (!plane.standing())
    return;
  out["depth"] = plane.depth;
  const vec3 o = plane.to_world({0.0f, 0.0f}), x = plane.to_world({1.0f, 0.0f}) - o;
  // The ground axis the sheet runs along, and the one it stands on.
  const bool along_x = std::abs(x.x) > 0.5f;
  const std::string sign = (along_x ? x.x : x.y) < 0.0f ? "-" : "";
  std::ostringstream text;
  text << "a vertical sheet seen from the side: x is world " << sign << (along_x ? "x" : "y")
       << ", y is minus the height, at world " << (along_x ? "y = " : "x = ") << (along_x ? o.y : o.x);
  out["coordinates"] = text.str();
}

json color_json(const char* key_prefix, const color4& c, json& out) {
  out[std::string(key_prefix) + "_color"] = sketch_color_hex(c);
  out[std::string(key_prefix) + "_color_name"] = sketch_color_name(c);
  return out;
}

bool matches_color(const sketch_element& e, const std::string& want) {
  // Hex matches ignore alpha ("#1971c2" finds a half-transparent fill too).
  auto rgb_hex = [](const color4& c) { return lower(sketch_color_hex(c)).substr(0, 7); };
  std::string w = lower(want);
  std::string w_rgb = w.size() > 7 ? w.substr(0, 7) : w;
  auto hit = [&](const color4& c) {
    return lower(sketch_color_name(c)) == w || rgb_hex(c) == w_rgb;
  };
  return hit(e.stroke_color()) || (e.fill_color().a > 0.0f && hit(e.fill_color()));
}

json rings_json(const sketch_shape& shape, std::size_t max_vertices, bool& truncated) {
  json rings = json::array();
  json holes = json::array();
  std::size_t used = 0;
  std::vector<bool> hole_flags;
  if (shape.kind == sketch_kind::CellShape)
    for (const auto& c : shape.cells.contours())
      hole_flags.push_back(c.hole);
  std::size_t idx = 0;
  for (auto ring : shape_world_rings(shape)) {
    if (shape.kind != sketch_kind::CellShape && ring.size() > 64) {
      ring = simplify_polyline(ring, 64);
      truncated = true;
    }
    json r = json::array();
    for (const auto& v : ring) {
      if (used >= max_vertices) {
        truncated = true;
        break;
      }
      r.push_back(vec_json(v));
      ++used;
    }
    bool is_hole = idx < hole_flags.size() && hole_flags[idx];
    (is_hole ? holes : rings).push_back(r);
    ++idx;
  }
  return json{{"rings", rings}, {"holes", holes}};
}

json element_json(const sketch_element& e, const std::string& detail) {
  sketch_shape shape = e.to_shape();
  rect b = shape_bounds(shape);
  json j = {{"id", e.id()}, {"kind", kind_name(shape.kind)}, {"name", e.name()},
      {"description", e.get_as<std::string>("description"_key, std::string{})},
      {"tags", split_tags(e.get_as<std::string>("tags"_key, std::string{}))}, {"role", e.role()},
      {"notes", e.get_as<std::string>("notes"_key, std::string{})}, {"bounds", rect_json(b)},
      {"center", vec_json(shape_center(shape))}, {"closed", is_area(shape)}, {"group", e.group()}};
  if (is_area(shape))
    j["area"] = shape_area(shape);
  color_json("stroke", e.stroke_color(), j);
  if (e.fill_color().a > 0.0f && e.fill_style() != sketch_fill_style::None)
    color_json("fill", e.fill_color(), j);
  if (shape.kind == sketch_kind::Text)
    j["text"] = e.get_as<std::string>("text"_key, std::string{});
  if (shape.kind == sketch_kind::Symbol) {
    j["symbol"] = e.get_as<std::string>("symbol"_key, std::string{});
    j["symbol_missing"] = sketch_symbol_document(e.get_as<std::string>("symbol"_key, std::string{})) == nullptr;
  }
  if (shape.kind == sketch_kind::CellShape) {
    j["cell_size"] = shape.cell_size;
    j["cell_count"] = shape.cells.count();
  }
  if (detail == "geometry" || detail == "cells") {
    bool truncated = false;
    json g = rings_json(shape, shape.kind == sketch_kind::CellShape ? 512 : 64, truncated);
    if (shape.kind == sketch_kind::Rectangle || shape.kind == sketch_kind::Ellipse ||
        shape.kind == sketch_kind::Text || shape.kind == sketch_kind::Symbol) {
      j["origin"] = vec_json(shape.origin);
      j["size"] = vec_json(shape.size);
      j["angle"] = shape.angle;
    }
    if (shape.kind == sketch_kind::CellShape) {
      j["contours"] = g["rings"];
      j["holes"] = g["holes"];
    } else {
      j["vertices"] = g["rings"].empty() ? json::array() : g["rings"][0];
    }
    if (truncated)
      j["simplified"] = true;
    if (detail == "cells" && shape.kind == sketch_kind::CellShape) {
      json runs = json::array();
      for (const auto& r : shape.cells.runs()) {
        if (runs.size() >= 2000) {
          j["cells_truncated"] = true;
          break;
        }
        runs.push_back(json::array({r.y, r.x0, r.x1}));
      }
      j["cell_runs"] = runs;
    }
  }
  return j;
}

/// True when @p e passes the call's filters.
bool passes_filters(const sketch_element& e, const json& a) {
  sketch_shape shape = e.to_shape();
  if (a.contains("kinds") && a["kinds"].is_array() && !a["kinds"].empty()) {
    bool ok = false;
    for (const auto& k : a["kinds"])
      if (k.is_string() && kind_from_name(k.get<std::string>()) == shape.kind)
        ok = true;
    if (!ok)
      return false;
  }
  if (a.contains("tags") && a["tags"].is_array()) {
    auto have = split_tags(e.get_as<std::string>("tags"_key, std::string{}));
    for (const auto& t : a["tags"])
      if (t.is_string() && std::find(have.begin(), have.end(), lower(t.get<std::string>())) == have.end())
        return false;
  }
  if (a.contains("role") && a["role"].is_string() && lower(e.role()) != lower(a["role"].get<std::string>()))
    return false;
  if (a.contains("color") && a["color"].is_string() && !matches_color(e, a["color"].get<std::string>()))
    return false;
  if (a.contains("region") && a["region"].is_array() && a["region"].size() == 4) {
    const auto& r = a["region"];
    rect region{{r[0].get<float>(), r[1].get<float>()}, {r[2].get<float>(), r[3].get<float>()}};
    if (!shape_intersects(shape, region))
      return false;
  }
  if (a.contains("near") && a["near"].is_object()) {
    const auto& n = a["near"];
    if (!n.contains("point") || !n["point"].is_array() || n["point"].size() != 2)
      throw tool_error("invalid_argument", "'near' needs {point: [x, y], radius}");
    vec2 p{n["point"][0].get<float>(), n["point"][1].get<float>()};
    if (shape_distance(shape, p) > n.value("radius", 100.0f))
      return false;
  }
  return true;
}

json list_sketches(tool_context& tc, const json& a) {
  std::vector<scene_handle> scenes;
  if (a.value("scene", std::string{}) == "*") {
    for (const auto& n : scene_names(tc))
      scenes.push_back(find_scene(tc, n));
  } else {
    scenes.push_back(resolve_scene(tc, a));
  }
  json out = json::array();
  for (const auto& sc : scenes) {
    if (!sc.sc)
      continue;
    const std::string active = sc.sc->get_as<std::string>("active_sketch"_key, std::string{});
    for (auto& [name, sl] : sketch_layers(*sc.sc)) {
      rect all{{1e30f, 1e30f}, {-1e30f, -1e30f}};
      std::set<std::string> roles;
      for (auto* e : sl->elements()) {
        rect b = shape_bounds(e->to_shape());
        all = {{std::min(all.min.x, b.min.x), std::min(all.min.y, b.min.y)},
            {std::max(all.max.x, b.max.x), std::max(all.max.y, b.max.y)}};
        if (!e->role().empty())
          roles.insert(e->role());
      }
      json j = {{"scene", key_name(sc.key)}, {"name", name},
          {"description", sl->get_as<std::string>("description"_key, std::string{})},
          {"tags", split_tags(sl->get_as<std::string>("tags"_key, std::string{}))}, {"visible", sl->visible()},
          {"locked", sl->locked()}, {"active", lower(name) == lower(active)},
          {"element_count", sl->element_count()}, {"roles", roles}};
      if (sl->element_count())
        j["bounds"] = rect_json(all);
      add_plane_json(*sl, j);
      out.push_back(std::move(j));
    }
  }
  return {{"sketches", out}};
}

json get_sketch(tool_context& tc, const json& a) {
  auto sc = resolve_scene(tc, a);
  auto sketches = target_sketches(sc, a);
  const std::string detail = a.value("detail", std::string{"summary"});
  if (detail != "summary" && detail != "geometry" && detail != "cells")
    throw tool_error("invalid_argument", "'detail' must be summary, geometry or cells");
  const size_t limit = std::clamp<size_t>(a.value("limit", size_t{100}), 1, 500);
  const std::string active = sc.sc->get_as<std::string>("active_sketch"_key, std::string{});
  size_t emitted = 0;
  bool truncated = false;
  json out_sketches = json::array();
  for (auto& [name, sl] : sketches) {
    if (a.value("visible_only", false) && !sl->visible())
      continue;
    json elems = json::array();
    for (auto* e : sl->elements()) {
      if (!passes_filters(*e, a))
        continue;
      if (emitted >= limit) {
        truncated = true;
        break;
      }
      elems.push_back(element_json(*e, detail));
      ++emitted;
    }
    out_sketches.push_back({{"name", name},
        {"description", sl->get_as<std::string>("description"_key, std::string{})},
        {"tags", split_tags(sl->get_as<std::string>("tags"_key, std::string{}))}, {"visible", sl->visible()},
        {"locked", sl->locked()}, {"active", lower(name) == lower(active)},
        {"element_count", sl->element_count()}, {"elements", elems}});
    add_plane_json(*sl, out_sketches.back());
  }
  return {{"scene", key_name(sc.key)}, {"sketches", out_sketches}, {"truncated", truncated}};
}

/// Objects of the scene (outside sketch layers), placed on a sketch's sheet.
struct placed_object {
  int64_t id;
  std::string name;
  std::string cls;
  vec3 pos;  ///< World x, y and height.
  vec2 at;   ///< `pos` as a point of the sketch.
};

std::vector<placed_object> scene_objects(scene& sc, const sketch_plane& plane) {
  std::vector<placed_object> out;
  sc.for_each_layer_ordered([&](key_t, layer& l) {
    if (dynamic_cast<sketch_layer*>(&l))
      return;
    l.for_each_descendant([&](object& o) {
      vec2 p = o.world_transform().apply(vec2{0.0f, 0.0f});
      out.push_back({static_cast<int64_t>(o.id().id), o.get_as<std::string>("name"_key, std::string{}),
          key_name(class_of(o)), {p.x, p.y, height_of(o)}, plane.project({p.x, p.y, height_of(o)})});
    });
  });
  return out;
}

json get_sketch_element(tool_context& tc, const json& a) {
  auto sc = resolve_scene(tc, a);
  std::string canon;
  sketch_layer& sl = require_sketch(sc, require_string(a, "sketch"), &canon);
  if (!a.contains("id") || !a["id"].is_number_integer())
    throw tool_error("invalid_argument", "'id' (integer) required");
  sketch_element* e = sl.find_element(a["id"].get<int32_t>());
  if (!e)
    throw tool_error("not_found", "no element with that id in sketch '" + canon + "'");
  json out = element_json(*e, "cells");
  out["sketch"] = canon;
  const sketch_plane plane = sl.plane();
  add_plane_json(sl, out);
  sketch_shape shape = e->to_shape();
  const bool area = is_area(shape);
  const float radius = std::max(24.0f, std::max(shape.size.x, shape.size.y) * 0.5f);
  json inside = json::array();
  size_t total = 0;
  for (const auto& o : scene_objects(*sc.sc, plane)) {
    bool in = area ? shape_contains(shape, o.at) : shape_distance(shape, o.at) <= radius;
    if (!in)
      continue;
    ++total;
    if (inside.size() < 50) {
      inside.push_back({{"id", o.id}, {"name", o.name}, {"class", o.cls}, {"position", vec_json(o.pos.xy())}});
      if (plane.standing())
        inside.back()["height"] = o.pos.z;
    }
  }
  out["objects_inside"] = inside;
  out["objects_inside_count"] = total;
  json overlapping = json::array();
  rect b = shape_bounds(shape);
  for (auto* other : sl.elements()) {
    if (other == e || !shape_bounds(other->to_shape()).intersects(b))
      continue;
    if (overlapping.size() < 50)
      overlapping.push_back({{"id", other->id()}, {"name", other->name()}, {"role", other->role()}});
  }
  out["overlapping_elements"] = overlapping;
  return out;
}

json sample_sketch_area(tool_context& tc, const json& a) {
  auto sc = resolve_scene(tc, a);
  std::string canon;
  sketch_layer& sl = require_sketch(sc, require_string(a, "sketch"), &canon);
  if (!a.contains("id") || !a["id"].is_number_integer())
    throw tool_error("invalid_argument", "'id' (integer) required");
  sketch_element* e = sl.find_element(a["id"].get<int32_t>());
  if (!e)
    throw tool_error("not_found", "no element with that id in sketch '" + canon + "'");
  const sketch_plane plane = sl.plane();
  sketch_shape shape = e->to_shape();
  if (!is_area(shape))
    throw tool_error("invalid_argument", "that element does not enclose an area", "use a closed shape or cell shape");
  const int count = std::clamp(a.value("count", 10), 1, 500);
  const float spacing = std::max(0.0f, a.value("min_spacing", 0.0f));
  const float margin = std::max(0.0f, a.value("margin", 0.0f));
  const uint32_t seed = a.value("seed", 1u);
  auto pts = sample_points(shape, count * (a.value("avoid_objects", false) ? 3 : 1), spacing, margin, seed);
  std::vector<placed_object> objs;
  if (a.value("avoid_objects", false))
    objs = scene_objects(*sc.sc, plane);
  json out = json::array();
  json world = json::array();
  for (const auto& p : pts) {
    if (static_cast<int>(out.size()) >= count)
      break;
    bool clear = true;
    for (const auto& o : objs)
      if ((o.at - p).length() < std::max(spacing, 1.0f)) {
        clear = false;
        break;
      }
    if (clear) {
      out.push_back(vec_json(p));
      const vec3 w = plane.to_world(p);
      world.push_back(json::array({w.x, w.y, w.z}));
    }
  }
  json r = {{"sketch", canon}, {"id", e->id()}, {"requested", count}, {"points", out},
      {"note", "nothing was placed; these are candidate world positions inside the shape"}};
  add_plane_json(sl, r);
  if (plane.standing()) {
    r["world_points"] = world;
    r["note"] = "nothing was placed; points are on the sketch's sheet, world_points the same as [x, y, height]";
  }
  return r;
}

json get_sketch_image(tool_context& tc, const json& a) {
  auto sc = resolve_scene(tc, a);
  bool explicit_names = a.contains("sketch") || a.contains("sketches");
  auto sketches = target_sketches(sc, a);
  if (!explicit_names) {
    sketches.erase(std::remove_if(sketches.begin(), sketches.end(),
                       [](const auto& p) { return !p.second->visible(); }),
        sketches.end());
  }
  if (sketches.empty())
    return {{"empty", true}, {"note", "there are no sketches to draw"}};
  // Sheets facing different ways cannot share a picture.
  const sketch_view view = sketches.front().second->plane().view;
  json left_out = json::array();
  for (auto& [name, sl] : sketches)
    if (sl->plane().view != view)
      left_out.push_back(name);
  sketches.erase(std::remove_if(sketches.begin(), sketches.end(),
                     [&](const auto& p) { return p.second->plane().view != view; }),
      sketches.end());
  std::vector<sketch_prim> prims;
  json legend = json::array();
  rect all{{1e30f, 1e30f}, {-1e30f, -1e30f}};
  size_t count = 0;
  for (auto& [name, sl] : sketches) {
    for (auto* e : sl->elements()) {
      rect b = shape_bounds(e->to_shape());
      all = {{std::min(all.min.x, b.min.x), std::min(all.min.y, b.min.y)},
          {std::max(all.max.x, b.max.x), std::max(all.max.y, b.max.y)}};
      ++count;
    }
  }
  if (count == 0)
    return {{"empty", true}, {"note", "the chosen sketches have no elements"}};
  rect world = all;
  if (a.contains("region") && a["region"].is_array() && a["region"].size() == 4) {
    const auto& r = a["region"];
    world = {{r[0].get<float>(), r[1].get<float>()}, {r[2].get<float>(), r[3].get<float>()}};
  } else {
    float padx = std::max(8.0f, (all.max.x - all.min.x) * 0.05f);
    float pady = std::max(8.0f, (all.max.y - all.min.y) * 0.05f);
    world = {{all.min.x - padx, all.min.y - pady}, {all.max.x + padx, all.max.y + pady}};
  }
  if (world.max.x <= world.min.x || world.max.y <= world.min.y)
    throw tool_error("invalid_argument", "'region' must be [x0, y0, x1, y1] with x1 > x0 and y1 > y0");
  const int width = std::clamp(a.value("width", 768), 64, 1536);
  const bool labels = a.value("labels", true);
  const float badge = std::max(10.0f, (world.max.x - world.min.x) / 45.0f);
  for (auto& [name, sl] : sketches) {
    const float opacity = sl->opacity();
    for (auto* e : sl->elements()) {
      size_t first = prims.size();
      build_element_primitives(*e, prims);
      for (size_t i = first; i < prims.size(); ++i)
        prims[i].color.a *= opacity;
      if (labels) {
        sketch_prim t;
        t.type = sketch_prim::kind::Text;
        t.points = {shape_center(e->to_shape())};
        t.color = {0.8f, 0.0f, 0.5f, 1.0f};
        t.text = std::to_string(e->id());
        t.font_size = badge;
        t.centered = true;
        prims.push_back(std::move(t));
      }
      legend.push_back({{"badge", e->id()}, {"sketch", name}, {"name", e->name()}, {"role", e->role()},
          {"kind", kind_name(e->kind())}});
    }
  }
  if (!sketch_raster_has_font()) {
    auto font = sketch_builtin_dir() / "fonts" / "Caveat-Regular.ttf";
    sketch_raster_load_font(font);
  }
  raster_image img = rasterize_sketch(prims, world, width, {1, 1, 1, 1});
  auto png = encode_png_rgba(img.rgba.data(), img.width, img.height, img.width * 4);
  if (png.empty())
    throw tool_error("internal", "could not encode the image");
  json out = {{"world_rect", rect_json(world)},
      {"pixels_per_unit", static_cast<float>(img.width) / (world.max.x - world.min.x)},
      {"image_size", json::array({img.width, img.height})}, {"labels", labels},
      {"note", "badge numbers are element ids; pixel (px, py) is world (x0 + px / ppu, y0 + py / ppu)"},
      {"legend", legend}};
  add_plane_json(*sketches.front().second, out);
  if (!left_out.empty())
    out["other_views"] = left_out;
  out["__image_png_base64"] = base64_encode(buffer(png.begin(), png.end()));
  return out;
}


json get_selection(tool_context& tc, const json&) {
  json objects = json::array();
  auto refs = tc.em.selected_objects();
  for (size_t i = 0; i < refs.size(); ++i) {
    object* obj = resolve_object(tc.ctx, refs[i]);
    if (!obj)
      continue;
    json o = object_brief(tc, refs[i], *obj);
    o["scene"] = key_name(refs[i].scene_name);
    if (auto loc = locate_object(tc.ctx, refs[i]))
      o["layer"] = layer_name(tc, refs[i].scene_name, loc->layer_key);
    o["position"] = vec_json(obj->world_transform().apply(vec2{0.0f, 0.0f}));
    o["primary"] = i + 1 == refs.size();
    objects.push_back(std::move(o));
  }
  json sketch = nullptr;
  auto ss = tc.em.sketch_selection();
  if (!ss.ids.empty()) {
    json elems = json::array();
    if (scene_ptr sc = tc.ctx.scene_manager->find(ss.scene_name))
      if (auto* sl = find_sketch_layer_by_key(*sc, ss.layer_key))
        for (int32_t id : ss.ids)
          if (auto* e = sl->find_element(id))
            elems.push_back({{"id", id}, {"kind", kind_name(e->kind())}, {"name", e->name()}, {"role", e->role()},
                {"bounds", rect_json(shape_bounds(e->to_shape()))}});
    sketch = {{"scene", key_name(ss.scene_name)}, {"sketch", find_sketch_layer_by_key(*tc.ctx.scene_manager->find(ss.scene_name), ss.layer_key) ? sketch_layer_name(*tc.ctx.scene_manager->find(ss.scene_name), find_sketch_layer_by_key(*tc.ctx.scene_manager->find(ss.scene_name), ss.layer_key)) : std::string{}}, {"elements", elems}};
  }
  std::string active_scene;
  try {
    active_scene = key_name(resolve_scene(tc, json::object()).key);
  } catch (const tool_error&) {
  }
  json active_sketch = nullptr;
  json visible_sketches = json::array();
  if (!active_scene.empty()) {
    scene_handle sc = find_scene(tc, active_scene);
    if (sc.sc) {
      std::string a = sc.sc->get_as<std::string>("active_sketch"_key, std::string{});
      if (!a.empty())
        active_sketch = a;
      for (auto& [n, l] : sketch_layers(*sc.sc))
        if (l->visible())
          visible_sketches.push_back(n);
    }
  }
  json active_layer = nullptr;
  if (!active_scene.empty())
    if (auto k = tc.em.active_layer(tc.ctx, make_key(active_scene))) {
      active_layer = key_name(*k);
      scene_handle h = find_scene(tc, active_scene);
      if (h.sc)
        h.sc->for_each_layer_ordered([&](key_t lk, layer& l) {
          if (lk.id == k->id)
            active_layer = layer_display_name(l, lk);
        });
    }
  json viewport = nullptr;
  auto vs = tc.em.current_viewport_state();
  if (vs.valid) {
    viewport = {{"scene", key_name(vs.scene_name)}, {"center", vec_json(vs.center)}, {"zoom", vs.zoom},
        {"direction", view_heading_name(vs.direction)}, {"visible_rect", rect_json(vs.visible)}, {"cursor_world", vs.has_cursor ? vec_json(vs.cursor_world) : json(nullptr)}};
  }
  return {{"selection_revision", tc.em.selection_revision()}, {"objects", objects}, {"sketch", sketch},
      {"active_sketch", active_sketch}, {"visible_sketches", visible_sketches}, {"active_layer", active_layer},
      {"sketch_mode", tc.em.sketch_mode()}, {"viewport", viewport}};
}

} // namespace

void register_sketch_tools(tool_registry& reg) {
  auto q = [&](std::string name, std::string desc, json schema, tool_fn fn) {
    tool_def d;
    d.name = std::move(name);
    d.description = std::move(desc);
    d.input_schema = std::move(schema);
    d.kind = tool_kind::query;
    d.fn = std::move(fn);
    reg.add(std::move(d));
  };
  q("list_sketches",
    "The sketches (hand-drawn overlay layers the user draws to show where things should go) of a scene: name, "
    "description, tags, visible/locked/active, element count, bounds and view. The user refers to a sketch by name "
    "(\"look at the Map design sketch\"). Read-only: only the user can change a sketch.",
    obj_schema({{"scene", {{"type", "string"}, {"description", "Scene name, or \"*\" for every loaded scene."}}}}),
    list_sketches);
  q("get_sketch",
    "Elements of one or more sketches (default all) in world coordinates: kind, name, description, tags, role, "
    "notes, bounds, area, colors (hex plus nearest name like \"red\") and, with detail \"geometry\", exact "
    "vertices (\"cells\" adds painted cell runs). A sketch whose view is not Ground is drawn from the side: its "
    "\"coordinates\" says what x and y mean, for the results and the region and near filters. Filter by region, near, kinds, tags, role, color. Sketches are "
    "the user's statement of intent for layout; they are read-only.",
    obj_schema({{"scene", kSceneProp}, {"sketch", kSketchProp},
                   {"sketches", {{"type", "array"}, {"items", {{"type", "string"}}}}},
                   {"region", {{"type", "array"}, {"items", {{"type", "number"}}}, {"description", "[x0, y0, x1, y1] world rect."}}},
                   {"near", {{"type", "object"}, {"description", "{point: [x, y], radius}"}}},
                   {"kinds", {{"type", "array"}, {"items", {{"type", "string"}}}}},
                   {"tags", {{"type", "array"}, {"items", {{"type", "string"}}}}},
                   {"role", {{"type", "string"}}}, {"color", {{"type", "string"}}},
                   {"detail", {{"type", "string"}, {"enum", json::array({"summary", "geometry", "cells"})}}},
                   {"visible_only", {{"type", "boolean"}}}, {"limit", {{"type", "integer"}}}}),
    get_sketch);
  q("get_sketch_element",
    "One sketch element in full: exact geometry (cell shapes include contours, holes and cell runs) plus "
    "objects_inside (scene objects already placed inside the area, or near a marker) and overlapping_elements. "
    "This is \"what is already built here\".",
    obj_schema({{"scene", kSceneProp}, {"sketch", kSketchProp}, {"id", {{"type", "integer"}}}}, {"sketch", "id"}),
    get_sketch_element);
  q("sample_sketch_area",
    "Candidate world positions inside a closed sketch shape (deterministic per seed, with min_spacing and margin "
    "from the outline) for scattering objects, e.g. trees in a forest area; for a side sketch also as "
    "world_points [x, y, height]. Places nothing.",
    obj_schema({{"scene", kSceneProp}, {"sketch", kSketchProp}, {"id", {{"type", "integer"}}},
                   {"count", {{"type", "integer"}}}, {"min_spacing", {{"type", "number"}}},
                   {"margin", {{"type", "number"}}}, {"seed", {{"type", "integer"}}},
                   {"avoid_objects", {{"type", "boolean"}, {"description", "Skip points near existing objects."}}}},
        {"sketch", "id"}),
    sample_sketch_area);
  q("get_sketch_image",
    "A PNG of the chosen sketches (default: the visible ones, composited at full strength) so you can see the "
    "user's drawing. Numbered badges are element ids; the legend maps them to names and roles, and world_rect / "
    "pixels_per_unit convert pixels to world coordinates. Sketches drawn for another view than the first are "
    "left out and listed in other_views.",
    obj_schema({{"scene", kSceneProp}, {"sketch", kSketchProp},
                   {"sketches", {{"type", "array"}, {"items", {{"type", "string"}}}}},
                   {"region", {{"type", "array"}, {"items", {{"type", "number"}}}}},
                   {"width", {{"type", "integer"}, {"description", "Pixels, default 768, max 1536."}}},
                   {"labels", {{"type", "boolean"}}}}),
    get_sketch_image);
  q("get_selection",
    "What the user has selected in the editor (objects, with the primary one the Inspector shows, or sketch "
    "elements), the active layer and sketch, whether sketch mode is on, and what the Scene view shows (center, "
    "zoom, visible rect, cursor_world). Call it first when the user says \"this\", \"selected\" or \"here\".",
    obj_schema(), get_selection);
}

} // namespace bdg::genie::mcp
