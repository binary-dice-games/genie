// MIT License © 2026 Binary Dice Games
/// @file tileset_editor_window.cpp
/// @brief The editor's Tileset panel (spec/29_tilemaps/DESIGN.md section 6.3).

#include "src/editor/tileset_editor_window.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/editor/editor_command.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/editor_ui_util.hpp"
#include "src/editor/tile_palette_window.hpp"
#include "src/logging/genie_log.hpp"
#include "src/rmi/shared/ids.hpp"
#include "src/server/genie_context.hpp"

#include <ui/ui_importer.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <filesystem>
#include <sstream>

namespace bdg::genie {

using namespace bdg::bison;
namespace wish = bdg::wish;

namespace {

template <typename Element>
key_t wish_id_of(const Element& element) {
  return element->template as<key_t>("__wish_id"_key);
}

constexpr int32_t kThumb = 36;

// Unpositioned, so it docks: EditorShell's DockLayout places it.
constexpr const char* kLayout = R"JSON({
  "type": "Window", "title": "Tileset", "width": 560, "height": 520,
  "children": {
    "vbox": { "type": "VerticalLayout", "children": {
      "path": { "type": "Label", "text": "No tileset open.", "order": 0 },
      "new": { "type": "VerticalLayout", "order": 1, "children": {
        "title": { "type": "Label", "text": "New tileset", "order": 0 },
        "path": { "type": "InputText", "label": "Path", "value": "tilesets/new.tileset", "order": 1 },
        "atlas": { "type": "Combo", "label": "Atlas", "items": "", "value": 0, "order": 2 },
        "grid": { "type": "Combo", "label": "Grid", "items": "Orthogonal\nIsometric\nHexagonal (pointy)\nHexagonal (flat)", "value": 0, "order": 3 },
        "tile_w": { "type": "DragInt", "label": "Tile width (px)", "value": 32, "min": 1, "max": 1024, "order": 4 },
        "tile_h": { "type": "DragInt", "label": "Tile height (px)", "value": 32, "min": 1, "max": 1024, "order": 5 },
        "create": { "type": "Button", "label": "Create Tileset", "order": 6 }
      } },
      "tabs": { "type": "TabBar", "id": "##tileset_tabs", "visible": false, "order": 2, "children": {
        "terrains": { "type": "TabItem", "label": "Terrains", "order": 0, "children": {
          "list": { "type": "VerticalLayout", "order": 0 },
          "add": { "type": "HorizontalLayout", "spacing": 4.0, "order": 1, "children": {
            "name": { "type": "InputText", "label": "##terrain_name", "hint": "New terrain name", "width": 160, "order": 0 },
            "terrain": { "type": "Button", "label": "Add Terrain", "order": 1 },
            "stamp": { "type": "Button", "label": "Add Stamp", "order": 2 }
          } },
          "images": { "type": "HorizontalLayout", "spacing": 4.0, "order": 2, "children": {
            "image": { "type": "Combo", "label": "##image", "items": "", "value": 0, "width": 200, "order": 0 },
            "add": { "type": "Button", "label": "Add Image to Group", "order": 1 }
          } },
          "remove": { "type": "Button", "label": "Remove Selected", "order": 3 }
        } },
        "transitions": { "type": "TabItem", "label": "Transitions", "order": 1, "children": {
          "a": { "type": "Combo", "label": "A", "items": "", "value": 0, "order": 0 },
          "b": { "type": "Combo", "label": "B", "items": "", "value": 0, "order": 1 },
          "pattern": { "type": "InputText", "label": "Image pattern", "value": "edge-{a}-{b}-{bits:02}", "order": 2 },
          "fill": { "type": "Button", "label": "Fill from Names", "order": 3 },
          "missing": { "type": "Label", "text": "", "order": 4 },
          "slots": { "type": "WrapLayout", "order": 5 },
          "assign": { "type": "Button", "label": "Assign Image to Selected Slot", "order": 6 }
        } },
        "stamps": { "type": "TabItem", "label": "Stamps", "order": 2, "children": {
          "list": { "type": "VerticalLayout", "order": 0 },
          "slices": { "type": "HorizontalLayout", "spacing": 4.0, "order": 1, "children": {
            "source": { "type": "Combo", "label": "##slices", "items": "", "value": 0, "width": 200, "order": 0 },
            "add": { "type": "Button", "label": "Add Stamp from Slices", "order": 1 },
            "variant": { "type": "Button", "label": "Add as Variant", "order": 2 }
          } },
          "anchor_x": { "type": "DragInt", "label": "Anchor column", "value": 0, "min": 0, "max": 64, "order": 2 },
          "anchor_y": { "type": "DragInt", "label": "Anchor row", "value": 0, "min": 0, "max": 64, "order": 3 }
        } },
        "properties": { "type": "TabItem", "label": "Properties", "order": 3, "children": {
          "schema": { "type": "VerticalLayout", "order": 0 },
          "add": { "type": "HorizontalLayout", "spacing": 4.0, "order": 1, "children": {
            "name": { "type": "InputText", "label": "##prop_name", "hint": "New property", "width": 140, "order": 0 },
            "type": { "type": "Combo", "label": "##prop_type", "items": "bool\nint\nfloat\nstring\nkey\nfloat_list", "value": 0, "width": 90, "order": 1 },
            "add": { "type": "Button", "label": "Add Property", "order": 2 }
          } },
          "target": { "type": "Label", "text": "", "order": 2 },
          "values": { "type": "VerticalLayout", "order": 3 }
        } }
      } }
    } }
  }
})JSON";

