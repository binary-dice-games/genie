// MIT License © 2026 Binary Dice Games
/// @file tile_palette_window.cpp
/// @brief The editor's Tiles panel (spec/30_tilemaps/DESIGN.md section 6.2).

#include "src/imgui/ui_scale.hpp"
#include "src/editor/tile_palette_window.hpp"
#include "src/editor/block_tools.hpp"
#include "src/editor/building_tools.hpp"
#include "src/editor/editor_command.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/events/event_manager.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/editor/editor_ui_util.hpp"
#include "src/editor/scene_path.hpp"
#include "src/rmi/shared/ids.hpp"
#include "src/scene/object.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/server/genie_context.hpp"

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

/// @brief Size a brush button and the thumbnail filling it.
void size_preview(wish::ui_element& button, int32_t size) {
  button["width"_key] = size;
  button["height"_key] = size;
  button["icon_size"_key] = static_cast<float>(size - 8);
  scale_ui_sizes(button);
}

// Unpositioned, so it docks: EditorShell's DockLayout places it.
constexpr const char* kLayout = R"JSON({
  "type": "Window", "title": "Tiles", "width": 300, "height": 480,
  "children": {
    "vbox": { "type": "VerticalLayout", "children": {
      "target": { "type": "Label", "text": "Select a tilemap to paint.", "order": 0 },
      "body": { "type": "VerticalLayout", "visible": false, "order": 1, "children": {
        "pages": { "type": "HorizontalLayout", "spacing": 2.0, "order": 0, "children": {
          "page": { "type": "Combo", "label": "##page", "items": "(default)", "value": 0, "width": 130, "order": 0 },
          "add": { "type": "Button", "label": "New", "tooltip": "New empty page", "order": 1 },
          "duplicate": { "type": "Button", "label": "Copy", "tooltip": "Duplicate this page", "order": 2 },
          "remove": { "type": "Button", "label": "Delete", "tooltip": "Delete this page", "order": 3 }
        } },
        "mode": { "type": "HorizontalLayout", "spacing": 2.0, "visible": false, "order": 0, "children": {
          "tiles": { "type": "Button", "label": "Tiles", "tooltip": "Paint tiles on the ground, walls and blocks", "order": 0 },
          "blocks": { "type": "Button", "label": "Blocks", "tooltip": "Build with colored shapes; paint them with tiles later", "order": 1 }
        } },
        "page_name": { "type": "InputText", "label": "Page name", "value": "", "flags": 64, "visible": false, "order": 0 },
        "tools": { "type": "HorizontalLayout", "spacing": 2.0, "order": 1, "children": {
          "brush": { "type": "Button", "label": "", "tooltip": "Brush (B)", "order": 0 },
          "rect": { "type": "Button", "label": "", "tooltip": "Rectangle (R)", "order": 1 },
          "fill": { "type": "Button", "label": "", "tooltip": "Bucket fill (G)", "order": 2 },
          "erase": { "type": "Button", "label": "", "tooltip": "Eraser (E); Shift erases one stamp piece", "order": 3 },
          "pick": { "type": "Button", "label": "", "tooltip": "Picker (I, or Alt-click)", "order": 4 },
          "floor": { "type": "Button", "label": "", "tooltip": "Floor: paint floor tiles (T)", "visible": false, "order": 5 },
          "wall": { "type": "Button", "label": "", "tooltip": "Wall: paint the walls seen face on (T)", "visible": false, "order": 6 },
          "top": { "type": "Button", "label": "", "tooltip": "Top: paint the top of the blocks on this level (T)", "visible": false, "order": 8 },
          "sides": { "type": "Button", "label": "", "tooltip": "Sides: paint all four sides of the blocks (T)", "visible": false, "order": 7 },
          "ramp": { "type": "Button", "label": "", "tooltip": "Ramp: paint ramps from this level to the next, rising the way the view looks or toward the chosen side; click a ramp again to turn it clockwise (T)", "visible": false, "order": 9 }
        } },
        "blocks": { "type": "VerticalLayout", "visible": false, "order": 2, "children": {
          "turn": { "type": "HorizontalLayout", "spacing": 2.0, "order": 0, "children": {
            "left": { "type": "Button", "label": "Turn left", "tooltip": "Turn the shape a quarter to the left ([)", "order": 0 },
            "right": { "type": "Button", "label": "Turn right", "tooltip": "Turn the shape a quarter to the right (])", "order": 1 },
            "flip": { "type": "Button", "label": "Flip", "tooltip": "Turn the shape upside down", "order": 2 }
          } },
          "height": { "type": "SliderInt", "label": "Height", "tooltip": "Levels placed at once", "value": 1, "min": 1, "max": 16, "order": 1 },
          "on_surface": { "type": "Checkbox", "label": "On surface", "tooltip": "Place against the face under the pointer; off: on the active level", "value": true, "order": 2 },
          "recolor": { "type": "Checkbox", "label": "Recolor only", "tooltip": "Change the color of the blocks that are there, not their shape", "value": false, "order": 3 },
          "show_tiles": { "type": "Checkbox", "label": "Show tiles", "tooltip": "Draw the tiles and lights instead of solid colors", "value": false, "order": 4 },
          "collision": { "type": "Combo", "label": "Collision", "items": "Solid\nAlways solid\nFrom its tiles\nNone", "value": 0, "order": 5 },
          "palette": { "type": "BlockPalette", "order": 6 },
          "export": { "type": "HorizontalLayout", "spacing": 2.0, "order": 7, "children": {
            "size": { "type": "Combo", "label": "##export_size", "items": "1x\n2x\n4x\n8x", "value": 0, "width": 60, "order": 0 },
            "run": { "type": "Button", "label": "Export reference tiles", "tooltip": "Write the outlines of every shape's sides as PNGs to paint over, into the project's reference_tiles folder", "order": 1 }
          } },
          "exported": { "type": "Label", "text": "", "visible": false, "order": 8 }
        } },
        "ramp_rise": { "type": "Combo", "label": "Rises toward", "items": "View direction\nNorth\nEast\nSouth\nWest", "value": 0, "visible": false, "order": 2 },
        "edges": { "type": "Checkbox", "label": "Show tile edges", "tooltip": "Draw the edges of the map's tiles in the scene, hidden by the tiles in front of them", "value": false, "visible": false, "order": 7 },
        "guides": { "type": "Checkbox", "label": "Show guides", "tooltip": "Outline the blocks in the scene and show the reference tile of the side under the pointer", "value": false, "visible": false, "order": 7 },
        "guide": { "type": "BlockGuide", "visible": false, "order": 7 },
        "size": { "type": "SliderInt", "label": "Brush size", "value": 1, "min": 1, "max": 9, "order": 8 },
        "preview_size": { "type": "SliderInt", "label": "Tile size", "value": 64, "min": 24, "max": 128, "order": 9 },
        "terrains_label": { "type": "Label", "text": "Terrains", "order": 10 },
        "terrains": { "type": "WrapLayout", "order": 11 },
        "stamps_label": { "type": "Label", "text": "Stamps", "order": 12 },
        "stamp": { "type": "Combo", "label": "##stamp", "items": "None", "value": 0, "order": 13 },
        "picker": { "type": "TileStampPicker", "order": 14 },
        "variant": { "type": "Combo", "label": "Variant", "items": "Random", "value": 0, "order": 15 },
        "buildings": { "type": "VerticalLayout", "visible": false, "order": 16, "children": {
          "label": { "type": "Label", "text": "Buildings", "order": 0 },
          "list": { "type": "WrapLayout", "order": 1 },
          "turn": { "type": "HorizontalLayout", "spacing": 2.0, "visible": false, "order": 2, "children": {
            "left": { "type": "Button", "label": "Turn left", "tooltip": "Turn the building a quarter to the left ([)", "order": 0 },
            "right": { "type": "Button", "label": "Turn right", "tooltip": "Turn the building a quarter to the right (])", "order": 1 },
            "facing": { "type": "Label", "text": "", "order": 2 }
          } },
          "tools": { "type": "HorizontalLayout", "spacing": 2.0, "order": 3, "children": {
            "add": { "type": "Button", "label": "New building", "tooltip": "Add a box of cells to the tileset; draw its picture later", "order": 0 },
            "export": { "type": "Button", "label": "Export guides", "tooltip": "Write the outline of the chosen building (or of all) from every side as PNGs to paint over, into the project's reference_tiles/buildings folder", "order": 1 }
          } },
          "form": { "type": "VerticalLayout", "visible": false, "order": 4, "children": {
            "name": { "type": "InputText", "label": "Name", "value": "", "tooltip": "Also the name its pictures begin with", "order": 0 },
            "width": { "type": "SliderInt", "label": "Cells wide", "tooltip": "Along x, with its front to the south", "value": 2, "min": 1, "max": 32, "order": 1 },
            "depth": { "type": "SliderInt", "label": "Cells deep", "tooltip": "Along y", "value": 2, "min": 1, "max": 32, "order": 2 },
            "levels": { "type": "SliderInt", "label": "Levels", "tooltip": "Cells high", "value": 2, "min": 1, "max": 32, "order": 3 },
            "color": { "type": "ColorEdit", "label": "Color", "tooltip": "Of its blocks, shown where it has no picture", "value": [0.77, 0.57, 0.35], "order": 4 },
            "create": { "type": "Button", "label": "Create", "order": 5 }
          } },
          "note": { "type": "Label", "text": "", "visible": false, "order": 5 }
        } },
        "tiles_label": { "type": "Label", "text": "Tiles (exact)", "order": 17 },
        "filter": { "type": "Combo", "label": "##filter", "items": "All", "value": 0, "order": 18 },
        "tiles": { "type": "WrapLayout", "order": 19 }
      } }
    } }
  }
})JSON";

