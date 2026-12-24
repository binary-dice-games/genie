// MIT License © 2026 Binary Dice Games
/// @file sketch_panel.cpp
/// @brief The editor's Sketch panel (spec/32_sketch_layer/DESIGN.md 6.3).
#include "src/imgui/ui_scale.hpp"
#include "src/editor/sketch_panel.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/events/event_manager.hpp"
#include "src/server/scene_manager.hpp"

#include "src/editor/editor_icons.hpp"
#include "src/editor/editor_ui_util.hpp"
#include "src/render/png_encode.hpp"
#include "src/sketch/sketch_raster.hpp"
#include "src/sketch/svg_shapes.hpp"
#include "src/editor/layer_commands.hpp"
#include "src/editor/sketch_commands.hpp"
#include "src/editor/sketch_tool.hpp"
#include "src/rmi/shared/ids.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/sketch_layer.hpp"
#include "src/server/genie_context.hpp"
#include "src/sketch/sketch_palette.hpp"
#include "src/sketch/sketch_symbols.hpp"

#include <ui/ui_importer.hpp>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>

namespace bdg::genie {

using namespace bdg::bison;
namespace wish = bdg::wish;

namespace {

template <typename Element>
key_t wish_id_of(const Element& element) {
  return element->template as<key_t>("__wish_id"_key);
}

// One field row of a two-column table: caption left, widget right (like the
// Inspector's property rows).
struct field_row {
  const char* id;
  const char* caption;
  std::string widget; ///< JSON of the value widget (label hidden, full width).
};

/// A Table of caption | widget rows laid out like object_inspector's.
std::string field_table(const std::vector<field_row>& rows) {
  std::string out =
      "\"type\":\"Table\",\"columns\":2,\"headers\":false,\"flags\":" + std::to_string(64 | 1 | (3 << 13)) +
      ",\"children\":{\"c0\":{\"type\":\"TableColumn\",\"label\":\"Field\",\"flags\":8,\"init_width\":0.4,\"order\":0},"
      "\"c1\":{\"type\":\"TableColumn\",\"label\":\"Value\",\"flags\":8,\"init_width\":0.6,\"order\":1}";
  int order = 2;
  for (const auto& r : rows) {
    out += std::string{",\""} + r.id + "\":{\"type\":\"TableRow\",\"order\":" + std::to_string(order++) +
        ",\"children\":{\"cap\":{\"type\":\"Label\",\"text\":\"" + r.caption + "\",\"order\":0},\"w\":{" + r.widget +
        ",\"order\":1}}}";
  }
  return out + "}";
}

std::string combo_json(const char* items, int value) {
  return std::string{"\"type\":\"Combo\",\"label\":\"\",\"width\":-1,\"items\":\""} + items +
      "\",\"value\":" + std::to_string(value);
}
std::string slider_json(const char* type, double value, double lo, double hi) {
  return std::string{"\"type\":\""} + type + "\",\"label\":\"\",\"width\":-1,\"value\":" + std::to_string(value) +
      ",\"min\":" + std::to_string(lo) + ",\"max\":" + std::to_string(hi);
}
std::string input_json(const char* hint, bool enter, int max_length = 0) {
  std::string j = std::string{"\"type\":\"InputText\",\"label\":\"\",\"width\":-1,\"value\":\"\",\"hint\":\""} + hint + "\"";
  if (enter)
    j += ",\"flags\":64";
  if (max_length)
    j += ",\"max_length\":" + std::to_string(max_length);
  return j;
}

std::string build_layout() {
  std::string tools;
  const char* names[] = {"select", "pen", "line", "arrow", "rectangle", "ellipse", "polygon", "cells", "text", "symbol", "eraser"};
  const char* tips[] = {"Select and move (V)", "Freehand pen (P)", "Line; click points, double-click to finish (L)",
      "Arrow (A)", "Rectangle (R)", "Ellipse (O)", "Polygon: click points, click the first to close (G)",
      "Paint a shape cell by cell (C)", "Text (T)", "Place the chosen symbol (S)", "Eraser (X)"};
  for (int i = 0; i < 11; ++i)
    tools += std::string{i ? "," : ""} + "\"" + names[i] + "\":{\"type\":\"Button\",\"label\":\"\",\"tooltip\":\"" + tips[i] +
        "\",\"order\":" + std::to_string(i) + "}";

  auto header = [](const char* id, const char* label, int order, bool visible, const std::string& body) {
    return std::string{"\""} + id + "\":{\"type\":\"CollapsingHeader\",\"label\":\"" + label + "\",\"open\":true,\"order\":" +
        std::to_string(order) + (visible ? "" : ",\"visible\":false") + ",\"children\":{" + body + "}}";
  };
  auto table = [](const std::vector<field_row>& rows) { return "\"t\":{" + field_table(rows) + ",\"order\":0}"; };

  const std::string cells = header("h_cells", "Cells", 3, false,
      table({{"mode", "Cell tool", combo_json("Brush\\nRectangle\\nBucket fill\\nErase", 0)},
          {"brush", "Brush size", slider_json("SliderInt", 1, 1, 5)},
          {"cell_size", "Cell size", slider_json("SliderInt", 50, 4, 200)},
          {"rounded", "Rounded corners", "\"type\":\"Checkbox\",\"label\":\"\",\"value\":false"}}));
  const std::string style = header("h_style", "Style", 4, true,
      "\"stroke_lbl\":{\"type\":\"Label\",\"text\":\"Stroke\",\"order\":0},"
      "\"stroke\":{\"type\":\"WrapLayout\",\"spacing\":3.0,\"order\":1,\"children\":{\"custom\":{\"type\":\"ColorEdit\","
      "\"label\":\"##stroke\",\"value\":[0.118,0.118,0.118,1.0],\"flags\":" + std::to_string(32 | 128) + ",\"order\":100}}},"
      "\"fill_lbl\":{\"type\":\"Label\",\"text\":\"Fill\",\"order\":2},"
      "\"fill\":{\"type\":\"WrapLayout\",\"spacing\":3.0,\"order\":3,\"children\":{\"custom\":{\"type\":\"ColorEdit\","
      "\"label\":\"##fill\",\"value\":[0.0,0.0,0.0,0.0],\"flags\":" + std::to_string(32 | 128) + ",\"order\":100}}},"
      "\"t\":{" +
      field_table({{"fill_style", "Fill style", combo_json("None\\nSolid\\nHachure\\nCross-hatch", 0)},
          {"width", "Stroke width", slider_json("SliderFloat", 2.0, 1.0, 12.0)},
          {"stroke_style", "Stroke style", combo_json("Solid\\nDashed\\nDotted", 0)},
          {"roughness", "Roughness", combo_json("Architect\\nArtist\\nCartoonist", 1)},
          {"opacity", "Opacity", slider_json("SliderFloat", 1.0, 0.05, 1.0)}}) +
      ",\"order\":4}");
  const std::string symbols = header("h_symbols", "Symbols", 5, true,
      "\"t\":{" +
      field_table({{"search", "Search", input_json("tree, wall, spawn...", false)},
          {"category", "Category", combo_json("All", 0)}}) +
      ",\"order\":0},\"symbols\":{\"type\":\"WrapLayout\",\"order\":1}");
  const std::string selected = header("h_sel", "Selected", 6, false,
      "\"t\":{" +
      field_table({{"name", "Name", input_json("what you call it", true)},
          {"role", "Role", input_json("spawn_point, zone, wall...", true)},
          {"tags", "Tags", input_json("comma separated", true)},
          {"description", "Description", input_json("what it is for", true, 2000)},
          {"notes", "Notes", input_json("advice for whoever builds it", true, 2000)},
          {"text", "Text", input_json("", true, 500)},
          {"show_label", "Show name", "\"type\":\"Checkbox\",\"label\":\"\",\"value\":false"}}) +
      ",\"order\":0}");
  const std::string sketch_table = header("h_sketch", "Sketch", 1, true,
      "\"hint\":{\"type\":\"Label\",\"text\":\"\",\"order\":0},\"t\":{" +
      field_table({{"view", "View", combo_json("Ground (top, isometric)\\nSide, north\\nSide, east\\nSide, south\\nSide, west", 0) +
                                        ",\"tooltip\":\"The view this sketch is drawn for. The drawing moves to it as it is; "
                                        "for another view of the level, add another sketch.\""},
          {"onion", "Other sketches", slider_json("SliderFloat", 0.35, 0.1, 1.0)}}) + ",\"order\":1}");

  return std::string{"{\"type\":\"Window\",\"title\":\"Sketch\",\"width\":320,\"height\":640,\"children\":{\"vbox\":{\"type\":\"VerticalLayout\",\"children\":{"} +
      sketch_table + ",\"tools\":{\"type\":\"HorizontalLayout\",\"spacing\":2.0,\"order\":2,\"children\":{" + tools + "}}," + cells + "," +
      style + "," + symbols + "," + selected + "}}}}";
}

constexpr int32_t kThumb = 36;
constexpr int32_t kSymbolThumb = 56;
constexpr int32_t kSwatch = 22;

/// Icon file stem (after "sketch_") of a tool button.
std::string tool_icon_stem(const std::string& name) {
  if (name == "rectangle")
    return "rect";
  return name;
}

const std::pair<const char*, sketch_tool_kind> kTools[] = {{"select", sketch_tool_kind::select},
    {"pen", sketch_tool_kind::pen}, {"line", sketch_tool_kind::line}, {"arrow", sketch_tool_kind::arrow},
    {"rectangle", sketch_tool_kind::rectangle}, {"ellipse", sketch_tool_kind::ellipse},
    {"polygon", sketch_tool_kind::polygon}, {"cells", sketch_tool_kind::cells}, {"text", sketch_tool_kind::text},
    {"symbol", sketch_tool_kind::symbol}, {"eraser", sketch_tool_kind::eraser}};

color4 color_of(const dynamic& payload) {
  auto* v = payload.findField<std::vector<float>>("value"_key);
  if (!v || v->size() < 3)
    return {};
  return {(*v)[0], (*v)[1], (*v)[2], v->size() > 3 ? (*v)[3] : 1.0f};
}

std::string items_of(const std::vector<std::string>& names) {
  std::string out;
  for (std::size_t i = 0; i < names.size(); ++i)
    out += (i ? "\n" : "") + names[i];
  return out;
}

} // namespace

sketch_panel::sketch_panel(dynamic&& base) : form(std::move(base)) {}

sketch_panel::~sketch_panel() {
  if (!sync_ctx_)
    return;
  auto do_unsubscribe = [&](const context& gs) {
    if (gs.event_manager) {
      gs.event_manager->unsubscribe(select_sub_);
      gs.event_manager->unsubscribe(scene_sub_);
      gs.event_manager->unsubscribe(sketch_sub_);
    }
  };
  if (wish::detail::current_context) {
    do_unsubscribe(static_cast<const context&>(*wish::detail::current_context));
  } else {
    auto sess = wish::context_rlock{*sync_ctx_};
    do_unsubscribe(static_cast<const context&>(*sess));
  }
}

wish::ui_element_ptr sketch_panel::stamp(context& gs, const char* klass, const std::string& path) {
  wish::ui_element_ptr elem = wish::ui_element_ptr::create("wish"_key, key_t{hash(klass)});
  key_t id = rmi::shared::generate_id();
  ctx().put_object(id, elem);
  elem["__wish_id"_key] = id;
  stamped_ids_.push_back(id);
  gs.ui_objects[path] = elem;
  stamped_paths_.push_back(path);
  return elem;
}

void sketch_panel::clear_stamped(context& gs) {
  for (key_t id : stamped_ids_) {
    ctx().objects.erase(id.id);
    symbol_buttons_.erase(id);
    ids_.erase(id);
  }
  stamped_ids_.clear();
  for (const auto& p : stamped_paths_)
    gs.ui_objects.erase(p);
  stamped_paths_.clear();
}

void sketch_panel::on_init() {
  internal_root_key_ = next_available_key("__form_sketch_panel_");
  auto tree = wish::import_json(build_layout());
  auto& c = ctx();
  for (auto& [key, elem] : tree) {
    key_t id = rmi::shared::generate_id();
    c.put_object(id, elem);
    elem["__wish_id"_key] = id;
    scale_ui_sizes(*elem);
  }
  window_id_ = (*tree[""])["__wish_id"_key].as<key_t>();
  auto reg = [&](const char* name, const std::string& path) {
    tree.with(path, [&](const auto& e) {
      ids_[wish_id_of(e)] = name;
      w_[name] = e;
    });
  };
  reg("hint", "vbox.h_sketch.hint");
  reg("view", "vbox.h_sketch.t.view.w");
  reg("onion", "vbox.h_sketch.t.onion.w");
  for (const auto& [name, kind] : kTools) {
    (void)kind;
    reg((std::string{"tool_"} + name).c_str(), std::string{"vbox.tools."} + name);
    (*w_[std::string{"tool_"} + name])["icon"_key] = genie_icon(std::string{"sketch_"} + tool_icon_stem(name));
    (*w_[std::string{"tool_"} + name])["icon_color"_key] = std::string{"#FFFFFFFF"};
    (*w_[std::string{"tool_"} + name])["icon_size"_key] = static_cast<float>(kThumb) * 0.62f;
    (*w_[std::string{"tool_"} + name])["width"_key] = kThumb;
    (*w_[std::string{"tool_"} + name])["height"_key] = kThumb;
    scale_ui_sizes(*w_[std::string{"tool_"} + name]);
  }
  reg("h_cells", "vbox.h_cells");
  reg("mode", "vbox.h_cells.t.mode.w");
  reg("brush", "vbox.h_cells.t.brush.w");
  reg("cell_size", "vbox.h_cells.t.cell_size.w");
  reg("rounded", "vbox.h_cells.t.rounded.w");
  reg("stroke_swatches", "vbox.h_style.stroke");
  reg("fill_swatches", "vbox.h_style.fill");
  reg("stroke", "vbox.h_style.stroke.custom");
  reg("fill", "vbox.h_style.fill.custom");
  reg("fill_style", "vbox.h_style.t.fill_style.w");
  reg("width", "vbox.h_style.t.width.w");
  reg("stroke_style", "vbox.h_style.t.stroke_style.w");
  reg("roughness", "vbox.h_style.t.roughness.w");
  reg("opacity", "vbox.h_style.t.opacity.w");
  reg("search", "vbox.h_symbols.t.search.w");
  reg("category", "vbox.h_symbols.t.category.w");
  reg("symbols", "vbox.h_symbols.symbols");
  reg("h_sel", "vbox.h_sel");
  reg("name", "vbox.h_sel.t.name.w");
  reg("role", "vbox.h_sel.t.role.w");
  reg("tags", "vbox.h_sel.t.tags.w");
  reg("description", "vbox.h_sel.t.description.w");
  reg("notes", "vbox.h_sel.t.notes.w");
  reg("text", "vbox.h_sel.t.text.w");
  reg("show_label", "vbox.h_sel.t.show_label.w");
  sess().ui_objects.merge(std::move(tree), internal_root_key_);

  auto& gs = static_cast<context&>(sess());
  auto add_swatch = [&](const char* row, const std::string& base, const std::string& logical, const std::string& tip,
                        const color4& c, int32_t order) {
    auto b = stamp(gs, "Button", base);
    (*b)["label"_key] = std::string{};
    (*b)["icon"_key] = genie_icon("sketch_color");
    char hex[16];
    std::snprintf(hex, sizeof(hex), "#%02X%02X%02XFF", static_cast<int>(c.r * 255 + 0.5f), static_cast<int>(c.g * 255 + 0.5f),
        static_cast<int>(c.b * 255 + 0.5f));
    (*b)["icon_color"_key] = std::string{hex};
    (*b)["width"_key] = kSwatch;
    (*b)["height"_key] = kSwatch;
    scale_ui_sizes(*b);
    (*b)["tooltip"_key] = tip;
    (*b)["order"_key] = order;
    ids_[wish_id_of(b)] = logical;
    auto* children = w_[row]->findField<dynamic_ptr>("children"_key);
    if (children)
      (**children)[static_cast<size_t>(order)] = dynamic_ptr{b};
  };
  int32_t order = 0;
  for (const auto& sw : sketch_palette()) {
    add_swatch("stroke_swatches", internal_root_key_ + ".vbox.h_style.stroke.c_" + sw.name,
        std::string{"swatchS:"} + sw.name, std::string{"Stroke: "} + sw.name, sw.color, order);
    add_swatch("fill_swatches", internal_root_key_ + ".vbox.h_style.fill.c_" + sw.name,
        std::string{"swatchF:"} + sw.name, std::string{"Fill: "} + sw.name, sw.color, order);
    ++order;
  }
  {
    // "No fill" disc.
    auto b = stamp(gs, "Button", internal_root_key_ + ".vbox.h_style.fill.none");
    (*b)["label"_key] = std::string{"x"};
    (*b)["width"_key] = kSwatch;
    (*b)["height"_key] = kSwatch;
    scale_ui_sizes(*b);
    (*b)["tooltip"_key] = std::string{"No fill"};
    (*b)["order"_key] = order;
    ids_[wish_id_of(b)] = "swatchF:none";
    auto* children = w_["fill_swatches"]->findField<dynamic_ptr>("children"_key);
    if (children)
      (**children)[static_cast<size_t>(order)] = dynamic_ptr{b};
  }
  w_["stroke_swatches"]->refresh_children_order();
  w_["fill_swatches"]->refresh_children_order();

  library_.load({sketch_builtin_dir() / "library", gs.resource_dir / "sketch_library"});
  sketch_set_symbol_roots({sketch_builtin_dir() / "library", gs.resource_dir / "sketch_library"});

  if (gs.event_manager) {
    auto on_change = [this](context& gs, const event&) { refresh(gs); };
    select_sub_ = subscribe_locked(gs, sync_ctx_, "on_editor_select_object"_key, on_change);
    scene_sub_ = subscribe_locked(gs, sync_ctx_, "on_editor_scene_changed"_key, on_change);
    sketch_sub_ = subscribe_locked(gs, sync_ctx_, kSketchChangedChannel, on_change);
  }
  refresh_symbols(gs);
  refresh(gs);
}

/// Renders @p e's SVG to a small light-on-transparent PNG in the session
/// sandbox (`genie/sketch_thumbs_v3/`) and returns its resource-relative path
/// (a button icon), or an empty string if it cannot be drawn.
static std::string thumbnail_for(context& gs, const sketch_symbol_entry& e) {
  namespace fs = std::filesystem;
  std::string stem = e.id;
  std::replace(stem.begin(), stem.end(), ':', '_');
  const std::string rel = "genie/sketch_thumbs_v3/" + stem + ".png";
  const fs::path file = gs.resource_dir / rel;
  std::error_code ec;
  if (fs::exists(file, ec))
    return rel;
  const svg_document* doc = sketch_symbol_document(e.id);
  if (!doc)
    return {};
  // Fit the drawn content (not the whole viewBox) to the thumbnail, so the
  // picture fills its button instead of floating in margins.
  float minx = 1e9f, miny = 1e9f, maxx = -1e9f, maxy = -1e9f, pad = 0.0f;
  for (const auto& shape : doc->shapes) {
    pad = std::max(pad, shape.has_stroke ? shape.stroke_width * 0.5f : 0.0f);
    for (const auto& path : shape.paths)
      for (const auto& pt : path.points) {
        minx = std::min(minx, pt.x);
        miny = std::min(miny, pt.y);
        maxx = std::max(maxx, pt.x);
        maxy = std::max(maxy, pt.y);
      }
  }
  if (maxx < minx)
    return {};
  minx -= pad;
  miny -= pad;
  maxx += pad;
  maxy += pad;
  const float bw = std::max(1e-3f, maxx - minx), bh = std::max(1e-3f, maxy - miny);
  const float scale = 62.0f / std::max(bw, bh); // pixels per SVG unit
  svg_placement pl;
  pl.size = {doc->width * scale, doc->height * scale};
  pl.origin = {32.0f - (minx + bw * 0.5f) * scale, 32.0f - (miny + bh * 0.5f) * scale};
  pl.tint = {0.92f, 0.92f, 0.92f, 1.0f};
  pl.roughness = 0;
  pl.stroke_scale = scale; // stroke widths are in SVG units
  std::vector<sketch_prim> prims;
  build_svg_primitives(*doc, pl, prims);
  raster_image img = rasterize_sketch(prims, rect{{0, 0}, {64, 64}}, 64, {0, 0, 0, 0});
  auto png = encode_png_rgba(img.rgba.data(), img.width, img.height, img.width * 4);
  if (png.empty())
    return {};
  fs::create_directories(file.parent_path(), ec);
  std::ofstream out(file, std::ios::binary);
  out.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
  return rel;
}

void sketch_panel::refresh_symbols(context& gs) {
  // Rebuild the symbol buttons for the current search/category.
  for (auto it = symbol_buttons_.begin(); it != symbol_buttons_.end();) {
    ctx().objects.erase(it->first.id);
    ids_.erase(it->first);
    it = symbol_buttons_.erase(it);
  }
  (*w_["symbols"])["children"_key] = dynamic_ptr{key_t{0U}, {}};
  const std::string base = internal_root_key_ + ".vbox.h_symbols.symbols";
  auto found = library_.search(search_, category_);
  size_t i = 0;
  for (const auto* e : found) {
    if (i >= 120)
      break;
    auto b = stamp(gs, "Button", base + ".s" + std::to_string(i));
    (*b)["label"_key] = std::string{};
    (*b)["icon"_key] = thumbnail_for(gs, *e);
    (*b)["icon_color"_key] = std::string{"#FFFFFFFF"};
    (*b)["icon_size"_key] = static_cast<float>(kSymbolThumb) - 6.0f;
    (*b)["width"_key] = kSymbolThumb;
    (*b)["height"_key] = kSymbolThumb;
    scale_ui_sizes(*b);
    (*b)["tooltip"_key] = e->description.empty() ? e->name : e->name + ": " + e->description;
    (*b)["order"_key] = static_cast<int32_t>(i);
    symbol_buttons_[wish_id_of(b)] = e->id;
    auto* children = w_["symbols"]->findField<dynamic_ptr>("children"_key);
    (**children)[i] = dynamic_ptr{b};
    ++i;
  }
  w_["symbols"]->refresh_children_order();
  categories_ = {""};
  std::vector<std::string> names{"All"};
  for (const auto& cat : library_.categories()) {
    categories_.push_back(cat);
    names.push_back(cat);
  }
  updating_ = true;
  (*w_["category"])["items"_key] = items_of(names);
  auto pos = std::find(categories_.begin(), categories_.end(), category_);
  (*w_["category"])["value"_key] = static_cast<int32_t>(pos == categories_.end() ? 0 : pos - categories_.begin());
  updating_ = false;
}

void sketch_panel::refresh(context& gs) {
  if (!gs.editor_manager || !gs.scene_manager)
    return;
  auto& em = *gs.editor_manager;
  updating_ = true;
  scene_ptr sc = em.active_scene().id ? gs.scene_manager->find(em.active_scene()) : nullptr;
  sketch_names_.clear();
  std::string active;
  sketch_layer* active_layer = nullptr;
  if (sc) {
    active = sc->get_as<std::string>("active_sketch"_key, std::string{});
    for (auto& [name, sl] : sketch_layers(*sc)) {
      sketch_names_.push_back(name);
      if (name == active)
        active_layer = sl;
    }
  }
  std::string hint;
  if (!sc)
    hint = "Open a scene to sketch.";
  else if (sketch_names_.empty())
    hint = "No sketch yet: press New (or Create > Sketch Layer).";
  else if (active_layer && !active_layer->visible())
    hint = "The active sketch is hidden: tick Visible to draw.";
  else if (active_layer && active_layer->locked())
    hint = "The active sketch is locked.";
  else if (!em.sketch_mode())
    hint = "Sketch mode is off (View > Sketch Mode, K).";
  else
    hint = em.sketch().status();
  (*w_["hint"])["text"_key] = hint;
  (*w_["onion"])["value"_key] = em.sketch_inactive_alpha();
  // Without a sketch: the view a new one would get.
  const sketch_plane plane = active_layer ? active_layer->plane() : sc ? active_sketch_plane(em, *sc) : sketch_plane{};
  (*w_["view"])["value"_key] = static_cast<int32_t>(plane.view);

  auto& tool = em.sketch();
  for (const auto& [name, kind] : kTools)
    (*w_[std::string{"tool_"} + name])["checked"_key] = tool.tool() == kind && em.sketch_mode();
  (*w_["h_cells"])["visible"_key] = tool.tool() == sketch_tool_kind::cells;
  (*w_["mode"])["value"_key] = static_cast<int32_t>(tool.cell_mode());
  (*w_["brush"])["value"_key] = tool.brush_size();
  (*w_["cell_size"])["value"_key] = static_cast<int32_t>(tool.cell_size());
  (*w_["rounded"])["value"_key] = tool.rounded_corners();

  // Style shows the selected element's values, else the defaults.
  color4 stroke = tool.style().stroke_color, fill = tool.style().fill_color;
  int fill_style = static_cast<int>(tool.style().fill_style), stroke_style = static_cast<int>(tool.style().stroke_style);
  int rough = tool.style().roughness;
  float width = tool.style().stroke_width, opacity = tool.style().opacity;
  auto ss = em.sketch_selection();
  sketch_element* sel = nullptr;
  if (sc && !ss.ids.empty())
    if (auto* sl = find_sketch_layer_by_key(*sc, ss.layer_key))
      sel = sl->find_element(ss.ids.front());
  if (sel) {
    stroke = sel->stroke_color();
    fill = sel->fill_color();
    fill_style = static_cast<int>(sel->fill_style());
    stroke_style = static_cast<int>(sel->stroke_style());
    rough = sel->roughness();
    width = sel->get_as<float>("stroke_width"_key, 2.0f);
    opacity = sel->get_as<float>("opacity"_key, 1.0f);
  }
  (*w_["stroke"])["value"_key] = std::vector<float>{stroke.r, stroke.g, stroke.b, stroke.a};
  (*w_["fill"])["value"_key] = std::vector<float>{fill.r, fill.g, fill.b, fill.a};
  (*w_["fill_style"])["value"_key] = fill_style;
  (*w_["stroke_style"])["value"_key] = stroke_style;
  (*w_["roughness"])["value"_key] = rough;
  (*w_["width"])["value"_key] = width;
  (*w_["opacity"])["value"_key] = opacity;

  (*w_["h_sel"])["visible"_key] = sel != nullptr;
  if (sel) {
    (*w_["name"])["value"_key] = sel->name();
    (*w_["role"])["value"_key] = sel->role();
    (*w_["tags"])["value"_key] = sel->get_as<std::string>("tags"_key, std::string{});
    (*w_["description"])["value"_key] = sel->get_as<std::string>("description"_key, std::string{});
    (*w_["notes"])["value"_key] = sel->get_as<std::string>("notes"_key, std::string{});
    (*w_["text"])["value"_key] = sel->get_as<std::string>("text"_key, std::string{});
    (*w_["text"])["visible"_key] = sel->kind() == sketch_kind::Text;
    (*w_["show_label"])["value"_key] = sel->get_as<bool>("show_label"_key, false);
  }
  updating_ = false;
}

void sketch_panel::on_event(key_t widget_id, key_t event_name, const dynamic& payload) {
  auto sess = wish::context_wlock{*sync_ctx_};
  dispatch_scope scope{*sess};
  auto& gs = static_cast<context&>(*sess);
  if (widget_id == window_id_ && event_name == "closed"_key) {
    remove_internal_objects();
    return;
  }
  if (!gs.editor_manager || updating_)
    return;
  auto& em = *gs.editor_manager;
  auto& tool = em.sketch();
  scene_ptr sc = em.active_scene().id && gs.scene_manager ? gs.scene_manager->find(em.active_scene()) : nullptr;

  // Symbol palette.
  if (event_name == "clicked"_key) {
    tool.commit_style_live(gs, em);
    if (auto s = symbol_buttons_.find(widget_id); s != symbol_buttons_.end()) {
      if (const auto* e = library_.find(s->second)) {
        auto& choice = tool.symbol();
        choice.id = e->id;
        choice.size = {e->default_size[0], e->default_size[1]};
        choice.name = e->name;
        choice.role = e->default_role;
        std::string tags;
        for (std::size_t i = 0; i < e->tags.size(); ++i)
          tags += (i ? ", " : "") + e->tags[i];
        choice.tags = tags;
        choice.description = e->description;
        em.set_sketch_mode(true);
        tool.set_tool(sketch_tool_kind::symbol);
      }
      refresh(gs);
      return;
    }
  }
  auto it = ids_.find(widget_id);
  if (it == ids_.end())
    return;
  const std::string& name = it->second;

  if (event_name == "clicked"_key) {
    if (name.rfind("tool_", 0) == 0) {
      for (const auto& [n, kind] : kTools)
        if (name == std::string{"tool_"} + n) {
          em.set_sketch_mode(true);
          tool.set_tool(kind);
        }
    } else if (name.rfind("swatchS:", 0) == 0 || name.rfind("swatchF:", 0) == 0) {
      const bool stroke = name[6] == 'S';
      const std::string which = name.substr(8);
      sketch_style_change ch;
      color4 c;
      if (which == "none") {
        ch.fill_color = color4{0, 0, 0, 0};
        ch.fill_style = sketch_fill_style::None;
      } else if (sketch_color_by_name(which, c)) {
        if (stroke)
          ch.stroke_color = c;
        else
          ch.fill_color = color4{c.r, c.g, c.b, 0.6f};
      }
      tool.apply_style(gs, em, ch);
    }
    refresh(gs);
    return;
  }
  if (event_name == "committed"_key) {
    // A slider/picker drag ended: one undo step for the whole drag.
    tool.commit_style_live(gs, em);
    refresh(gs);
    return;
  }
  if (event_name != "changed"_key)
    return;

  if (name == "view") {
    const auto view = static_cast<sketch_view>(std::clamp(payload.get_as<int32_t>("value"_key, 0), 0, 4));
    auto* sl = sc ? find_sketch_layer(*sc, sc->get_as<std::string>("active_sketch"_key, std::string{})) : nullptr;
    if (sl && sl->plane().view != view) {
      tool.cancel(gs, em); // a gesture's points belong to the old sheet
      em.execute(gs, std::make_unique<set_sketch_plane_command>(
                         em.active_scene(), *sketch_layer_key(*sc, sl), sketch_plane_for(em, *sc, view)));
    }
  } else if (name == "onion") {
    em.set_sketch_inactive_alpha(payload.get_as<float>("value"_key, 0.35f));
  } else if (name == "mode") {
    tool.set_cell_mode(static_cast<sketch_cell_mode>(std::clamp(payload.get_as<int32_t>("value"_key, 0), 0, 3)));
  } else if (name == "brush") {
    tool.set_brush_size(payload.get_as<int32_t>("value"_key, 1));
  } else if (name == "cell_size") {
    tool.set_cell_size(static_cast<float>(payload.get_as<int32_t>("value"_key, 50)));
  } else if (name == "rounded") {
    sketch_style_change ch;
    ch.rounded_corners = payload.get_as<bool>("value"_key, false);
    tool.apply_style(gs, em, ch);
  } else if (name == "stroke") {
    sketch_style_change ch;
    ch.stroke_color = color_of(payload);
    tool.apply_style_live(gs, em, ch);
    return;
  } else if (name == "fill") {
    sketch_style_change ch;
    ch.fill_color = color_of(payload);
    tool.apply_style_live(gs, em, ch);
    return;
  } else if (name == "fill_style") {
    sketch_style_change ch;
    ch.fill_style = static_cast<sketch_fill_style>(std::clamp(payload.get_as<int32_t>("value"_key, 0), 0, 3));
    tool.apply_style(gs, em, ch);
  } else if (name == "width") {
    sketch_style_change ch;
    ch.stroke_width = payload.get_as<float>("value"_key, 2.0f);
    tool.apply_style_live(gs, em, ch);
    return; // a drag fires many events: no full panel refresh
  } else if (name == "stroke_style") {
    sketch_style_change ch;
    ch.stroke_style = static_cast<sketch_stroke_style>(std::clamp(payload.get_as<int32_t>("value"_key, 0), 0, 2));
    tool.apply_style(gs, em, ch);
  } else if (name == "roughness") {
    sketch_style_change ch;
    ch.roughness = std::clamp(payload.get_as<int32_t>("value"_key, 1), 0, 2);
    tool.apply_style(gs, em, ch);
  } else if (name == "opacity") {
    sketch_style_change ch;
    ch.opacity = payload.get_as<float>("value"_key, 1.0f);
    tool.apply_style_live(gs, em, ch);
    return; // a drag fires many events: no full panel refresh
  } else if (name == "search") {
    search_ = payload.get_as<std::string>("value"_key, std::string{});
    refresh_symbols(gs);
  } else if (name == "category") {
    int32_t i = payload.get_as<int32_t>("value"_key, 0);
    category_ = i > 0 && static_cast<size_t>(i) < categories_.size() ? categories_[static_cast<size_t>(i)] : std::string{};
    refresh_symbols(gs);
  } else if (name == "name" || name == "role" || name == "tags" || name == "description" || name == "notes" ||
             name == "text") {
    tool.set_text_field(gs, em, name, payload.get_as<std::string>("value"_key, std::string{}));
  } else if (name == "show_label") {
    tool.set_text_field(gs, em, "show_label", payload.get_as<bool>("value"_key, false) ? "true" : "false");
  }
  refresh(gs);
}

void register_sketch_panel() {
  auto proto = dynamic_ptr{"SketchPanel"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("SketchPanel"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(
      "The sketch list, tools, style, symbol palette and the selected element's meaning fields. "
      "See spec/32_sketch_layer/DESIGN.md section 6.3."));
  dynamic::addClass("genie"_key, std::move(proto), key_t{0U},
      dynamic::make_factory<sketch_panel>("genie"_key, "SketchPanel"_key));
}

} // namespace bdg::genie