std::string thumbnail_of(const std::string& atlas_path, const std::string& image) {
  std::filesystem::path p{atlas_path};
  return (p.parent_path() / (p.stem().string() + ".thumbnails") / (image + ".png")).generic_string();
}

std::string join(const std::vector<std::string>& items) {
  std::string out;
  for (size_t i = 0; i < items.size(); ++i)
    out += (i ? "\n" : "") + items[i];
  return out;
}

const char* const kTypeNames[] = {"bool", "int", "float", "string", "key", "float_list"};

std::string value_text(const tile_property_value& v) {
  return std::visit(
      [](const auto& x) -> std::string {
        using T = std::decay_t<decltype(x)>;
        std::ostringstream o;
        if constexpr (std::is_same_v<T, bool>)
          o << (x ? "true" : "false");
        else if constexpr (std::is_same_v<T, std::string>)
          o << x;
        else if constexpr (std::is_same_v<T, std::vector<float>>) {
          for (size_t i = 0; i < x.size(); ++i)
            o << (i ? ", " : "") << x[i];
        } else
          o << x;
        return o.str();
      },
      v);
}

/// @brief Parses user text as a value of type @p type.
std::optional<tile_property_value> parse_value(tile_property_type type, const std::string& text) {
  try {
    switch (type) {
    case tile_property_type::Bool:
      if (text == "true" || text == "1")
        return true;
      if (text == "false" || text == "0")
        return false;
      return std::nullopt;
    case tile_property_type::Int:
      return static_cast<int32_t>(std::stol(text));
    case tile_property_type::Float:
      return std::stof(text);
    case tile_property_type::String:
    case tile_property_type::Key:
      return text;
    case tile_property_type::FloatList: {
      std::vector<float> out;
      std::stringstream ss(text);
      std::string part;
      while (std::getline(ss, part, ','))
        if (part.find_first_not_of(" \t") != std::string::npos)
          out.push_back(std::stof(part));
      return out;
    }
    }
  } catch (const std::exception&) {
  }
  return std::nullopt;
}

} // namespace

// ── Lifecycle ────────────────────────────────────────────────────────────────

tileset_editor_window::tileset_editor_window(dynamic&& base) : form(std::move(base)) {}

tileset_editor_window::~tileset_editor_window() {
  if (!sync_ctx_)
    return;
  auto do_unsubscribe = [&](const context& gs) {
    if (gs.event_manager) {
      gs.event_manager->unsubscribe(edit_sub_);
      gs.event_manager->unsubscribe(select_sub_);
      gs.event_manager->unsubscribe(scene_sub_);
    }
  };
  // Not always "outside dispatch": see hierarchy_window::~hierarchy_window().
  if (wish::detail::current_context) {
    do_unsubscribe(static_cast<const context&>(*wish::detail::current_context));
  } else {
    auto sess = wish::context_rlock{*sync_ctx_};
    do_unsubscribe(static_cast<const context&>(*sess));
  }
}

wish::ui_element_ptr tileset_editor_window::widget(const std::string& path) const {
  auto& objects = const_cast<tileset_editor_window*>(this)->sess().ui_objects;
  auto it = objects.find(internal_root_key_ + "." + path);
  return it == objects.end() ? wish::ui_element_ptr{} : it->second;
}

