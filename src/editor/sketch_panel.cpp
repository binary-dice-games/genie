// MIT License © 2026 Binary Dice Games
/// @file sketch_panel.cpp
/// @brief The editor's Sketch panel (spec/32_sketch_layer/DESIGN.md 6.3).
#include "src/editor/sketch_panel.hpp"

#include "src/editor/editor_icons.hpp"
#include "src/editor/editor_ui_util.hpp"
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
#include <filesystem>

namespace bdg::genie {

using namespace bdg::bison;
namespace wish = bdg::wish;

namespace {

template <typename Element>
key_t wish_id_of(const Element& element) {
  return element->template as<key_t>("__wish_id"_key);
}

// Unpositioned, so it docks (EditorShell's DockLayout places it).
constexpr const char* kLayout = R"JSON({
  "type": "Window", "title": "Sketch", "width": 320, "height": 640,
  "children": {
    "vbox": { "type": "VerticalLayout", "children": {
      "hint": { "type": "Label", "text": "", "order": 0 },
      "sk_row": { "type": "HorizontalLayout", "spacing": 4.0, "order": 1, "children": {
        "sketch": { "type": "Combo", "label": "##sketch", "items": "", "value": 0, "order": 0 },
        "add": { "type": "Button", "label": "New", "tooltip": "Add a sketch to this scene", "order": 1 },
        "del": { "type": "Button", "label": "Delete", "tooltip": "Delete this sketch", "order": 2 }
      } },
      "flags": { "type": "HorizontalLayout", "spacing": 8.0, "order": 2, "children": {
        "visible": { "type": "Checkbox", "label": "Visible", "value": true, "order": 0 },
        "locked": { "type": "Checkbox", "label": "Locked", "value": false, "order": 1 }
      } },
      "onion": { "type": "SliderFloat", "label": "Other sketches", "value": 0.35, "min": 0.1, "max": 1.0, "order": 3 },
      "tools_label": { "type": "Label", "text": "Tools", "order": 4 },
      "tools": { "type": "WrapLayout", "order": 5, "children": {
        "select": { "type": "Button", "label": "Select", "tooltip": "Select and move (V)", "order": 0 },
        "pen": { "type": "Button", "label": "Pen", "tooltip": "Freehand (P)", "order": 1 },
        "line": { "type": "Button", "label": "Line", "tooltip": "Line; click points, double-click to finish (L)", "order": 2 },
        "arrow": { "type": "Button", "label": "Arrow", "tooltip": "Arrow (A)", "order": 3 },
        "rectangle": { "type": "Button", "label": "Rect", "tooltip": "Rectangle (R)", "order": 4 },
        "ellipse": { "type": "Button", "label": "Ellipse", "tooltip": "Ellipse (O)", "order": 5 },
        "polygon": { "type": "Button", "label": "Polygon", "tooltip": "Polygon: click points, click the first to close (G)", "order": 6 },
        "cells": { "type": "Button", "label": "Cells", "tooltip": "Paint a shape cell by cell (C)", "order": 7 },
        "text": { "type": "Button", "label": "Text", "tooltip": "Text (T)", "order": 8 },
        "symbol": { "type": "Button", "label": "Symbol", "tooltip": "Place the chosen symbol (S)", "order": 9 },
        "eraser": { "type": "Button", "label": "Eraser", "tooltip": "Erase elements (X)", "order": 10 }
      } },
      "cells_box": { "type": "VerticalLayout", "visible": false, "order": 6, "children": {
        "mode": { "type": "Combo", "label": "Cell tool", "items": "Brush\nRectangle\nBucket fill\nErase", "value": 0, "order": 0 },
        "brush": { "type": "SliderInt", "label": "Brush size", "value": 1, "min": 1, "max": 5, "order": 1 },
        "cell_size": { "type": "SliderInt", "label": "Cell size", "value": 50, "min": 4, "max": 200, "order": 2 },
        "rounded": { "type": "Checkbox", "label": "Rounded corners", "value": false, "order": 3 }
      } },
      "style_label": { "type": "Label", "text": "Style", "order": 7 },
      "swatches": { "type": "WrapLayout", "order": 8 },
      "stroke": { "type": "ColorEdit", "label": "Stroke", "value": [0.118, 0.118, 0.118, 1.0], "order": 9 },
      "fill": { "type": "ColorEdit", "label": "Fill", "value": [0.0, 0.0, 0.0, 0.0], "order": 10 },
      "fill_style": { "type": "Combo", "label": "Fill style", "items": "None\nSolid\nHachure\nCross-hatch", "value": 0, "order": 11 },
      "width": { "type": "SliderFloat", "label": "Stroke width", "value": 2.0, "min": 1.0, "max": 12.0, "order": 12 },
      "stroke_style": { "type": "Combo", "label": "Stroke style", "items": "Solid\nDashed\nDotted", "value": 0, "order": 13 },
      "roughness": { "type": "Combo", "label": "Roughness", "items": "Architect\nArtist\nCartoonist", "value": 1, "order": 14 },
      "opacity": { "type": "SliderFloat", "label": "Opacity", "value": 1.0, "min": 0.05, "max": 1.0, "order": 15 },
      "sym_label": { "type": "Label", "text": "Symbols", "order": 16 },
      "search": { "type": "InputText", "label": "Search", "value": "", "hint": "tree, wall, spawn...", "order": 17 },
      "category": { "type": "Combo", "label": "Category", "items": "All", "value": 0, "order": 18 },
      "symbols": { "type": "WrapLayout", "order": 19 },
      "sel_label": { "type": "Label", "text": "Selected", "order": 20 },
      "sel_box": { "type": "VerticalLayout", "visible": false, "order": 21, "children": {
        "name": { "type": "InputText", "label": "Name", "value": "", "hint": "what you call it", "flags": "EnterReturnsTrue", "order": 0 },
        "role": { "type": "InputText", "label": "Role", "value": "", "hint": "spawn_point, zone, wall...", "flags": "EnterReturnsTrue", "order": 1 },
        "tags": { "type": "InputText", "label": "Tags", "value": "", "hint": "comma separated", "flags": "EnterReturnsTrue", "order": 2 },
        "description": { "type": "InputText", "label": "Description", "value": "", "hint": "what it is for (Enter to apply)", "flags": "EnterReturnsTrue", "max_length": 2000, "order": 3 },
        "notes": { "type": "InputText", "label": "Notes", "value": "", "hint": "advice for whoever builds it", "flags": "EnterReturnsTrue", "max_length": 2000, "order": 4 },
        "text": { "type": "InputText", "label": "Text", "value": "", "flags": "EnterReturnsTrue", "max_length": 500, "order": 5 },
        "show_label": { "type": "Checkbox", "label": "Show name on canvas", "value": false, "order": 6 }
      } }
    } }
  }
})JSON";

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
  auto tree = wish::import_json(kLayout);
  auto& c = ctx();
  for (auto& [key, elem] : tree) {
    key_t id = rmi::shared::generate_id();
    c.put_object(id, elem);
    elem["__wish_id"_key] = id;
  }
  window_id_ = (*tree[""])["__wish_id"_key].as<key_t>();
  auto reg = [&](const char* name, const std::string& path) {
    tree.with(path, [&](const auto& e) {
      ids_[wish_id_of(e)] = name;
      w_[name] = e;
    });
  };
  reg("hint", "vbox.hint");
  reg("sketch", "vbox.sk_row.sketch");
  reg("add", "vbox.sk_row.add");
  reg("del", "vbox.sk_row.del");
  reg("visible", "vbox.flags.visible");
  reg("locked", "vbox.flags.locked");
  reg("onion", "vbox.onion");
  for (const auto& [name, kind] : kTools) {
    (void)kind;
    reg((std::string{"tool_"} + name).c_str(), std::string{"vbox.tools."} + name);
  }
  reg("cells_box", "vbox.cells_box");
  reg("mode", "vbox.cells_box.mode");
  reg("brush", "vbox.cells_box.brush");
  reg("cell_size", "vbox.cells_box.cell_size");
  reg("rounded", "vbox.cells_box.rounded");
  reg("swatches", "vbox.swatches");
  reg("stroke", "vbox.stroke");
  reg("fill", "vbox.fill");
  reg("fill_style", "vbox.fill_style");
  reg("width", "vbox.width");
  reg("stroke_style", "vbox.stroke_style");
  reg("roughness", "vbox.roughness");
  reg("opacity", "vbox.opacity");
  reg("search", "vbox.search");
  reg("category", "vbox.category");
  reg("symbols", "vbox.symbols");
  reg("sel_box", "vbox.sel_box");
  reg("name", "vbox.sel_box.name");
  reg("role", "vbox.sel_box.role");
  reg("tags", "vbox.sel_box.tags");
  reg("description", "vbox.sel_box.description");
  reg("notes", "vbox.sel_box.notes");
  reg("text", "vbox.sel_box.text");
  reg("show_label", "vbox.sel_box.show_label");
  sess().ui_objects.merge(std::move(tree), internal_root_key_);

  auto& gs = static_cast<context&>(sess());
  const std::string base = internal_root_key_ + ".vbox.swatches";
  int32_t order = 0;
  for (const auto& sw : sketch_palette()) {
    auto b = stamp(gs, "Button", base + ".c_" + sw.name);
    (*b)["label"_key] = std::string{sw.name};
    (*b)["tooltip"_key] = "Stroke color: " + std::string{sw.name} + " (Shift+click sets the fill)";
    (*b)["order"_key] = order++;
    ids_[wish_id_of(b)] = std::string{"swatch:"} + sw.name;
    auto* children = w_["swatches"]->findField<dynamic_ptr>("children"_key);
    if (children)
      (**children)[static_cast<size_t>(order - 1)] = dynamic_ptr{b};
  }
  w_["swatches"]->refresh_children_order();

  library_.load({sketch_builtin_dir() / "library", gs.resource_dir / "sketch_library"});
  sketch_set_symbol_roots({sketch_builtin_dir() / "library", gs.resource_dir / "sketch_library"});

  if (gs.event_manager) {
    auto on_change = [this](const event&) {
      auto sess_lock = wish::context_wlock{*sync_ctx_};
      dispatch_scope scope{*sess_lock};
      refresh(static_cast<context&>(*sess_lock));
    };
    select_sub_ = gs.event_manager->subscribe("on_editor_select_object"_key, on_change);
    scene_sub_ = gs.event_manager->subscribe("on_editor_scene_changed"_key, on_change);
    sketch_sub_ = gs.event_manager->subscribe(kSketchChangedChannel, on_change);
  }
  refresh_symbols(gs);
  refresh(gs);
}