/// @brief Most exact-tile buttons shown at once.
constexpr size_t kMaxTileButtons = 256;

/// @brief Thumbnail path the atlas toolchain writes for @p image
///        (`<atlas stem>.thumbnails/<image>.png`, next to the atlas).
std::string thumbnail_of(const std::string& atlas_path, const std::string& image) {
  std::filesystem::path p{atlas_path};
  return (p.parent_path() / (p.stem().string() + ".thumbnails") / (image + ".png")).generic_string();
}

/// @brief The selected object's tilemap and its loaded tileset, if any.
std::pair<tilemap_component*, tileset_asset*> selected_map(context& gs) {
  if (!gs.editor_manager || !gs.asset_manager)
    return {nullptr, nullptr};
  auto sel = gs.editor_manager->current_selection();
  object* obj = sel ? resolve_object(gs, *sel) : nullptr;
  auto* map = obj ? obj->component_as<tilemap_component>() : nullptr;
  if (!map)
    return {nullptr, nullptr};
  tileset_asset* ts = map->resolved_tileset(*gs.asset_manager);
  return {map, ts && ts->state() == "loaded"_key ? ts : nullptr};
}

constexpr const char* kDefaultPageLabel = "(default)";

/// @brief @p base, or `base N` with the first N from 2 that names no page.
std::string free_page_name(const tilemap_component& map, const std::string& base) {
  std::string name = base;
  for (int32_t n = 2; map.has_page(name); ++n)
    name = base + " " + std::to_string(n);
  return name;
}

dynamic name_params(const std::string& name) {
  dynamic p;
  p["name"_key] = name;
  return p;
}

} // namespace

// ── tile_palette_window ──────────────────────────────────────────────────────

tile_palette_window::tile_palette_window(dynamic&& base) : form(std::move(base)) {}