void tileset_editor_window::on_init() {
  internal_root_key_ = next_available_key("__form_tileset_editor_window_");
  auto tree = wish::import_json(kLayout);
  auto& c = ctx();
  for (auto& [key, elem] : tree) {
    key_t id = rmi::shared::generate_id();
    c.put_object(id, elem);
    elem["__wish_id"_key] = id;
  }
  window_id_ = (*tree[""])["__wish_id"_key].as<key_t>();
  auto on = [&](const char* path, handler h) {
    tree.with(path, [&](const auto& e) { static_handlers_[wish_id_of(e)] = std::move(h); });
  };
  auto int_of = [](const dynamic& p) { return p.get_as<int32_t>("value"_key, 0); };
  auto text_of = [](const dynamic& p) { return p.get_as<std::string>("value"_key, std::string{}); };

  // New tileset.
  on("vbox.new.path", [this, text_of](context&, const dynamic& p) { new_path_ = text_of(p); });
  on("vbox.new.atlas", [this, int_of](context&, const dynamic& p) { new_atlas_index_ = int_of(p); });
  on("vbox.new.grid", [this, int_of](context&, const dynamic& p) { new_grid_index_ = int_of(p); });
  on("vbox.new.tile_w", [this, int_of](context&, const dynamic& p) { new_tile_w_ = int_of(p); });
  on("vbox.new.tile_h", [this, int_of](context&, const dynamic& p) { new_tile_h_ = int_of(p); });
  on("vbox.new.create", [this](context& gs, const dynamic&) { create_tileset(gs); });

  // Terrains tab.
  on("vbox.tabs.terrains.add.name", [this, text_of](context&, const dynamic& p) { new_group_name_ = text_of(p); });
  auto add_group = [this](tile_group_kind kind) {
    return [this, kind](context& gs, const dynamic&) {
      std::string name = new_group_name_.empty() ? (kind == tile_group_kind::Terrain ? "terrain" : "stamp")
                                                 : new_group_name_;
      edit(gs, "Add Group", [&](tileset_asset& ts) { selected_group_ = ts.add_group(name, kind); });
    };
  };
  on("vbox.tabs.terrains.add.terrain", add_group(tile_group_kind::Terrain));
  on("vbox.tabs.terrains.add.stamp", add_group(tile_group_kind::Stamp));
  on("vbox.tabs.terrains.images.image", [this, int_of](context&, const dynamic& p) { image_index_ = int_of(p); });
  on("vbox.tabs.terrains.images.add", [this](context& gs, const dynamic&) {
    if (image_index_ < 0 || static_cast<size_t>(image_index_) >= images_.size())
      return;
    edit(gs, "Add Tile", [&](tileset_asset& ts) {
      tile_def t;
      t.image = images_[static_cast<size_t>(image_index_)];
      const tile_group* g = ts.group(selected_group_);
      if (g && g->kind == tile_group_kind::Terrain)
        t.group = g->id;
      if (atlas(gs))
        if (auto entry = atlas(gs)->find_image(t.image); entry && !entry->anim.empty())
          t.animation = entry->anim;
      selected_tile_ = ts.add_tile(t);
    });
  });
  on("vbox.tabs.terrains.remove", [this](context& gs, const dynamic&) {
    edit(gs, "Remove", [&](tileset_asset& ts) {
      if (selected_tile_ && ts.tile(selected_tile_)) {
        ts.remove_tile(selected_tile_);
        selected_tile_ = 0;
      } else if (selected_group_ && ts.group(selected_group_)) {
        ts.remove_group(selected_group_);
        selected_group_ = 0;
      }
    });
  });

  // Transitions tab.
  on("vbox.tabs.transitions.a", [this, int_of](context& gs, const dynamic& p) {
    pair_a_ = int_of(p);
    refresh(gs);
  });
  on("vbox.tabs.transitions.b", [this, int_of](context& gs, const dynamic& p) {
    pair_b_ = int_of(p);
    refresh(gs);
  });
  on("vbox.tabs.transitions.pattern", [this, text_of](context&, const dynamic& p) { pattern_ = text_of(p); });
  on("vbox.tabs.transitions.fill", [this](context& gs, const dynamic&) {
    if (static_cast<size_t>(pair_a_) >= terrain_ids_.size() || static_cast<size_t>(pair_b_) >= terrain_ids_.size())
      return;
    edit(gs, "Fill Transitions", [&](tileset_asset& ts) {
      ts.fill_transitions_from_pattern(images_, terrain_ids_[static_cast<size_t>(pair_a_)],
          terrain_ids_[static_cast<size_t>(pair_b_)], pattern_);
    });
  });
  on("vbox.tabs.transitions.assign", [this](context& gs, const dynamic&) {
    if (selected_slot_ < 0 || static_cast<size_t>(image_index_) >= images_.size() ||
        static_cast<size_t>(pair_a_) >= terrain_ids_.size() || static_cast<size_t>(pair_b_) >= terrain_ids_.size())
      return;
    edit(gs, "Assign Transition", [&](tileset_asset& ts) {
      const int n = ts.grid().vertex_count();
      tile_def t;
      t.image = images_[static_cast<size_t>(image_index_)];
      for (int i = 0; i < n; ++i)
        t.corners.push_back((selected_slot_ >> i) & 1 ? terrain_ids_[static_cast<size_t>(pair_b_)]
                                                      : terrain_ids_[static_cast<size_t>(pair_a_)]);
      selected_tile_ = ts.add_tile(t);
    });
  });

  // Stamps tab.
  on("vbox.tabs.stamps.slices.source", [this, int_of](context&, const dynamic& p) { slice_index_ = int_of(p); });
  auto add_slices = [this](bool as_variant) {
    return [this, as_variant](context& gs, const dynamic&) {
      atlas_asset* a = atlas(gs);
      if (!a || static_cast<size_t>(slice_index_) >= slices_.size())
        return;
      const std::string source = slices_[static_cast<size_t>(slice_index_)];
      edit(gs, "Add Stamp", [&](tileset_asset& ts) {
        selected_group_ = ts.add_stamp_from_slices(*a, source, source, as_variant ? selected_group_ : 0);
      });
    };
  };
  on("vbox.tabs.stamps.slices.add", add_slices(false));
  on("vbox.tabs.stamps.slices.variant", add_slices(true));
  auto anchor = [this, int_of](int axis) {
    return [this, int_of, axis](context& gs, const dynamic& p) {
      const int32_t v = int_of(p);
      edit(gs, "Set Anchor", [&](tileset_asset& ts) {
        const tile_group* g = ts.group(selected_group_);
        if (!g || g->kind != tile_group_kind::Stamp)
          return;
        tile_group copy = *g;
        copy.anchor[static_cast<size_t>(axis)] = std::clamp(v, 0, copy.size[static_cast<size_t>(axis)] - 1);
        ts.set_group(copy.id, copy);
      });
    };
  };
  on("vbox.tabs.stamps.anchor_x", anchor(0));
  on("vbox.tabs.stamps.anchor_y", anchor(1));

  // Properties tab.
  on("vbox.tabs.properties.add.name", [this, text_of](context&, const dynamic& p) { new_property_name_ = text_of(p); });
  on("vbox.tabs.properties.add.type", [this, int_of](context&, const dynamic& p) { new_property_type_ = int_of(p); });
  on("vbox.tabs.properties.add.add", [this](context& gs, const dynamic&) {
    if (new_property_name_.empty())
      return;
    edit(gs, "Add Property", [&](tileset_asset& ts) {
      auto schema = ts.definition().schema;
      tile_property_def p;
      p.name = new_property_name_;
      p.type = static_cast<tile_property_type>(std::clamp(new_property_type_, 0, 5));
      p.default_value = *parse_value(p.type, p.type == tile_property_type::Bool ? "false"
                                                 : p.type == tile_property_type::FloatList ? ""
                                                 : p.type == tile_property_type::String || p.type == tile_property_type::Key
                                                     ? ""
                                                     : "0");
      schema.push_back(p);
      ts.set_property_schema(schema);
    });
  });

  sess().ui_objects.merge(std::move(tree), internal_root_key_);

  auto& gs = static_cast<context&>(sess());
  if (gs.event_manager) {
    edit_sub_ = gs.event_manager->subscribe(tile_palette_window::kEditTilesetChannel, [this](const event& e) {
      auto sess_lock = wish::context_wlock{*sync_ctx_};
      dispatch_scope scope{*sess_lock};
      if (e.params)
        open(static_cast<context&>(*sess_lock), e.params->get_as<std::string>("path"_key, ""));
    });
    select_sub_ = gs.event_manager->subscribe("on_editor_select_object"_key, [this](const event&) {
      auto sess_lock = wish::context_wlock{*sync_ctx_};
      dispatch_scope scope{*sess_lock};
      auto& g = static_cast<context&>(*sess_lock);
      if (g.editor_manager)
        if (auto asset = g.editor_manager->current_asset(); asset && asset->first == "TilesetAsset")
          open(g, asset->second);
    });
    scene_sub_ = gs.event_manager->subscribe("on_editor_scene_changed"_key, [this](const event&) {
      auto sess_lock = wish::context_wlock{*sync_ctx_};
      dispatch_scope scope{*sess_lock};
      refresh(static_cast<context&>(*sess_lock));
    });
  }
  refresh(gs);
}