void sketch_panel::refresh_symbols(context& gs) {
  // Rebuild the symbol buttons for the current search/category.
  for (auto it = symbol_buttons_.begin(); it != symbol_buttons_.end();) {
    ctx().objects.erase(it->first.id);
    ids_.erase(it->first);
    it = symbol_buttons_.erase(it);
  }
  (*w_["symbols"])["children"_key] = dynamic_ptr{key_t{0U}, {}};
  const std::string base = internal_root_key_ + ".vbox.symbols";
  auto found = library_.search(search_, category_);
  size_t i = 0;
  for (const auto* e : found) {
    if (i >= 120)
      break;
    auto b = stamp(gs, "Button", base + ".s" + std::to_string(i));
    (*b)["label"_key] = e->name;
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
  (*w_["sketch"])["items"_key] = items_of(sketch_names_);
  auto it = std::find(sketch_names_.begin(), sketch_names_.end(), active);
  (*w_["sketch"])["value"_key] = static_cast<int32_t>(it == sketch_names_.end() ? 0 : it - sketch_names_.begin());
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
  (*w_["visible"])["value"_key] = active_layer ? active_layer->visible() : true;
  (*w_["locked"])["value"_key] = active_layer ? active_layer->locked() : false;
  (*w_["onion"])["value"_key] = em.sketch_inactive_alpha();

  auto& tool = em.sketch();
  for (const auto& [name, kind] : kTools)
    (*w_[std::string{"tool_"} + name])["checked"_key] = tool.tool() == kind && em.sketch_mode();
  (*w_["cells_box"])["visible"_key] = tool.tool() == sketch_tool_kind::cells;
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

  (*w_["sel_box"])["visible"_key] = sel != nullptr;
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
    } else if (name.rfind("swatch:", 0) == 0) {
      color4 c;
      if (sketch_color_by_name(name.substr(7), c)) {
        sketch_style_change ch;
        ch.stroke_color = c;
        tool.apply_style(gs, em, ch);
      }
    } else if (name == "add" && sc) {
      auto cmd = std::make_unique<create_sketch_layer_command>(em.active_scene(), "Sketch");
      auto* raw = cmd.get();
      if (em.execute(gs, std::move(cmd)))
        (*sc)["active_sketch"_key] = raw->used_name();
    } else if (name == "del" && sc) {
      std::string active = sc->get_as<std::string>("active_sketch"_key, std::string{});
      if (auto* l = active.empty() ? nullptr : find_sketch_layer(*sc, active))
        if (auto k = sketch_layer_key(*sc, l))
          em.execute(gs, std::make_unique<remove_layer_command>(em.active_scene(), *k));
    }
    refresh(gs);
    return;
  }
  if (event_name != "changed"_key)
    return;

  if (name == "sketch" && sc) {
    int32_t i = payload.get_as<int32_t>("value"_key, 0);
    if (i >= 0 && static_cast<size_t>(i) < sketch_names_.size()) {
      (*sc)["active_sketch"_key] = sketch_names_[static_cast<size_t>(i)];
      em.set_sketch_selection(em.active_scene(), key_t{0U}, {});
    }
  } else if ((name == "visible" || name == "locked") && sc) {
    std::string active = sc->get_as<std::string>("active_sketch"_key, std::string{});
    if (!active.empty()) {
      dynamic value;
      value[key_t{name}] = payload.get_as<bool>("value"_key, true);
      if (auto* l = find_sketch_layer(*sc, active))
        if (auto k = sketch_layer_key(*sc, l))
          em.execute(gs, std::make_unique<set_layer_field_command>(em.active_scene(), *k, key_t{name}, std::move(value)));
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
    tool.apply_style(gs, em, ch);
  } else if (name == "fill") {
    sketch_style_change ch;
    ch.fill_color = color_of(payload);
    tool.apply_style(gs, em, ch);
  } else if (name == "fill_style") {
    sketch_style_change ch;
    ch.fill_style = static_cast<sketch_fill_style>(std::clamp(payload.get_as<int32_t>("value"_key, 0), 0, 3));
    tool.apply_style(gs, em, ch);
  } else if (name == "width") {
    sketch_style_change ch;
    ch.stroke_width = payload.get_as<float>("value"_key, 2.0f);
    tool.apply_style(gs, em, ch);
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
    tool.apply_style(gs, em, ch);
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