tile_palette_window::~tile_palette_window() {
  if (!sync_ctx_)
    return;
  auto do_unsubscribe = [&](const context& gs) {
    if (gs.event_manager) {
      gs.event_manager->unsubscribe(select_sub_);
      gs.event_manager->unsubscribe(scene_sub_);
      gs.event_manager->unsubscribe(view_sub_);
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

std::array<size_t, 3> tile_palette_window::debug_button_counts() const {
  return counts_;
}

void tile_palette_window::on_init() {
  internal_root_key_ = next_available_key("__form_tile_palette_window_");
  auto tree = wish::import_json(kLayout);
  auto& c = ctx();
  for (auto& [key, elem] : tree) {
    key_t id = rmi::shared::generate_id();
    c.put_object(id, elem);
    elem["__wish_id"_key] = id;
    scale_ui_sizes(*elem);
  }
  window_id_ = (*tree[""])["__wish_id"_key].as<key_t>();
  tree.with("vbox.target", [&](const auto& e) { target_ptr_ = e; });
  tree.with("vbox.body", [&](const auto& e) { body_ptr_ = e; });
  const std::pair<const char*, tile_tool> tools[] = {{"brush", tile_tool::brush}, {"rect", tile_tool::rect},
      {"fill", tile_tool::fill}, {"erase", tile_tool::erase}, {"pick", tile_tool::pick}};
  for (const auto& [name, tool] : tools) {
    tree.with(std::string{"vbox.body.tools."} + name, [&](const auto& e) {
      tool_buttons_[wish_id_of(e)] = tool;
      buttons_[wish_id_of(e)] = e;
      (*e)["icon"_key] = genie_icon(std::string{"tile_"} + name);
    });
  }
  for (const char* name : {"floor", "wall", "sides", "top", "ramp"})
    tree.with(std::string{"vbox.body.tools."} + name,
        [&](const auto& e) { (*e)["icon"_key] = genie_icon(std::string{"tile_face_"} + name); });
  tree.with("vbox.body.tools.floor", [&](const auto& e) {
    floor_id_ = wish_id_of(e);
    floor_ptr_ = e;
  });
  tree.with("vbox.body.tools.wall", [&](const auto& e) {
    wall_id_ = wish_id_of(e);
    wall_ptr_ = e;
  });
  tree.with("vbox.body.tools.top", [&](const auto& e) {
    top_id_ = wish_id_of(e);
    top_ptr_ = e;
  });
  tree.with("vbox.body.tools.ramp", [&](const auto& e) {
    ramp_id_ = wish_id_of(e);
    ramp_ptr_ = e;
  });
  tree.with("vbox.body.ramp_rise", [&](const auto& e) {
    ramp_rise_id_ = wish_id_of(e);
    ramp_rise_ptr_ = e;
  });
  tree.with("vbox.body.tools.sides", [&](const auto& e) {
    sides_id_ = wish_id_of(e);
    sides_ptr_ = e;
  });
  tree.with("vbox.body.pages.page", [&](const auto& e) {
    page_id_ = wish_id_of(e);
    page_ptr_ = e;
  });
  tree.with("vbox.body.pages.add", [&](const auto& e) { page_add_id_ = wish_id_of(e); });
  tree.with("vbox.body.pages.duplicate", [&](const auto& e) { page_duplicate_id_ = wish_id_of(e); });
  tree.with("vbox.body.pages.remove", [&](const auto& e) {
    page_remove_id_ = wish_id_of(e);
    page_remove_ptr_ = e;
  });
  tree.with("vbox.body.page_name", [&](const auto& e) {
    page_name_id_ = wish_id_of(e);
    page_name_ptr_ = e;
  });
  tree.with("vbox.body.edges", [&](const auto& e) {
    edges_id_ = wish_id_of(e);
    edges_ptr_ = e;
  });
  tree.with("vbox.body.size", [&](const auto& e) {
    size_id_ = wish_id_of(e);
    size_ptr_ = e;
  });
  tree.with("vbox.body.preview_size", [&](const auto& e) { preview_size_id_ = wish_id_of(e); });
  const std::pair<const char*, block_widget> blocks[] = {{"mode.tiles", block_widget::tiles_mode},
      {"mode.blocks", block_widget::blocks_mode}, {"blocks.turn.left", block_widget::turn_left},
      {"blocks.turn.right", block_widget::turn_right}, {"blocks.turn.flip", block_widget::flip},
      {"blocks.height", block_widget::height}, {"blocks.on_surface", block_widget::on_surface},
      {"blocks.recolor", block_widget::recolor}, {"blocks.show_tiles", block_widget::show_tiles},
      {"blocks.collision", block_widget::collision}, {"blocks.export.size", block_widget::export_size},
      {"blocks.export.run", block_widget::export_run}, {"guides", block_widget::guides}, {"mode", block_widget::mode_row},
      {"blocks", block_widget::block_rows}, {"guide", block_widget::guide}, {"blocks.palette", block_widget::palette},
      {"blocks.exported", block_widget::exported}};
  for (const auto& [name, which] : blocks)
    tree.with(std::string{"vbox.body."} + name, [&](const auto& e) {
      block_ids_[wish_id_of(e)] = which;
      block_widgets_[which] = e;
    });
  const std::pair<const char*, building_widget> buildings[] = {{"", building_widget::section},
      {".list", building_widget::list}, {".turn", building_widget::turn_row}, {".turn.left", building_widget::turn_left},
      {".turn.right", building_widget::turn_right}, {".turn.facing", building_widget::facing},
      {".tools.add", building_widget::add}, {".tools.export", building_widget::export_run},
      {".form", building_widget::form}, {".form.name", building_widget::name}, {".form.width", building_widget::width},
      {".form.depth", building_widget::depth}, {".form.levels", building_widget::levels},
      {".form.color", building_widget::color}, {".form.create", building_widget::create},
      {".note", building_widget::note}};
  for (const auto& [name, which] : buildings)
    tree.with(std::string{"vbox.body.buildings"} + name, [&](const auto& e) {
      building_ids_[wish_id_of(e)] = which;
      building_widgets_[which] = e;
    });
  for (const char* name : {"terrains_label", "terrains", "stamps_label", "stamp", "picker", "tiles_label", "filter", "tiles"})
    tree.with(std::string{"vbox.body."} + name, [&](const auto& e) { tile_only_.push_back(e); });
  tree.with("vbox.body.terrains", [&](const auto& e) { terrains_ptr_ = e; });
  tree.with("vbox.body.stamp", [&](const auto& e) {
    stamp_id_ = wish_id_of(e);
    stamp_ptr_ = e;
  });
  tree.with("vbox.body.tiles", [&](const auto& e) { tiles_ptr_ = e; });
  tree.with("vbox.body.picker", [&](const auto& e) { picker_ptr_ = e; });
  tree.with("vbox.body.tiles_label", [&](const auto& e) { tiles_label_ptr_ = e; });
  tree.with("vbox.body.variant", [&](const auto& e) {
    variant_id_ = wish_id_of(e);
    variant_ptr_ = e;
  });
  tree.with("vbox.body.filter", [&](const auto& e) {
    filter_id_ = wish_id_of(e);
    filter_ptr_ = e;
  });
  sess().ui_objects.merge(std::move(tree), internal_root_key_);

  auto& gs = static_cast<context&>(sess());
  if (gs.event_manager) {
    auto on_change = [this](context& gs, const event&) { refresh(gs); };
    select_sub_ = subscribe_locked(gs, sync_ctx_, "on_editor_select_object"_key, on_change);
    scene_sub_ = subscribe_locked(gs, sync_ctx_, "on_editor_scene_changed"_key, on_change);
    view_sub_ = subscribe_locked(gs, sync_ctx_, editor_manager::kViewChannel,
        [this](context& gs, const event&) { update_checked(gs); });
  }
  refresh(gs);
}

wish::ui_element_ptr tile_palette_window::stamp(context& gs, const char* klass, const std::string& path) {
  // ui_element_ptr::create() so the node has its registered C++ type.
  wish::ui_element_ptr elem = wish::ui_element_ptr::create("wish"_key, key_t{hash(klass)});
  key_t id = rmi::shared::generate_id();
  ctx().put_object(id, elem);
  elem["__wish_id"_key] = id;
  stamped_ids_.push_back(id);
  gs.ui_objects[path] = elem;
  stamped_paths_.push_back(path);
  return elem;
}

void tile_palette_window::clear_stamped(context& gs) {
  for (key_t id : stamped_ids_) {
    ctx().objects.erase(id.id);
    brush_buttons_.erase(id);
    buttons_.erase(id);
  }
  stamped_ids_.clear();
  for (const auto& p : stamped_paths_)
    gs.ui_objects.erase(p);
  stamped_paths_.clear();
  for (auto* grid : {&terrains_ptr_, &tiles_ptr_, &building_widgets_.at(building_widget::list)})
    (**grid)["children"_key] = dynamic_ptr{key_t{0U}, {}};
}

void tile_palette_window::refresh(context& gs) {
  auto [map, ts] = selected_map(gs);
  clear_stamped(gs);
  counts_ = {0, 0, 0};
  if (!map || !ts) {
    // Blocks need no tileset.
    const bool blocks = map && map->takes_structure(ts);
    (*target_ptr_)["text"_key] = std::string{blocks && map->tileset_path().empty()
            ? "No tileset: build with blocks."
            : map ? "The tilemap's tileset is not loaded."
                  : "Select a tilemap to paint."};
    (*body_ptr_)["visible"_key] = blocks;
    tileset_path_.clear();
    if (blocks) {
      page_names_ = {map->page()};
      (*page_ptr_)["items"_key] = map->page().empty() ? std::string{kDefaultPageLabel} : map->page();
      (*page_ptr_)["value"_key] = int32_t{0};
      update_checked(gs);
    }
    return;
  }
  tileset_path_ = map->tileset_path();
  tileset_revision_ = ts->revision();
  (*target_ptr_)["text"_key] = "Tileset: " + tileset_path_;
  (*body_ptr_)["visible"_key] = true;
  const tileset_definition& def = ts->definition();
  const std::string base = internal_root_key_ + ".vbox.body";

  auto first_image = [&](const tile_group& g) -> std::string {
    for (const auto& t : def.tiles)
      if (t.group == g.id)
        return t.image;
    return {};
  };
  const std::string& page = map->page();
  // The default page, the direction sets, then the pages. A set is painted on
  // the page of the object's facing; the others are picked by name.
  page_names_ = map->page_sets();
  page_names_.insert(page_names_.begin(), std::string{});
  const std::vector<std::string> pages = map->page_names();
  page_names_.insert(page_names_.end(), pages.begin(), pages.end());
  std::string page_items = kDefaultPageLabel;
  int32_t page_index = 0;
  for (size_t i = 1; i < page_names_.size(); ++i) {
    page_items += "\n" + page_names_[i];
    if (page_names_[i] == page)
      page_index = static_cast<int32_t>(i);
  }
  if (!map->has_page(page) && !map->directional()) {
    // Set by a script or a stale scene: show it rather than pretend.
    page_index = static_cast<int32_t>(page_names_.size());
    page_items += "\n" + page + " (missing)";
  }
  (*page_ptr_)["items"_key] = page_items;
  (*page_ptr_)["value"_key] = page_index;
  const bool named = !page.empty() && map->has_page(page);
  (*page_name_ptr_)["value"_key] = named ? page : std::string{};
  (*page_name_ptr_)["visible"_key] = named;
  (*page_remove_ptr_)["visible"_key] = named;

  auto add_button = [&](wish::ui_element_ptr& grid, const std::string& path, size_t index, const std::string& image,
                        const std::string& tooltip, tile_brush brush) {
    auto b = stamp(gs, "Button", path);
    (*b)["label"_key] = std::string{};
    (*b)["icon"_key] = thumbnail_of(def.atlas, image);
    (*b)["icon_color"_key] = std::string{"#FFFFFFFF"};
    size_preview(*b, preview_size_);
    (*b)["tooltip"_key] = tooltip;
    (*b)["order"_key] = static_cast<int32_t>(index);
    brush_buttons_[wish_id_of(b)] = brush;
    buttons_[wish_id_of(b)] = b;
    auto* children = grid->findField<dynamic_ptr>("children"_key);
    (**children)[index] = dynamic_ptr{b};
    return b;
  };

  size_t ti = 0;
  std::string stamp_items = "None";
  stamp_groups_ = {0};
  std::string filter_items = "All";
  filter_groups_ = {0};
  size_t bi = 0;
  const auto atlas = std::dynamic_pointer_cast<atlas_asset>(
      gs.asset_manager->find(def.atlas, "AtlasAsset"_key));
  for (const auto& g : def.groups) {
    if (g.kind == tile_group_kind::Building) {
      // Its picture, or without one its name on a button in its color.
      int32_t image = -1;
      if (atlas && atlas->state() == "loaded"_key && !g.variants.empty())
        if (const tile_def* tile = ts->tile(g.variants[0][0]))
          for (const view_pitch pitch : {view_pitch::isometric, view_pitch::top})
            for (const int32_t first : ts->pictures_of(*tile, *atlas, pitch).first)
              image = image < 0 ? first : image;
      std::string drawn;
      for (const auto& [view, pitch] : {std::pair{"Isometric", view_pitch::isometric}, {"Top", view_pitch::top}})
        if (const auto names = atlas && atlas->state() == "loaded"_key ? drawn_directions(*ts, *atlas, g, pitch)
                                                                       : std::vector<std::string>{};
            !names.empty()) {
          drawn += std::string{"\n"} + view + " pictures: ";
          for (size_t i = 0; i < names.size(); ++i)
            drawn += (i ? ", " : "") + names[i];
        }
      if (drawn.empty())
        drawn = "\nNo pictures: drawn as blocks";
      tile_brush brush{tile_brush::kind_t::building, g.id, -1};
      auto& list = building_widgets_.at(building_widget::list);
      auto button = add_button(list, base + ".buildings.list.b" + std::to_string(g.id), bi++,
          image < 0 ? std::string{} : atlas->image(image).name,
          g.name + ": " + std::to_string(g.box[0]) + " x " + std::to_string(g.box[1]) + " cells, " +
              std::to_string(g.box[2]) + (g.box[2] == 1 ? " level" : " levels") + drawn,
          brush);
      if (image < 0) {
        (*button)["icon"_key] = std::string{};
        (*button)["label"_key] = g.name;
      }
      continue;
    }
    filter_items += "\n" + g.name;
    filter_groups_.push_back(g.id);
    if (g.kind == tile_group_kind::Terrain) {
      add_button(terrains_ptr_, base + ".terrains.g" + std::to_string(g.id), ti++, first_image(g), g.name,
          {tile_brush::kind_t::terrain, g.id, -1});
    } else {
      stamp_items += "\n" + g.name;
      stamp_groups_.push_back(g.id);
    }
  }
  // A large (imported) tileset would need thousands of buttons: unfiltered,
  // its stamp pieces are left to the stamp picker, and the list is capped.
  const bool large = def.tiles.size() > kMaxTileButtons;
  size_t xi = 0;
  bool truncated = false;
  for (const auto& t : def.tiles) {
    if (filter_group_ && t.group != filter_group_)
      continue;
    const tile_group* g = ts->group(t.group);
    if (g && (g->kind == tile_group_kind::Building || (large && !filter_group_ && g->kind == tile_group_kind::Stamp)))
      continue;
    if (xi == kMaxTileButtons) {
      truncated = true;
      break;
    }
    add_button(tiles_ptr_, base + ".tiles.t" + std::to_string(t.id), xi++, t.image,
        t.image + " (#" + std::to_string(t.id) + ")", {tile_brush::kind_t::tile, t.id, -1});
  }
  counts_ = {ti, stamp_groups_.size() - 1, xi};
  (*stamp_ptr_)["items"_key] = stamp_items;
  (*tiles_label_ptr_)["text"_key] =
      std::string{truncated ? "Tiles (exact, first 256: filter by group)" : "Tiles (exact)"};
  (*picker_ptr_)["cell"_key] = preview_size_ / 2;
  (*filter_ptr_)["items"_key] = filter_items;
  auto pos = std::find(filter_groups_.begin(), filter_groups_.end(), filter_group_);
  (*filter_ptr_)["value"_key] = static_cast<int32_t>(pos == filter_groups_.end() ? 0 : pos - filter_groups_.begin());
  for (auto* grid : {&terrains_ptr_, &tiles_ptr_, &building_widgets_.at(building_widget::list)})
    (*grid)->refresh_children_order();
  update_checked(gs);
}

void tile_palette_window::update_checked(context& gs) {
  if (!gs.editor_manager)
    return;
  const tile_tool tool = gs.editor_manager->current_tile_tool();
  const tile_brush brush = gs.editor_manager->current_tile_brush();
  for (const auto& [id, t] : tool_buttons_)
    if (auto it = buttons_.find(id); it != buttons_.end())
      (*it->second)["checked"_key] = t == tool;
  for (const auto& [id, b] : brush_buttons_)
    if (auto it = buttons_.find(id); it != buttons_.end())
      (*it->second)["checked"_key] = b.kind == brush.kind && b.id == brush.id;
  (*size_ptr_)["value"_key] = gs.editor_manager->tile_brush_size();
  const bool stamped = brush.kind == tile_brush::kind_t::stamp;
  const auto chosen = std::find(stamp_groups_.begin(), stamp_groups_.end(), stamped ? brush.id : 0);
  (*stamp_ptr_)["value"_key] =
      static_cast<int32_t>(chosen == stamp_groups_.end() ? 0 : chosen - stamp_groups_.begin());
  // Variant combo: "Random" plus one entry per variant of the brush stamp.
  std::string items = "Random";
  int32_t value = 0;
  auto [map, ts] = selected_map(gs);
  // Floor / Wall / Sides / Top / Ramp, for a map that takes walls, ramps and
  // upper levels (spec/57_one_tilemap_model/DESIGN.md section 3.1).
  const bool volume = map && map->takes_structure(ts);
  const tile_surface surface = gs.editor_manager->current_tile_surface();
  const bool blocks = volume && gs.editor_manager->blocks_mode();
  const bool faces = volume && !blocks && ts;
  update_blocks(gs, volume, blocks, ts != nullptr);
  (*floor_ptr_)["visible"_key] = faces;
  (*wall_ptr_)["visible"_key] = faces;
  (*sides_ptr_)["visible"_key] = faces;
  (*top_ptr_)["visible"_key] = faces;
  (*ramp_ptr_)["visible"_key] = faces;
  (*ramp_ptr_)["checked"_key] = surface == tile_surface::ramp;
  (*ramp_rise_ptr_)["visible"_key] = faces && surface == tile_surface::ramp;
  (*ramp_rise_ptr_)["value"_key] =
      gs.editor_manager->tile_ramp_rise() ? static_cast<int32_t>(*gs.editor_manager->tile_ramp_rise()) + 1 : 0;
  (*floor_ptr_)["checked"_key] = surface == tile_surface::floor;
  (*wall_ptr_)["checked"_key] = surface == tile_surface::wall;
  (*sides_ptr_)["checked"_key] = surface == tile_surface::sides;
  (*top_ptr_)["checked"_key] = surface == tile_surface::top;
  (*edges_ptr_)["visible"_key] = map != nullptr;
  (*edges_ptr_)["value"_key] = gs.editor_manager->show_tile_edges();
  const bool varied = brush.kind == tile_brush::kind_t::stamp || brush.kind == tile_brush::kind_t::building;
  if (ts && varied)
    if (const tile_group* g = ts->group(brush.id)) {
      for (size_t i = 0; i < g->variants.size(); ++i)
        items += "\nVariant " + std::to_string(i + 1);
      value = brush.variant + 1;
    }
  (*variant_ptr_)["items"_key] = items;
  (*variant_ptr_)["value"_key] = value;
  (*variant_ptr_)["visible"_key] = varied && !blocks && ts;
  update_buildings(gs, faces);
}

void tile_palette_window::update_buildings(context& gs, bool offered) {
  const tile_brush brush = gs.editor_manager->current_tile_brush();
  const bool chosen = brush.kind == tile_brush::kind_t::building;
  (*building_widgets_.at(building_widget::section))["visible"_key] = offered;
  (*building_widgets_.at(building_widget::turn_row))["visible"_key] = chosen;
  (*building_widgets_.at(building_widget::facing))["text"_key] =
      std::string{"Front: "} + building_facing_name(brush.turns);
  (*building_widgets_.at(building_widget::form))["visible"_key] = adding_building_;
  (*building_widgets_.at(building_widget::add))["checked"_key] = adding_building_;
}

void tile_palette_window::on_building_event(context& gs, building_widget which, const dynamic& payload) {
  editor_manager& em = *gs.editor_manager;
  const auto [map, ts] = selected_map(gs);
  if (!ts)
    return;
  const auto widget = [&](building_widget w) -> wish::ui_element& { return *building_widgets_.at(w); };
  const auto note = [&](const std::string& text) {
    widget(building_widget::note)["text"_key] = text;
    widget(building_widget::note)["visible"_key] = !text.empty();
  };
  tile_brush brush = em.current_tile_brush();
  constexpr building_widget kSizes[] = {building_widget::width, building_widget::depth, building_widget::levels};
  switch (which) {
  case building_widget::turn_left:
  case building_widget::turn_right:
    brush.turns = static_cast<uint8_t>((brush.turns + (which == building_widget::turn_right ? 1 : 3)) & 3);
    em.set_tile_brush(brush);
    break;
  case building_widget::add:
    adding_building_ = !adding_building_;
    note({});
    if (adding_building_) {
      // The size of the block-out the pointer was last over.
      const tile_guides last = em.current_tile_guides();
      constexpr size_t kMost = static_cast<size_t>(16) * 16 * 16;
      if (const auto box = block_out_at(*map, last.cell, last.level, kMost))
        for (size_t i = 0; i < 3; ++i)
          widget(kSizes[i])["value"_key] = std::min(box->size[i], kMaxBuildingEdge);
    }
    break;
  case building_widget::name:
  case building_widget::width:
  case building_widget::depth:
  case building_widget::levels:
  case building_widget::color:
    if (const field* value = payload.findField("value"_key))
      widget(which)["value"_key] = *value;
    break;
  case building_widget::create: {
    new_building b;
    b.name = widget(building_widget::name).get_as<std::string>("value"_key, std::string{});
    for (size_t i = 0; i < 3; ++i)
      b.box[i] = widget(kSizes[i]).get_as<int32_t>("value"_key, 1);
    const auto color = widget(building_widget::color).get_as<std::vector<float>>("value"_key, {});
    for (size_t i = 0; i < 3 && i < color.size(); ++i)
      b.color[i] = color[i];
    std::string error;
    auto command = make_new_building_command(gs, tileset_path_, b, error);
    if (!command || !em.execute(gs, std::move(command))) {
      note(error.empty() ? "The building was not added." : error);
      break;
    }
    adding_building_ = false;
    note(std::string{em.unbaked_assets().contains(tileset_path_) ? "Added: build the assets to use it." : "Added."} +
        " Name its pictures \"" + b.name + "\" or \"" + b.name + "-<direction>\".");
    break;
  }
  case building_widget::export_run: {
    const tile_group* group = building_brush(*ts, brush);
    try {
      const auto dir = (gs.project_dir.empty() ? gs.resource_dir : gs.project_dir) / "reference_tiles";
      const auto files = export_building_guides(dir, ts->definition(), group ? group->name : std::string{});
      note(std::to_string(files.size()) + " guides in " + (dir / "buildings").generic_string());
    } catch (const std::exception& e) {
      note(e.what());
    }
    break;
  }
  default:
    break;
  }
  update_checked(gs);
}

void tile_palette_window::update_blocks(context& gs, bool offered, bool on, bool tiles) {
  const editor_manager& em = *gs.editor_manager;
  const block_brush brush = em.current_block_brush();
  const auto set = [&](block_widget which, key_t name, auto value) { (*block_widgets_.at(which))[name] = value; };
  set(block_widget::mode_row, "visible"_key, offered);
  set(block_widget::tiles_mode, "checked"_key, !on);
  set(block_widget::blocks_mode, "checked"_key, on);
  set(block_widget::block_rows, "visible"_key, on);
  set(block_widget::guides, "visible"_key, offered && !on && tiles);
  set(block_widget::guides, "value"_key, em.show_block_guides());
  set(block_widget::guide, "visible"_key, offered && !on && tiles && em.show_block_guides());
  for (const auto& widget : tile_only_)
    (*widget)["visible"_key] = !on && tiles;
  set(block_widget::flip, "checked"_key, brush.block.flipped);
  set(block_widget::height, "value"_key, brush.height);
  set(block_widget::on_surface, "value"_key, brush.on_surface);
  set(block_widget::recolor, "value"_key, brush.recolor);
  set(block_widget::show_tiles, "value"_key, em.show_block_tiles());
  set(block_widget::collision, "value"_key, static_cast<int32_t>(brush.block.collision));
}

void tile_palette_window::on_block_event(context& gs, block_widget which, const dynamic& payload) {
  editor_manager& em = *gs.editor_manager;
  block_brush brush = em.current_block_brush();
  const auto on = [&] { return payload.get_as<bool>("value"_key, false); };
  switch (which) {
  case block_widget::tiles_mode:
  case block_widget::blocks_mode:
    em.set_blocks_mode(which == block_widget::blocks_mode);
    if (em.current_tile_tool() == tile_tool::none)
      em.set_tile_tool(tile_tool::brush);
    break;
  case block_widget::turn_left:
    turn_block_brush(em, -1);
    break;
  case block_widget::turn_right:
    turn_block_brush(em, 1);
    break;
  case block_widget::flip:
    brush.block.flipped = !brush.block.flipped;
    em.set_block_brush(brush);
    break;
  case block_widget::height:
    brush.height = payload.get_as<int32_t>("value"_key, 1);
    em.set_block_brush(brush);
    break;
  case block_widget::on_surface:
    brush.on_surface = on();
    em.set_block_brush(brush);
    break;
  case block_widget::recolor:
    brush.recolor = on();
    em.set_block_brush(brush);
    break;
  case block_widget::show_tiles:
    em.set_show_block_tiles(on());
    break;
  case block_widget::collision:
    brush.block.collision = static_cast<block_collision>(std::clamp(payload.get_as<int32_t>("value"_key, 0), 0, 3));
    em.set_block_brush(brush);
    break;
  case block_widget::guides:
    em.set_show_block_guides(on());
    break;
  case block_widget::export_size:
    export_scale_ = 1 << std::clamp(payload.get_as<int32_t>("value"_key, 0), 0, 3);
    break;
  case block_widget::export_run: {
    const auto [map, ts] = selected_map(gs);
    const int32_t tile = ts ? static_cast<int32_t>(ts->definition().grid.tile_size.x) : 32;
    auto& note = *block_widgets_.at(block_widget::exported);
    try {
      const auto dir = (gs.project_dir.empty() ? gs.resource_dir : gs.project_dir) / "reference_tiles";
      const auto files = export_block_guides(dir, tile * export_scale_);
      note["text"_key] = std::to_string(files.size()) + " tiles in " + dir.generic_string();
    } catch (const std::exception& e) {
      note["text"_key] = std::string{e.what()};
    }
    note["visible"_key] = true;
    break;
  }
  default:
    break;
  }
  update_checked(gs);
}

// ── Pages ────────────────────────────────────────────────────────────────────

void tile_palette_window::on_page_event(context& gs, key_t widget_id, const dynamic& payload) {
  auto& em = *gs.editor_manager;
  const auto selection = em.current_selection();
  auto [map, ts] = selected_map(gs);
  if (!selection || !map)
    return;
  const std::string current = map->page();
  auto run = [&](const char* redo_method, dynamic redo, const char* undo_method, dynamic undo) {
    em.execute(gs, std::make_unique<call_method_command>(*selection, key_t{redo_method}, std::move(redo),
                       key_t{undo_method}, std::move(undo), "TilemapComponent"_key));
  };
  auto show = [&](const std::string& name, const std::string& former) {
    run("set_page", name_params(name), "set_page", name_params(former));
  };

  if (widget_id == page_id_) {
    const int32_t index = payload.get_as<int32_t>("value"_key, 0);
    if (index < 0 || static_cast<size_t>(index) >= page_names_.size())
      return;
    const std::string name = page_names_[static_cast<size_t>(index)];
    if (name != current)
      show(name, current);
  } else if (widget_id == page_add_id_ || widget_id == page_duplicate_id_) {
    const bool copy = widget_id == page_duplicate_id_;
    if (copy && !map->has_page(current))
      return;
    const std::string name = free_page_name(*map, copy && !current.empty() ? current + " copy" : "page");
    const bool grouped = em.begin_group(copy ? "Duplicate page" : "Add page");
    if (copy) {
      dynamic redo = name_params(name);
      redo["source"_key] = current;
      run("duplicate_page", std::move(redo), "remove_page", name_params(name));
    } else {
      run("add_page", name_params(name), "remove_page", name_params(name));
    }
    show(name, current);
    if (grouped)
      em.end_group();
  } else if (widget_id == page_remove_id_) {
    if (current.empty() || !map->has_page(current))
      return;
    dynamic restore = name_params(current);
    restore["index"_key] = map->page_position(current);
    restore["chunks"_key] = map->copy_chunks(current);
    const bool grouped = em.begin_group("Delete page");
    show("", current);
    run("remove_page", name_params(current), "add_page", std::move(restore));
    if (grouped)
      em.end_group();
  } else if (widget_id == page_name_id_) {
    const std::string name = payload.get_as<std::string>("value"_key, std::string{});
    if (current.empty() || !map->has_page(current) || name.empty() || map->has_page(name))
      return;
    dynamic redo = name_params(name);
    redo["old_name"_key] = current;
    dynamic undo = name_params(current);
    undo["old_name"_key] = name;
    run("rename_page", std::move(redo), "rename_page", std::move(undo));
  }
  // Grouped commands announce the change before the group is complete.
  refresh(gs);
}

// ── Event routing ────────────────────────────────────────────────────────────

void tile_palette_window::on_event(key_t widget_id, key_t event_name, const dynamic& payload) {
  auto sess = wish::context_wlock{*sync_ctx_};
  dispatch_scope scope{*sess};
  auto& gs = static_cast<context&>(*sess);
  if (widget_id == window_id_ && event_name == "closed"_key) {
    remove_internal_objects();
    return;
  }
  if (!gs.editor_manager)
    return;
  auto& em = *gs.editor_manager;
  const bool page_click = widget_id == page_add_id_ || widget_id == page_duplicate_id_ || widget_id == page_remove_id_;
  const bool page_change = widget_id == page_id_ || widget_id == page_name_id_;
  if ((page_click && event_name == "clicked"_key) || (page_change && event_name == "changed"_key)) {
    on_page_event(gs, widget_id, payload);
    return;
  }
  if (const auto it = block_ids_.find(widget_id);
      it != block_ids_.end() && (event_name == "clicked"_key || event_name == "changed"_key)) {
    on_block_event(gs, it->second, payload);
    return;
  }
  if (const auto it = building_ids_.find(widget_id);
      it != building_ids_.end() && (event_name == "clicked"_key || event_name == "changed"_key)) {
    on_building_event(gs, it->second, payload);
    return;
  }
  if (event_name == "clicked"_key && (widget_id == floor_id_ || widget_id == wall_id_ || widget_id == sides_id_ ||
                                          widget_id == top_id_ || widget_id == ramp_id_)) {
    em.set_tile_surface(widget_id == wall_id_ ? tile_surface::wall
            : widget_id == sides_id_          ? tile_surface::sides
            : widget_id == top_id_            ? tile_surface::top
            : widget_id == ramp_id_           ? tile_surface::ramp
                                              : tile_surface::floor);
    update_checked(gs);
  } else if (event_name == "clicked"_key) {
    if (auto it = tool_buttons_.find(widget_id); it != tool_buttons_.end()) {
      em.set_tile_tool(em.current_tile_tool() == it->second ? tile_tool::none : it->second);
    } else if (auto bt = brush_buttons_.find(widget_id); bt != brush_buttons_.end()) {
      em.set_tile_brush(bt->second);
      if (em.current_tile_tool() == tile_tool::none || em.current_tile_tool() == tile_tool::pick)
        em.set_tile_tool(tile_tool::brush);
    }
    update_checked(gs);
  } else if (event_name == "changed"_key) {
    if (widget_id == preview_size_id_) {
      // Resized in place: recreating the buttons would flicker while dragging.
      preview_size_ = payload.get_as<int32_t>("value"_key, preview_size_);
      (*picker_ptr_)["cell"_key] = preview_size_ / 2;
      (*block_widgets_.at(block_widget::palette))["cell"_key] = preview_size_;
      for (const auto& [id, b] : brush_buttons_)
        if (auto it = buttons_.find(id); it != buttons_.end())
          size_preview(*it->second, preview_size_);
    } else if (widget_id == edges_id_) {
      em.set_show_tile_edges(payload.get_as<bool>("value"_key, false));
    } else if (widget_id == ramp_rise_id_) {
      const int32_t choice = std::clamp(payload.get_as<int32_t>("value"_key, 0), 0, 4);
      em.set_tile_ramp_rise(choice == 0 ? std::nullopt : std::optional(static_cast<view_heading>(choice - 1)));
    } else if (widget_id == size_id_) {
      em.set_tile_brush_size(payload.get_as<int32_t>("value"_key, 1));
    } else if (widget_id == stamp_id_) {
      const int32_t index = payload.get_as<int32_t>("value"_key, 0);
      if (index > 0 && static_cast<size_t>(index) < stamp_groups_.size()) {
        em.set_tile_brush({tile_brush::kind_t::stamp, stamp_groups_[static_cast<size_t>(index)], -1});
        if (em.current_tile_tool() == tile_tool::none || em.current_tile_tool() == tile_tool::pick)
          em.set_tile_tool(tile_tool::brush);
      } else if (em.current_tile_brush().kind == tile_brush::kind_t::stamp) {
        em.set_tile_brush({});
      }
    } else if (widget_id == variant_id_) {
      tile_brush b = em.current_tile_brush();
      b.variant = payload.get_as<int32_t>("value"_key, 0) - 1;
      em.set_tile_brush(b);
    } else if (widget_id == filter_id_) {
      const int32_t index = payload.get_as<int32_t>("value"_key, 0);
      filter_group_ = index >= 0 && static_cast<size_t>(index) < filter_groups_.size()
          ? filter_groups_[static_cast<size_t>(index)]
          : 0;
      refresh(gs);
      return;
    }
    update_checked(gs);
  }
}

// ── registration ─────────────────────────────────────────────────────────────

void register_tile_palette_window() {
  auto picker = dynamic_ptr{"TileStampPicker"_rkey, {}};
  picker->addField("cell"_rkey, field{int32_t{32}, attr<DisplayName>("Cell Size"), attr<Category>("Layout")});
  picker->addField("max_height"_rkey, field{480.0f, attr<DisplayName>("Maximum Height"), attr<Category>("Layout")});
  (*picker)[dynamic::CLASS].addAttribute(attr<DisplayName>("TileStampPicker"));
  (*picker)[dynamic::CLASS].addAttribute(attr<Description>("The Tiles panel's stamp sub-selection."));
  dynamic::addClass("wish"_key, std::move(picker), "Element"_key,
      dynamic::make_factory<wish::ui_element>("wish"_key, "TileStampPicker"_key));

  auto palette = dynamic_ptr{"BlockPalette"_rkey, {}};
  palette->addField("cell"_rkey, field{int32_t{64}, attr<DisplayName>("Cell Size"), attr<Category>("Layout")});
  (*palette)[dynamic::CLASS].addAttribute(attr<DisplayName>("BlockPalette"));
  (*palette)[dynamic::CLASS].addAttribute(
      attr<Description>("The Tiles panel's block shapes and colors (spec/71_block_shapes)."));
  dynamic::addClass("wish"_key, std::move(palette), "Element"_key,
      dynamic::make_factory<wish::ui_element>("wish"_key, "BlockPalette"_key));

  auto guide = dynamic_ptr{"BlockGuide"_rkey, {}};
  guide->addField("size"_rkey, field{int32_t{160}, attr<DisplayName>("Size"), attr<Category>("Layout")});
  (*guide)[dynamic::CLASS].addAttribute(attr<DisplayName>("BlockGuide"));
  (*guide)[dynamic::CLASS].addAttribute(
      attr<Description>("The Tiles panel's reference tile of the block side under the pointer."));
  dynamic::addClass("wish"_key, std::move(guide), "Element"_key,
      dynamic::make_factory<wish::ui_element>("wish"_key, "BlockGuide"_key));

  auto proto = dynamic_ptr{"TilePaletteWindow"_rkey, {}};
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("TilePaletteWindow"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(
      "Tile tools, brush size and the terrain groups, stamps and tiles of the selected tilemap's tileset. "
      "See spec/30_tilemaps/DESIGN.md section 6.2."));
  dynamic::addClass("genie"_key, std::move(proto), key_t{0U},
      dynamic::make_factory<tile_palette_window>("genie"_key, "TilePaletteWindow"_key));
}

} // namespace bdg::genie