// ── Model access ─────────────────────────────────────────────────────────────

tileset_asset* tileset_editor_window::tileset(context& gs) const {
  if (path_.empty() || !gs.asset_manager)
    return nullptr;
  auto* ts = dynamic_cast<tileset_asset*>(gs.asset_manager->find(path_, "TilesetAsset"_key).get());
  return ts && ts->state() == "loaded"_key ? ts : nullptr;
}

atlas_asset* tileset_editor_window::atlas(context& gs) const {
  tileset_asset* ts = tileset(gs);
  if (!ts)
    return nullptr;
  try {
    auto* a = dynamic_cast<atlas_asset*>(gs.asset_manager->load_sync(ts->definition().atlas, "AtlasAsset"_key).get());
    return a && a->state() == "loaded"_key ? a : nullptr;
  } catch (const std::exception&) {
    return nullptr;
  }
}

void tileset_editor_window::open(context& gs, const std::string& path) {
  if (path.empty() || !gs.asset_manager)
    return;
  try {
    gs.asset_manager->load_sync(path, "TilesetAsset"_key);
  } catch (const std::exception& e) {
    log_error(kLogEditor, std::string("cannot open tileset: ") + e.what());
    return;
  }
  if (path != path_) {
    selected_group_ = selected_tile_ = 0;
    selected_slot_ = -1;
    pair_a_ = 0;
    pair_b_ = 1;
  }
  path_ = path;
  if (auto w = widget(""))
    (*w)["focus_request"_key] = w->get_as<int32_t>("focus_request"_key, 0) + 1;
  refresh(gs);
}

void tileset_editor_window::edit(context& gs, const std::string& what, const std::function<void(tileset_asset&)>& fn) {
  try {
    edit_tileset(gs, path_, what, fn);
  } catch (const std::exception& e) {
    log_warning(kLogEditor, what + ": " + e.what());
  }
  refresh(gs);
}

void tileset_editor_window::create_tileset(context& gs) {
  if (!gs.asset_manager || new_path_.empty() || static_cast<size_t>(new_atlas_index_) >= atlases_.size())
    return;
  tileset_definition def;
  def.atlas = atlases_[static_cast<size_t>(new_atlas_index_)];
  def.grid.tile_size = {static_cast<float>(std::max(1, new_tile_w_)), static_cast<float>(std::max(1, new_tile_h_))};
  def.grid.orientation = new_grid_index_ == 1 ? tile_orientation::Isometric
      : new_grid_index_ >= 2                  ? tile_orientation::Hexagonal
                                              : tile_orientation::Orthogonal;
  def.grid.axis = new_grid_index_ == 3 ? stagger_axis::X : stagger_axis::Y;
  def.grid.hex_side = def.grid.orientation == tile_orientation::Hexagonal
      ? std::floor((def.grid.axis == stagger_axis::Y ? def.grid.tile_size.y : def.grid.tile_size.x) * 0.5f)
      : 0.0f;
  auto file = gs.asset_manager->file_path(new_path_);
  if (file.empty()) {
    log_warning(kLogEditor, "invalid tileset path " + new_path_);
    return;
  }
  try {
    auto ts = dynamic::instantiate<tileset_asset>("genie"_key, "TilesetAsset"_key);
    ts->set_definition(def);
    ts->save_to(file);
    gs.asset_manager->write_back_copy(new_path_);
  } catch (const std::exception& e) {
    log_warning(kLogEditor, std::string("cannot create tileset: ") + e.what());
    return;
  }
  open(gs, new_path_);
}

// ── Dynamic content ──────────────────────────────────────────────────────────

wish::ui_element_ptr tileset_editor_window::stamp(context& gs, const char* klass, const std::string& path,
    wish::ui_element_ptr parent, size_t index) {
  wish::ui_element_ptr elem = wish::ui_element_ptr::create("wish"_key, key_t{hash(klass)});
  key_t id = rmi::shared::generate_id();
  ctx().put_object(id, elem);
  elem["__wish_id"_key] = id;
  (*elem)["order"_key] = static_cast<int32_t>(index);
  stamped_ids_.push_back(id);
  gs.ui_objects[internal_root_key_ + "." + path] = elem;
  stamped_paths_.push_back(internal_root_key_ + "." + path);
  if (parent) {
    auto* children = parent->findField<dynamic_ptr>("children"_key);
    if (!children || !*children) {
      (*parent)["children"_key] = dynamic_ptr{key_t{0U}, {}};
      children = parent->findField<dynamic_ptr>("children"_key);
    }
    (**children)[index] = dynamic_ptr{elem};
  }
  return elem;
}

void tileset_editor_window::bind(const wish::ui_element_ptr& e, handler h) {
  handlers_[wish_id_of(e)] = std::move(h);
}

void tileset_editor_window::clear_dynamic(context& gs) {
  for (key_t id : stamped_ids_)
    ctx().objects.erase(id.id);
  stamped_ids_.clear();
  for (const auto& p : stamped_paths_)
    gs.ui_objects.erase(p);
  stamped_paths_.clear();
  handlers_.clear();
  for (const char* container : {"vbox.tabs.terrains.list", "vbox.tabs.transitions.slots", "vbox.tabs.stamps.list",
           "vbox.tabs.properties.schema", "vbox.tabs.properties.values"})
    if (auto w = widget(container))
      (*w)["children"_key] = dynamic_ptr{key_t{0U}, {}};
}

void tileset_editor_window::refresh(context& gs) {
  clear_dynamic(gs);
  tileset_asset* ts = tileset(gs);
  // Sandbox .atlas files for "New tileset".
  atlases_.clear();
  std::error_code ec;
  for (auto it = std::filesystem::recursive_directory_iterator(gs.resource_dir, ec);
       it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
    if (ec)
      break;
    if (it->is_regular_file(ec) && it->path().extension() == ".atlas")
      atlases_.push_back(std::filesystem::relative(it->path(), gs.resource_dir, ec).generic_string());
  }
  std::sort(atlases_.begin(), atlases_.end());
  if (auto w = widget("vbox.new.atlas"))
    (*w)["items"_key] = join(atlases_);

  if (auto w = widget("vbox.tabs"))
    (*w)["visible"_key] = ts != nullptr;
  if (auto w = widget("vbox.path"))
    (*w)["text"_key] = ts ? "Tileset: " + path_ + "  (" + ts->definition().atlas + ")" : std::string{"No tileset open."};
  if (!ts)
    return;
  atlas_asset* a = atlas(gs);
  images_ = a ? a->image_names() : std::vector<std::string>{};
  slices_ = a ? a->slice_sources() : std::vector<std::string>{};
  if (auto w = widget("vbox.tabs.terrains.images.image"))
    (*w)["items"_key] = join(images_);
  if (auto w = widget("vbox.tabs.stamps.slices.source"))
    (*w)["items"_key] = join(slices_);
  rebuild_terrains(gs, *ts);
  rebuild_transitions(gs, *ts);
  rebuild_stamps(gs, *ts);
  rebuild_properties(gs, *ts);
}

void tileset_editor_window::rebuild_terrains(context& gs, tileset_asset& ts) {
  auto list = widget("vbox.tabs.terrains.list");
  const auto& def = ts.definition();
  size_t row_index = 0;
  for (const auto& g : def.groups) {
    if (g.kind != tile_group_kind::Terrain)
      continue;
    const std::string row_path = "vbox.tabs.terrains.list.g" + std::to_string(g.id);
    auto row = stamp(gs, "HorizontalLayout", row_path, list, row_index++);
    auto name = stamp(gs, "Selectable", row_path + ".name", row, 0);
    (*name)["label"_key] = g.name;
    (*name)["selected"_key] = g.id == selected_group_ && !selected_tile_;
    (*name)["width"_key] = 120.0f;
    bind(name, [this, id = g.id](context& c, const dynamic&) {
      selected_group_ = id;
      selected_tile_ = 0;
      refresh(c);
    });
    size_t ti = 1;
    for (const auto& t : def.tiles) {
      if (t.group != g.id)
        continue;
      auto b = stamp(gs, "Button", row_path + ".t" + std::to_string(t.id), row, ti++);
      (*b)["label"_key] = std::string{};
      (*b)["icon"_key] = thumbnail_of(def.atlas, t.image);
      (*b)["icon_color"_key] = std::string{"#FFFFFFFF"};
      (*b)["width"_key] = kThumb;
      (*b)["height"_key] = kThumb;
      (*b)["checked"_key] = t.id == selected_tile_;
      (*b)["tooltip"_key] = t.image + " (#" + std::to_string(t.id) + ", weight " + value_text(t.weight) + ")";
      bind(b, [this, id = t.id, gid = g.id](context& c, const dynamic&) {
        selected_group_ = gid;
        selected_tile_ = id;
        refresh(c);
      });
    }
    row->refresh_children_order();
  }
  list->refresh_children_order();
}

void tileset_editor_window::rebuild_transitions(context& gs, tileset_asset& ts) {
  const auto& def = ts.definition();
  terrain_ids_.clear();
  std::vector<std::string> names;
  for (const auto& g : def.groups)
    if (g.kind == tile_group_kind::Terrain) {
      terrain_ids_.push_back(g.id);
      names.push_back(g.name);
    }
  for (const char* combo : {"vbox.tabs.transitions.a", "vbox.tabs.transitions.b"})
    if (auto w = widget(combo))
      (*w)["items"_key] = join(names);
  pair_a_ = std::clamp<int32_t>(pair_a_, 0, std::max<int32_t>(0, static_cast<int32_t>(terrain_ids_.size()) - 1));
  pair_b_ = std::clamp<int32_t>(pair_b_, 0, std::max<int32_t>(0, static_cast<int32_t>(terrain_ids_.size()) - 1));
  widget("vbox.tabs.transitions.a")->operator[]("value"_key) = pair_a_;
  widget("vbox.tabs.transitions.b")->operator[]("value"_key) = pair_b_;
  template_slots_ = missing_slots_ = 0;
  auto slots = widget("vbox.tabs.transitions.slots");
  auto missing = widget("vbox.tabs.transitions.missing");
  if (terrain_ids_.size() < 2 || pair_a_ == pair_b_) {
    (*missing)["text"_key] = std::string{"Pick two different terrains."};
    return;
  }
  const int32_t a = terrain_ids_[static_cast<size_t>(pair_a_)];
  const int32_t b = terrain_ids_[static_cast<size_t>(pair_b_)];
  const int n = ts.grid().vertex_count();
  // Patterns grouped by how many corners are B, then by bits.
  std::vector<int> order;
  for (int bits = 0; bits < (1 << n); ++bits)
    order.push_back(bits);
  std::stable_sort(order.begin(), order.end(), [](int x, int y) { return std::popcount(static_cast<unsigned>(x)) < std::popcount(static_cast<unsigned>(y)); });
  size_t index = 0;
  for (int bits : order) {
    std::vector<int32_t> corners;
    for (int i = 0; i < n; ++i)
      corners.push_back((bits >> i) & 1 ? b : a);
    const auto& cands = ts.candidates(corners);
    ++template_slots_;
    const std::string path = "vbox.tabs.transitions.slots.s" + std::to_string(bits);
    auto btn = stamp(gs, "Button", path, slots, index++);
    (*btn)["width"_key] = kThumb;
    (*btn)["height"_key] = kThumb;
    (*btn)["checked"_key] = bits == selected_slot_;
    std::string corner_text;
    for (int i = 0; i < n; ++i)
      corner_text += (bits >> i) & 1 ? 'B' : 'A';
    if (cands.empty()) {
      ++missing_slots_;
      (*btn)["label"_key] = std::string{"?"};
      (*btn)["tooltip"_key] = "corners " + corner_text + ": no tile";
    } else {
      (*btn)["label"_key] = std::string{};
      (*btn)["icon"_key] = thumbnail_of(def.atlas, ts.tile(cands.front().id)->image);
      (*btn)["icon_color"_key] = std::string{"#FFFFFFFF"};
      (*btn)["tooltip"_key] = "corners " + corner_text + ": " + std::to_string(cands.size()) + " tile(s)";
    }
    bind(btn, [this, bits](context& c, const dynamic&) {
      selected_slot_ = bits;
      refresh(c);
    });
  }
  slots->refresh_children_order();
  (*missing)["text"_key] = std::to_string(missing_slots_) + " of " + std::to_string(template_slots_) +
      " corner patterns have no tile (corner order: " + (n == 6 ? "clockwise from the first vertex" : "TL, TR, BR, BL") +
      ").";
}

void tileset_editor_window::rebuild_stamps(context& gs, tileset_asset& ts) {
  auto list = widget("vbox.tabs.stamps.list");
  const auto& def = ts.definition();
  size_t row_index = 0;
  for (const auto& g : def.groups) {
    if (g.kind != tile_group_kind::Stamp)
      continue;
    const std::string row_path = "vbox.tabs.stamps.list.g" + std::to_string(g.id);
    auto row = stamp(gs, "VerticalLayout", row_path, list, row_index++);
    auto name = stamp(gs, "Selectable", row_path + ".name", row, 0);
    (*name)["label"_key] = g.name + "  (" + std::to_string(g.size[0]) + "x" + std::to_string(g.size[1]) + ", " +
        std::to_string(g.variants.size()) + " variant(s))";
    (*name)["selected"_key] = g.id == selected_group_;
    bind(name, [this, id = g.id](context& c, const dynamic&) {
      selected_group_ = id;
      selected_tile_ = 0;
      refresh(c);
    });
    if (g.id != selected_group_ || g.variants.empty())
      continue;
    // The first variant's pieces as a grid; click one to edit its
    // properties.
    const auto& layout = g.variants.front();
    for (int32_t r = 0; r < g.size[1]; ++r) {
      auto line = stamp(gs, "HorizontalLayout", row_path + ".r" + std::to_string(r), row, static_cast<size_t>(r) + 1);
      (*line)["spacing"_key] = 1.0f;
      for (int32_t col = 0; col < g.size[0]; ++col) {
        const int32_t id = layout[static_cast<size_t>(r * g.size[0] + col)];
        auto b = stamp(gs, "Button", row_path + ".r" + std::to_string(r) + ".c" + std::to_string(col), line,
            static_cast<size_t>(col));
        (*b)["width"_key] = kThumb;
        (*b)["height"_key] = kThumb;
        (*b)["label"_key] = std::string{id ? "" : " "};
        (*b)["checked"_key] = (id && id == selected_tile_) || (r == g.anchor[1] && col == g.anchor[0] && !selected_tile_);
        if (const tile_def* t = ts.tile(id)) {
          (*b)["icon"_key] = thumbnail_of(def.atlas, t->image);
          (*b)["icon_color"_key] = std::string{"#FFFFFFFF"};
          (*b)["tooltip"_key] = t->image + (r == g.anchor[1] && col == g.anchor[0] ? " (anchor)" : "");
          bind(b, [this, id](context& c, const dynamic&) {
            selected_tile_ = id;
            refresh(c);
          });
        }
      }
      line->refresh_children_order();
    }
    row->refresh_children_order();
    widget("vbox.tabs.stamps.anchor_x")->operator[]("value"_key) = g.anchor[0];
    widget("vbox.tabs.stamps.anchor_y")->operator[]("value"_key) = g.anchor[1];
  }
  list->refresh_children_order();
}

void tileset_editor_window::rebuild_properties(context& gs, tileset_asset& ts) {
  const auto& def = ts.definition();
  auto schema = widget("vbox.tabs.properties.schema");
  size_t si = 0;
  for (const auto& p : def.schema) {
    const std::string path = "vbox.tabs.properties.schema.p" + std::to_string(si);
    auto row = stamp(gs, "HorizontalLayout", path, schema, si++);
    auto label = stamp(gs, "Label", path + ".label", row, 0);
    (*label)["text"_key] = p.name + " : " + kTypeNames[static_cast<int>(p.type)] + " = " + value_text(p.default_value);
    const bool builtin = std::any_of(builtin_tile_properties().begin(), builtin_tile_properties().end(),
        [&](const auto& b) { return b.name == p.name; });
    if (!builtin) {
      auto remove = stamp(gs, "Button", path + ".remove", row, 1);
      (*remove)["label"_key] = std::string{"Remove"};
      bind(remove, [this, name = p.name](context& c, const dynamic&) {
        edit(c, "Remove Property", [&](tileset_asset& t) {
          auto s = t.definition().schema;
          s.erase(std::remove_if(s.begin(), s.end(), [&](const auto& x) { return x.name == name; }), s.end());
          t.set_property_schema(s);
        });
      });
    }
    row->refresh_children_order();
  }
  schema->refresh_children_order();

  // Values on the selected tile, else the selected group.
  const bool on_group = !selected_tile_ || !ts.tile(selected_tile_);
  const int32_t target = on_group ? selected_group_ : selected_tile_;
  const tile_property_map* props = nullptr;
  std::string target_name;
  if (on_group) {
    if (const tile_group* g = ts.group(target)) {
      props = &g->properties;
      target_name = "group \"" + g->name + "\"";
    }
  } else if (const tile_def* t = ts.tile(target)) {
    props = &t->properties;
    target_name = "tile " + t->image + " (#" + std::to_string(t->id) + ")";
  }
  widget("vbox.tabs.properties.target")->operator[]("text"_key) =
      props ? "Values of " + target_name + " (blank = inherited):" : std::string{"Select a group or tile to edit values."};
  if (!props)
    return;
  auto values = widget("vbox.tabs.properties.values");
  size_t vi = 0;
  for (const auto& p : def.schema) {
    const std::string path = "vbox.tabs.properties.values.v" + std::to_string(vi);
    auto row = stamp(gs, "HorizontalLayout", path, values, vi++);
    auto own = props->find(p.name);
    if (p.name == "collision") {
      auto combo = stamp(gs, "Combo", path + ".value", row, 0);
      static const std::vector<std::string> kinds{"(inherit)", "None", "Full", "RampLeft", "RampRight"};
      (*combo)["label"_key] = std::string{"collision"};
      (*combo)["items"_key] = join(kinds);
      int32_t current = 0;
      if (own != props->end() && std::holds_alternative<std::string>(own->second))
        for (size_t k = 1; k < kinds.size(); ++k)
          if (kinds[k] == std::get<std::string>(own->second))
            current = static_cast<int32_t>(k);
      (*combo)["value"_key] = current;
      bind(combo, [this, on_group, target](context& c, const dynamic& payload) {
        const int32_t k = payload.get_as<int32_t>("value"_key, 0);
        static const char* const names[] = {"", "None", "Full", "RampLeft", "RampRight"};
        edit(c, "Set Collision", [&](tileset_asset& t) {
          t.set_property(on_group, target, "collision",
              k > 0 && k < 5 ? std::optional<tile_property_value>{std::string{names[k]}} : std::nullopt);
        });
      });
    } else {
      auto input = stamp(gs, "InputText", path + ".value", row, 0);
      (*input)["label"_key] = p.name;
      (*input)["value"_key] = own != props->end() ? value_text(own->second) : std::string{};
      auto inherited = on_group ? std::optional<tile_property_value>{p.default_value} : ts.property(target, p.name);
      (*input)["hint"_key] = inherited ? value_text(*inherited) : std::string{};
      (*input)["flags"_key] = std::string{"EnterReturnsTrue"};
      bind(input, [this, on_group, target, name = p.name, type = p.type](context& c, const dynamic& payload) {
        const std::string text = payload.get_as<std::string>("value"_key, std::string{});
        auto v = text.empty() ? std::nullopt : parse_value(type, text);
        if (!text.empty() && !v) {
          log_warning(kLogEditor, "\"" + text + "\" is not a valid " + kTypeNames[static_cast<int>(type)]);
          return;
        }
        edit(c, "Set Property", [&](tileset_asset& t) { t.set_property(on_group, target, name, v); });
      });
    }
    row->refresh_children_order();
  }
  values->refresh_children_order();
}

// ── Event routing ────────────────────────────────────────────────────────────

void tileset_editor_window::on_event(key_t widget_id, key_t event_name, const dynamic& payload) {
  auto sess = wish::context_wlock{*sync_ctx_};
  dispatch_scope scope{*sess};
  auto& gs = static_cast<context&>(*sess);
  if (widget_id == window_id_ && event_name == "closed"_key) {
    remove_internal_objects();
    return;
  }
  if (event_name != "clicked"_key && event_name != "changed"_key)
    return;
  if (auto it = handlers_.find(widget_id); it != handlers_.end()) {
    handler h = it->second;  // refresh() inside may clear handlers_
    h(gs, payload);
  } else if (auto st = static_handlers_.find(widget_id); st != static_handlers_.end()) {
    st->second(gs, payload);
  }
}

// ── registration ─────────────────────────────────────────────────────────────

void register_tileset_editor_window() {
  auto proto = dynamic_ptr{"TilesetEditorWindow"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("TilesetEditorWindow"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(
      "Creates and edits tilesets: terrains, transitions, stamps and properties. See "
      "spec/29_tilemaps/DESIGN.md section 6.3."));
  dynamic::addClass("genie"_key, std::move(proto), key_t{0U},
      dynamic::make_factory<tileset_editor_window>("genie"_key, "TilesetEditorWindow"_key));
}

} // namespace bdg::genie
