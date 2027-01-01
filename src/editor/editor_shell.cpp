// MIT License © 2026 Binary Dice Games
/// @file editor_shell.cpp
/// @brief Implementation of the EditorShell form (editor_shell.hpp).
#include "src/imgui/ui_scale.hpp"
#include "src/editor/editor_shell.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/build_window.hpp"
#include "src/editor/scene_edits.hpp"
#include "src/editor/sketch_commands.hpp"
#include "src/events/event_manager.hpp"
#include "src/i18n/localization_manager.hpp"
#include "src/packaging/vfs.hpp"
#include "src/persistence/save_manager.hpp"
#include "src/scene/sketch_layer.hpp"
#include "src/editor/prefab_mode.hpp"

#include "src/editor/asset_window.hpp"
#include "src/editor/editor_command.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/editor/editor_ui_util.hpp"
#include "src/editor/hierarchy_window.hpp"
#include "src/editor/inspector_window.hpp"
#include "src/editor/layers_window.hpp"
#include "src/editor/animation_session.hpp"
#include "src/editor/animation_window.hpp"
#include "src/editor/history_window.hpp"
#include "src/editor/world_commands.hpp"
#include "src/editor/world_window.hpp"
#include "src/imgui/thumbnail_generator.hpp"
#include "src/editor/log_window.hpp"
#include "src/editor/performance_window.hpp"
#include "src/editor/sketch_panel.hpp"
#include "src/editor/sketch_tool.hpp"
#include "src/editor/tile_palette_window.hpp"
#include "src/logging/genie_log.hpp"
#include "src/metadata/asset_info.hpp"
#include "src/metadata/info_paths.hpp"
#include "src/editor/nav_mesh_editor_window.hpp"
#include "src/math/field_vector_view.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/scene_manager.hpp"

#include "src/bison/bison_common.hpp"
#include "src/rmi/shared/ids.hpp"

#include <iterator>
#include <ui/ui_importer.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <limits>
#include <set>
#include <sstream>
#include <utility>

namespace bdg::genie {

using namespace bdg::bison;
namespace wish = bdg::wish;

namespace {

// ── JSON building ────────────────────────────────────────────────────────────

/// @brief @p s as a JSON string literal.
std::string q(const std::string& s) {
  std::string out = "\"";
  for (char c : s) {
    switch (c) {
    case '"':
      out += "\\\"";
      break;
    case '\\':
      out += "\\\\";
      break;
    case '\n':
      out += "\\n";
      break;
    default:
      out += c;
    }
  }
  return out + "\"";
}

/// @brief Builds one `"key": {...}` child entry, numbering `"order"` so
///        children render in declaration order.
class children_builder {
 public:
  children_builder& add(const std::string& key, const std::string& body) {
    if (!out_.empty())
      out_ += ",";
    out_ += q(key) + ":{" + body + ",\"order\":" + std::to_string(order_++) + "}";
    return *this;
  }
  std::string str() const {
    return "\"children\":{" + out_ + "}";
  }

 private:
  std::string out_;
  int order_ = 0;
};

std::string menu_item(const std::string& label, const std::string& shortcut = {}, const std::string& icon = {}) {
  std::string b = "\"type\":\"MenuItem\",\"label\":" + q(label);
  if (!shortcut.empty())
    b += ",\"shortcut\":" + q(shortcut) + ",\"shortcut_scope\":\"app\"";
  if (!icon.empty())
    b += ",\"icon\":" + q(icon);
  return b;
}

std::string icon_button(const std::string& icon, const std::string& tooltip) {
  return "\"type\":\"Button\",\"label\":\"\",\"icon\":" + q(icon) + ",\"tooltip\":" + q(tooltip);
}

constexpr const char* kSeparator = "\"type\":\"Separator\"";

/// The view mode menu's pitches, in order; an item's id is `p<value>`.
constexpr view_pitch kViewPitches[] = {view_pitch::top, view_pitch::side, view_pitch::isometric};

/// Names of `pivot_mode`, by enum index: the menu items and the button label.
constexpr const char* kPivotItems[] = {"Selection Center", "Individual Pivots", "Active Object"};
constexpr const char* kPivotLabels[] = {"Center", "Individual", "Active"};

/// What the Game panel's aspect menu offers, in menu order.
struct game_aspect {
  const char* label;
  float width, height; ///< The ratio; zero for the two that name none.
};
constexpr game_aspect kGameAspects[] = {{"Project", 0, 0}, {"4:3", 4, 3}, {"3:2", 3, 2}, {"16:10", 16, 10},
    {"16:9", 16, 9}, {"21:9", 21, 9}, {"32:9", 32, 9}, {"9:16", 9, 16}, {"Free", 0, 0}};
constexpr size_t kProjectAspect = 0;
constexpr size_t kFreeAspect = std::size(kGameAspects) - 1;

/// The screen the Game panel stands for under kGameAspects[@p index]: the
/// @p project resolution, widened or narrowed to the ratio at the same height
/// (cameras frame by height); zero (no fixed screen) for Free.
vec2 game_reference_size(size_t index, vec2 project) {
  if (index == kFreeAspect)
    return {0.0f, 0.0f};
  if (index == kProjectAspect)
    return project;
  const game_aspect& a = kGameAspects[index];
  return {std::round(project.y * a.width / a.height), project.y};
}

/// Key of Scene view @p view's window: "scene", "scene2"... "scene4".
std::string scene_window(int32_t view) {
  return view == 0 ? "scene" : "scene" + std::to_string(view + 1);
}

/// Its title: "Scene", "Scene 2"...
std::string scene_title(int32_t view) {
  return view == 0 ? "Scene" : "Scene " + std::to_string(view + 1);
}

/// Display names of `viewport_debug_view`, by enum index.
const std::vector<std::string>& debug_view_names() {
  static const std::vector<std::string> names{
      "Lit", "Wireframe", "Albedo (Color Buffer)", "Normals (Normal Buffer)",
      "Lighting Only", "Shadow Buffer", "Occlusion", "Sight"};
  return names;
}

// ── Scene helpers ────────────────────────────────────────────────────────────

/// @brief Every `*.scene` file under @p root (sandbox-relative, sorted),
///        skipping engine-internal directories.
std::vector<std::string> list_scene_files(const std::filesystem::path& root) {
  namespace fs = std::filesystem;
  std::vector<std::string> out;
  std::error_code ec;
  if (!fs::exists(root, ec))
    return out;
  for (auto it = fs::recursive_directory_iterator(root, ec); !ec && it != fs::recursive_directory_iterator();
       it.increment(ec)) {
    auto rel = fs::relative(it->path(), root, ec).generic_string();
    if (rel.rfind("res/", 0) == 0 || rel.rfind(std::string(kGenieIconDir) + "/", 0) == 0)
      continue;
    if (it->is_regular_file(ec) && it->path().extension() == ".scene")
      out.push_back(rel);
  }
  std::sort(out.begin(), out.end());
  return out;
}

/// @brief Registers @p tree's elements in the session object table (wish id)
///        and returns path -> wish id.
std::map<std::string, uint64_t> stamp_ids(bison::rmi::context& c, wish::ui_tree& tree) {
  std::map<std::string, uint64_t> ids;
  for (auto& [path, elem] : tree) {
    key_t id = rmi::shared::generate_id();
    c.put_object(id, elem);
    elem["__wish_id"_key] = id;
    scale_ui_sizes(*elem);
    ids[path] = id.id;
  }
  return ids;
}

} // namespace

// ── Frame Selected math ──────────────────────────────────────────────────────

std::optional<rect> selection_world_bounds(context& ctx, const std::vector<object_ref>& refs) {
  constexpr float inf = std::numeric_limits<float>::infinity();
  rect bounds{{inf, inf}, {-inf, -inf}};
  bool any = false;
  auto grow = [&](vec2 p) {
    bounds.min.x = std::min(bounds.min.x, p.x);
    bounds.min.y = std::min(bounds.min.y, p.y);
    bounds.max.x = std::max(bounds.max.x, p.x);
    bounds.max.y = std::max(bounds.max.y, p.y);
    any = true;
  };
  for (const auto& ref : refs) {
    object* obj = resolve_object(ctx, ref);
    if (!obj)
      continue;
    transform2d world = obj->world_transform();
    auto* mesh = obj->component_as<sprite_component>();
    if (mesh && mesh->cell_count() > 0) {
      for (int i = 0; i < mesh->cell_count(); ++i) {
        rect local = mesh->local_cell_rect(i);
        grow(world.apply({local.min.x, local.min.y}));
        grow(world.apply({local.max.x, local.min.y}));
        grow(world.apply({local.max.x, local.max.y}));
        grow(world.apply({local.min.x, local.max.y}));
      }
    } else {
      grow(world.apply({0.0f, 0.0f}));
    }
  }
  if (!any)
    return std::nullopt;
  return bounds;
}

std::pair<vec2, float> frame_camera(const rect& bounds, float view_w, float view_h, float current_zoom) {
  vec2 center{(bounds.min.x + bounds.max.x) * 0.5f, (bounds.min.y + bounds.max.y) * 0.5f};
  float w = bounds.max.x - bounds.min.x;
  float h = bounds.max.y - bounds.min.y;
  if (w <= 1e-3f && h <= 1e-3f)
    return {center, current_zoom};
  if (view_w <= 0.0f || view_h <= 0.0f)
    return {center, current_zoom};
  constexpr float margin = 1.2f;
  float zoom = std::min(view_w / std::max(w * margin, 1e-3f), view_h / std::max(h * margin, 1e-3f));
  zoom = std::clamp(zoom, 0.05f, 20.0f);
  return {center, zoom};
}

// ── editor_shell ─────────────────────────────────────────────────────────────

editor_shell::editor_shell(dynamic&& base) : form(std::move(base)) {}

editor_shell::~editor_shell() {
  if (!sync_ctx_)
    return;
  // Same dispatch-aware unsubscribe as ~hierarchy_window()
  // (spec/09_editor/DESIGN.md section 3, "Destructor").
  auto do_unsubscribe = [&](context& gs) {
    gs.on_close_requested = {};
    if (gs.event_manager) {
      gs.event_manager->unsubscribe(scene_changed_sub_);
      gs.event_manager->unsubscribe(select_sub_);
      gs.event_manager->unsubscribe(history_sub_);
      gs.event_manager->unsubscribe(view_sub_);
    }
  };
  if (wish::detail::current_context) {
    do_unsubscribe(static_cast<context&>(*wish::detail::current_context));
  } else {
    auto sess = wish::context_wlock{*sync_ctx_};
    do_unsubscribe(static_cast<context&>(*sess));
  }
  if (!prompt_root_.empty())
    remove_objects_at(prompt_root_);
  if (!dialog_root_.empty())
    remove_objects_at(dialog_root_);
}

template <typename Panel>
std::shared_ptr<Panel> editor_shell::make_panel(key_t klass, const std::string& short_name) {
  auto panel = dynamic::instantiate<Panel>("genie"_key, klass);
  if (scene_name_.id)
    if (auto name = lookup_registered_key_name(scene_name_.id))
      (*panel)["scene"_key] = *name;
  panel->init(ctx(), sync_ctx_);
  // The panel registered its root Window under its own top-level key (its
  // __path__); find it to dock it (DockArea names windows by __path__) and
  // to keep it closable only through Window > <panel>.
  auto& s = sess();
  for (auto& [path, elem] : s.ui_objects) {
    if (!elem || path.find('.') != std::string::npos)
      continue;
    auto h = s.top_level_handlers.find(key_t{path});
    if (h == s.top_level_handlers.end() || h->second != panel.get())
      continue;
    (*elem)["closable"_key] = false;
    panel_paths_[short_name] = path;
    break;
  }
  return panel;
}

void editor_shell::bind(const std::string& path, action act, std::string arg, int32_t view) {
  auto it = path_ids_.find(path);
  if (it != path_ids_.end())
    actions_[it->second] = bound_action{act, std::move(arg), view};
}

wish::ui_element_ptr editor_shell::element(const std::string& path) const {
  auto& s = const_cast<editor_shell*>(this)->sess();
  auto key = path.empty() ? internal_root_key_ : internal_root_key_ + "." + path;
  auto it = s.ui_objects.find(key);
  return it != s.ui_objects.end() ? it->second : wish::ui_element_ptr{};
}

wish::ui_element_ptr editor_shell::active_viewport(context& gs) const {
  return element(scene_window(gs.editor_manager ? gs.editor_manager->active_view() : 0) + ".view");
}

wish::ui_element_ptr editor_shell::panel(const std::string& short_name) const {
  if (auto own = element(short_name))
    return own;
  const auto path = panel_paths_.find(short_name);
  if (path == panel_paths_.end())
    return {};
  auto& objects = const_cast<editor_shell*>(this)->sess().ui_objects;
  auto it = objects.find(path->second);
  return it != objects.end() ? it->second : wish::ui_element_ptr{};
}

void editor_shell::sync_scene_views(context& gs) {
  auto& em = *gs.editor_manager;
  auto open = [&](int32_t v) {
    auto window = element(scene_window(v));
    return window && window->get_as<bool>("visible"_key, true);
  };
  auto active = active_viewport(gs);
  for (int32_t v = 0; v < kMaxSceneViews; ++v) {
    if (views_opened_[static_cast<size_t>(v)] || !open(v))
      continue;
    views_opened_[static_cast<size_t>(v)] = true;
    if (auto view = element(scene_window(v) + ".view"); view && active)
      for (const key_t part : {"camera_position"_key, "camera_zoom"_key})
        (*view)[part] = (*active)[part];
  }
  if (!open(em.active_view()))
    for (int32_t v = 0; v < kMaxSceneViews; ++v)
      if (open(v)) {
        em.set_active_view(v);
        break;
      }
}

std::string editor_shell::build_layout_json(context& gs) {
  (void)gs;
  // Menu bar.
  children_builder file;
  file.add("new", menu_item("&New Scene", "Ctrl+N", genie_icon("scene")))
      .add("open", menu_item("&Open Scene...", "Ctrl+O", wish_icon("folder_open")))
      .add("sep", kSeparator)
      .add("save", menu_item("&Save Scene", "Ctrl+S", wish_icon("save")))
      .add("save_as", menu_item("Save Scene &As...", "Ctrl+Shift+S"))
      .add("sep2", kSeparator)
      .add("close_prefab", menu_item("&Close Prefab", {}, genie_icon("prefab")))
      .add("sep3", kSeparator)
      .add("build", menu_item("&Build", "Ctrl+B", genie_icon("package")))
      .add("build_run", menu_item("Build and R&un", "Ctrl+Shift+B"))
      .add("clean_build", menu_item("C&lean Build"))
      .add("sep4", kSeparator)
      .add("exit", menu_item("E&xit", {}, wish_icon("close")));

  children_builder edit;
  edit.add("undo", menu_item("&Undo", "Ctrl+Z", wish_icon("undo")))
      .add("redo", menu_item("&Redo", "Ctrl+Y, Ctrl+Shift+Z", wish_icon("redo")))
      .add("sep1", kSeparator)
      .add("duplicate", menu_item("D&uplicate", "Ctrl+D", wish_icon("copy")))
      .add("delete", menu_item("&Delete", "Del", wish_icon("delete")))
      .add("rename", menu_item("Re&name", "F2", wish_icon("edit")))
      .add("sep2", kSeparator)
      .add("frame", menu_item("&Frame Selected", "F", genie_icon("frame")))
      .add("sep3", kSeparator)
      .add("play", menu_item("&Play", "Ctrl+P", wish_icon("play")))
      .add("pause", menu_item("Pa&use", "Ctrl+Shift+P", wish_icon("pause")))
      .add("step", menu_item("S&tep", "Ctrl+Alt+P", genie_icon("step")))
      .add(
          "clear_save_data",
          menu_item("Clear Sa&ve Data", {}, wish_icon("delete")))
      .add("sep4", kSeparator)
      .add("pan", menu_item("&Pan Tool", "Q", genie_icon("pan")))
      .add("move", menu_item("&Move Tool", "W", genie_icon("move")))
      .add("rotate", menu_item("R&otate Tool", "E", genie_icon("rotate")))
      .add("scale", menu_item("&Scale Tool", "R", genie_icon("scale")))
      .add("bone", menu_item("&Bone Tool", "Y", genie_icon("bone")))
      .add("rect_tool", menu_item("Re&ct Tool", "T", genie_icon("tile_rect")));

  // Create menu: JSON templates (object_templates.hpp) + Object subclasses.
  create_choices_.clear();
  children_builder create;
  create.add("layer", menu_item("&Layer", {}, genie_icon("layers")))
      .add("sketch_layer", menu_item("S&ketch Layer", {}, wish_icon("edit")))
      .add("layer_sep", kSeparator);
  int cat_index = 0;
  for (auto& [category, list] : object_create_choices(gs.project_dir, gs.resource_dir)) {
    children_builder items;
    int i = 0;
    for (auto& c : list) {
      items.add("i" + std::to_string(i++), menu_item(c.label, {}, c.icon));
      create_choices_.push_back(std::move(c));
    }
    create.add("c" + std::to_string(cat_index++), "\"type\":\"Menu\",\"label\":" + q(category) + "," + items.str());
  }

  children_builder modes;
  for (size_t i = 0; i < debug_view_names().size(); ++i)
    modes.add("m" + std::to_string(i), menu_item(debug_view_names()[i]));

  children_builder view;
  view.add("grid", menu_item("Show &Grid", {}, genie_icon("grid")))
      .add("snap", menu_item("Snap to Grid", {}, genie_icon("snap")))
      .add("post_fx", menu_item("&Preview Post-Processing", {}, genie_icon("camera")))
      .add("cull", menu_item("Preview Cull &Volumes", {}, genie_icon("cull_volume")))
      .add("particles", menu_item("Preview P&articles", {}, genie_icon("particles")))
      .add("nav", menu_item("Show &Navigation Overlay", {}, genie_icon("navigation")))
      .add("physics", menu_item("Show &Colliders && Occluders", {}, genie_icon("rigidbody")))
      .add("tile_grid", menu_item("Show &Tile Grid", {}, genie_icon("tilemap")))
      .add("side_walls", menu_item("Side &Walls", {}, genie_icon("tilemap")))
      .add("world", menu_item("Show &World", {}, genie_icon("scene")))
      .add("view3d", menu_item("&3D View", {}, genie_icon("camera")))
      .add("hide_nearer", menu_item("Hide Nearer Slices", {}, genie_icon("tilemap")))
      .add("sketch_mode", menu_item("S&ketch Mode", "K", wish_icon("edit")))
      .add("show_sketch", menu_item("Show S&ketches", {}, wish_icon("edit")))
      .add("sep", kSeparator)
      .add("mode", "\"type\":\"Menu\",\"label\":\"&Render Mode\"," + modes.str());

  children_builder window;
  window.add("scene", menu_item("&Scene", {}, genie_icon("scene")));
  for (int32_t v = 1; v < kMaxSceneViews; ++v)
    window.add(scene_window(v), menu_item("Scene &" + std::to_string(v + 1), {}, genie_icon("scene")));
  window.add("game", menu_item("&Game", {}, genie_icon("camera")))
      .add("layers", menu_item("La&yers", {}, genie_icon("layers")))
      .add("hierarchy", menu_item("&Hierarchy", {}, wish_icon("tree")))
      .add("inspector", menu_item("&Inspector", {}, wish_icon("tune")))
      .add("assets", menu_item("&Assets", {}, wish_icon("folder")))
      .add("world", menu_item("&World", {}, genie_icon("scene")))
      .add("navigation", menu_item("&Navigation", {}, genie_icon("navigation")))
      .add("log", menu_item("&Log", {}, wish_icon("document")))
      .add("performance", menu_item("&Performance", {}, genie_icon("camera")))
      .add("tiles", menu_item("&Tiles", {}, genie_icon("tilemap")))
      .add("sketch", menu_item("S&ketch", {}, wish_icon("edit")))
      .add("history", menu_item("Hi&story", {}, wish_icon("history")))
      .add("animation", menu_item("Ani&mation", {}, genie_icon("sprite")))
      .add("sep", kSeparator)
      .add("reset", menu_item("&Reset Layout", {}, wish_icon("refresh")));

  children_builder menu;
  menu.add("file", "\"type\":\"Menu\",\"label\":\"&File\"," + file.str())
      .add("edit", "\"type\":\"Menu\",\"label\":\"&Edit\"," + edit.str())
      .add("create", "\"type\":\"Menu\",\"label\":\"&Create\"," + create.str())
      .add("view", "\"type\":\"Menu\",\"label\":\"&View\"," + view.str())
      .add("window", "\"type\":\"Menu\",\"label\":\"&Window\"," + window.str())
      .add("status", "\"type\":\"Label\",\"text\":\"\"");

  // Where rotate and scale act from when several objects are selected.
  children_builder pivots;
  for (size_t i = 0; i < std::size(kPivotItems); ++i)
    pivots.add("p" + std::to_string(i), menu_item(kPivotItems[i]));

  // Main toolbar (the DockSpaceViewport header strip).
  children_builder toolbar;
  toolbar.add("undo", icon_button(wish_icon("undo"), "Undo (Ctrl+Z)"))
      .add("redo", icon_button(wish_icon("redo"), "Redo (Ctrl+Y)"))
      .add("sep1", "\"type\":\"Label\",\"text\":\" \"")
      .add("pan", icon_button(genie_icon("pan"), "Pan (Q)"))
      .add("move", icon_button(genie_icon("move"), "Move (W)"))
      .add("rotate", icon_button(genie_icon("rotate"), "Rotate (E)"))
      .add("scale", icon_button(genie_icon("scale"), "Scale (R)"))
      .add("bone", icon_button(genie_icon("bone"), "Bone (Y)"))
      .add("rect_tool", icon_button(genie_icon("tile_rect"), "Rect (T)"))
      .add("pivot",
          "\"type\":\"MenuButton\",\"label\":\"Center\",\"icon\":" + q(genie_icon("center")) +
              ",\"tooltip\":\"Pivot for rotating and scaling several objects\"," + pivots.str())
      .add("space",
          "\"type\":\"Button\",\"label\":\"Local\",\"tooltip\":\"Gizmo axes: the object's (Local) or the "
          "world's (Global)\"")
      .add("sep2", "\"type\":\"Label\",\"text\":\" \"")
      .add("grid", icon_button(genie_icon("grid"), "Show Grid"))
      .add("snap", icon_button(genie_icon("snap"), "Snap to Grid: moved objects snap to tile centres and corners"))
      .add("post_fx", icon_button(genie_icon("camera"), "Preview the camera's post-processing"))
      .add("nav", icon_button(genie_icon("navigation"), "Show Navigation Overlay"))
      .add("physics", icon_button(genie_icon("rigidbody"), "Show Colliders & Occluders"))
      .add("tiles", icon_button(genie_icon("tile_brush"), "Paint Tiles (select a tilemap)"))
      .add("blocks", icon_button(genie_icon("prefab"), "Build with Blocks (select a tilemap)"))
      .add("sketch", icon_button(genie_icon("sketch"), "Sketch Mode (K)"))
      .add("spring_l", "\"type\":\"Spring\"")
      .add("build", icon_button(genie_icon("package"), "Build packages (Ctrl+B)"))
      .add("play", icon_button(wish_icon("play"), "Play (Ctrl+P)"))
      .add("pause", icon_button(wish_icon("pause"), "Pause (Ctrl+Shift+P)"))
      .add("step", icon_button(genie_icon("step"), "Step (Ctrl+Alt+P)"))
      .add("spring_r", "\"type\":\"Spring\"");

  // Scene panel: overlay toolbar + fill-mode viewport.
  // "Icons" filter (Unity's Gizmos menu): which edit-mode Viewport icons draw.
  gizmo_categories_ = viewport_icon_categories();
  children_builder gizmo_items;
  for (size_t i = 0; i < gizmo_categories_.size(); ++i)
    gizmo_items.add("g" + std::to_string(i), menu_item(gizmo_categories_[i]));
  // "Language" preview (spec/44_game_ui section 11): re-resolves every
  // $$KEY text of the session; `qps` is the pseudo-locale.
  preview_languages_.clear();
  children_builder language_items;
  if (gs.localization_manager)
    for (const auto& lang : gs.localization_manager->languages()) {
      preview_languages_.push_back(lang.code);
      language_items.add("l" + std::to_string(preview_languages_.size() - 1),
          menu_item(lang.name.empty() ? lang.code : lang.name + " (" + lang.code + ")"));
    }
  preview_languages_.push_back("qps");
  language_items.add("l" + std::to_string(preview_languages_.size() - 1), menu_item("Pseudo-localized (qps)"));
  // Which way the Scene view looks (spec/53_view_directions).
  children_builder directions;
  for (int i = 0; i < 4; ++i)
    directions.add("d" + std::to_string(i), menu_item(view_heading_name(static_cast<view_heading>(i))));
  // From above, the side or isometrically (spec/55, spec/61).
  children_builder pitches;
  for (view_pitch p : kViewPitches)
    pitches.add("p" + std::to_string(static_cast<int>(p)), menu_item(view_pitch_name(p)));
  children_builder bar;
  bar.add("view3d",
         "\"type\":\"Button\",\"label\":\"2D\",\"tooltip\":\"Show the Scene view flat (2D) or in perspective "
         "(3D)\"")
      .add("pitch",
         "\"type\":\"MenuButton\",\"label\":\"Top\",\"tooltip\":\"Look down on the floor, level from the side, or "
         "isometrically\"," + pitches.str())
      .add("direction",
         "\"type\":\"MenuButton\",\"label\":\"North\",\"tooltip\":\"Which way the Scene view looks "
         "(, and . turn it)\"," + directions.str())
      .add("mode", "\"type\":\"MenuButton\",\"label\":\"Lit\",\"icon\":" + q(genie_icon("render_mode")) + "," + modes.str())
      .add("frame", icon_button(genie_icon("frame"), "Frame Selected (F)"))
      .add("reset", icon_button(genie_icon("center"), "Reset Camera"))
      .add("gizmos",
          "\"type\":\"MenuButton\",\"label\":\"Icons\",\"tooltip\":\"Which component icons the Scene view draws\"," +
              gizmo_items.str())
      .add("language",
          "\"type\":\"MenuButton\",\"label\":\"Language\",\"tooltip\":\"Preview the game's text in a "
          "language\"," + language_items.str());
  std::string scene_name = lookup_registered_key_name(scene_name_.id).value_or(std::string{});
  auto scene_window_json = [&](int32_t v) {
    children_builder scene_children;
    scene_children.add("bar", "\"type\":\"HorizontalLayout\",\"spacing\":4.0," + bar.str())
        .add("view", "\"type\":\"Viewport\",\"scene\":" + q(scene_name) + ",\"view\":" + std::to_string(v) +
                ",\"width\":-1,\"height\":-1");
    return "\"type\":\"Window\",\"title\":" + q(scene_title(v)) + ",\"width\":800,\"height\":600,\"visible\":" +
        (v == 0 ? "true" : "false") + ",\"flags\":" +
        std::to_string(8 /* NoScrollbar */ | 16 /* NoScrollWithMouse */) + "," + scene_children.str();
  };

  // The Game panel's bar: which screen shape it shows the game on.
  children_builder aspects;
  for (size_t i = 0; i < std::size(kGameAspects); ++i)
    aspects.add("a" + std::to_string(i), menu_item(kGameAspects[i].label));
  children_builder game_bar;
  game_bar.add("aspect",
      "\"type\":\"MenuButton\",\"label\":\"Project\",\"tooltip\":\"Aspect ratio of the screen the game is shown "
      "on (Free: the panel's own)\"," + aspects.str());
  children_builder game_children;
  game_children.add("bar", "\"type\":\"HorizontalLayout\",\"spacing\":4.0," + game_bar.str())
      .add("view", "\"type\":\"Viewport\",\"scene\":\"*\",\"width\":-1,\"height\":-1,\"game_view\":true");

  // Default dock layout (DESIGN section 3): Layers over Hierarchy | Scene | Inspector,
  // Assets and friends tabbed below the Scene. Tabs follow the listed order.
  auto area = [&](const std::vector<std::string>& panels, const std::string& focused = {}) {
    std::string windows;
    for (auto& p : panels) {
      if (!windows.empty())
        windows += "\n";
      windows += panel_paths_[p];
    }
    std::string b = "\"type\":\"DockArea\",\"windows\":" + q(windows);
    if (!focused.empty())
      b += ",\"focused\":" + q(panel_paths_[focused]);
    return b;
  };
  auto split = [&](const char* dir, float ratio, const std::string& near_body, const std::string& far_body) {
    children_builder c;
    c.add("a", near_body).add("b", far_body);
    std::ostringstream r;
    r << ratio;
    return "\"type\":\"DockSplit\",\"dir\":\"" + std::string(dir) + "\",\"ratio\":" + r.str() + "," + c.str();
  };
  // The Scene windows quarter the centre; the closed ones take no room.
  const std::string scenes = split("right", 0.5f, split("down", 0.5f, area({"scene4"}), area({"scene2"})),
      split("down", 0.5f, area({"scene3"}), area({"scene", "game"}, "scene")));
  std::string tree = split(
      "left",
      0.23f,
      split("up", 0.3f, area({"layers"}), area({"hierarchy"})),
      split(
          "right",
          0.42f,
          area({"inspector", "tiles", "sketch", "history"}, "inspector"),
          split("down", 0.45f, area({"assets", "world", "animation", "navigation", "log", "performance"}, "assets"), scenes)));
  children_builder layout;
  layout.add("root", tree);

  children_builder root;
  root.add("menu", "\"type\":\"MenuBar\"," + menu.str())
      .add("toolbar", "\"type\":\"HorizontalLayout\",\"spacing\":4.0," + toolbar.str());
  for (int32_t v = 0; v < kMaxSceneViews; ++v)
    root.add(scene_window(v), scene_window_json(v));
  root.add(
          "game",
          "\"type\":\"Window\",\"title\":\"Game\",\"width\":800,\"height\":600,\"flags\":" +
              std::to_string(8 | 16) +
              "," + game_children.str())
      .add(
          "layout",
          "\"type\":\"DockLayout\",\"version\":" + std::to_string(kEditorDockLayoutVersion) + "," + layout.str());

  // ImGuiDockNodeFlags_NoWindowMenuButton (internal flag, 1 << 14): no
  // collapse/window-menu arrow in front of every panel's tab, as in
  // Godot/Unity.
  return "{\"type\":\"DockSpaceViewport\",\"id\":" + q(kEditorDockspaceId) + ",\"flags\":16384," + root.str() + "}";
}

void editor_shell::on_init() {
  internal_root_key_ = next_available_key("__genie_editor_shell_");
  auto& gs = static_cast<context&>(sess());
  if (auto* scene_f = findField<std::string>("scene"_key); scene_f && !scene_f->empty()) {
    register_key_name(hash(scene_f->c_str()), *scene_f);
    scene_name_ = key_t{*scene_f};
  }
  if (gs.editor_manager) {
    gs.editor_manager->mark_ui_attached();
    if (scene_name_.id)
      gs.editor_manager->set_active_scene(scene_name_);
  }

  // Panels first: their root keys go into the DockLayout below.
  layers_ = make_panel<layers_window>("LayersWindow"_key, "layers");
  hierarchy_ = make_panel<hierarchy_window>("HierarchyWindow"_key, "hierarchy");
  inspector_ = make_panel<inspector_window>("InspectorWindow"_key, "inspector");
  assets_ = make_panel<asset_window>("AssetWindow"_key, "assets");
  navigation_ = make_panel<nav_mesh_editor_window>("NavMeshEditorWindow"_key, "navigation");
  log_ = make_panel<log_window>("LogWindow"_key, "log");
  performance_ = make_panel<performance_window>("PerformanceWindow"_key, "performance");
  if (auto it = gs.ui_objects.find(panel_paths_["performance"]); it != gs.ui_objects.end() && it->second)
    (*it->second)["visible"_key] = false;
  on_panel_visibility_changed(gs);
  tiles_ = make_panel<tile_palette_window>("TilePaletteWindow"_key, "tiles");
  sketch_ = make_panel<sketch_panel>("SketchPanel"_key, "sketch");
  history_ = make_panel<history_window>("HistoryWindow"_key, "history");
  world_ = make_panel<world_window>("WorldWindow"_key, "world");
  animation_ = make_panel<animation_window>("AnimationWindow"_key, "animation");
  // wish renders top-level windows in hash order and a window takes focus
  // (so its dock tab) when it first appears: the default tabs' neighbours
  // must not, or one of them replaces the Inspector or the Assets panel.
  for (const char* tab : {"tiles", "sketch", "history", "world", "animation", "navigation", "log", "performance"})
    if (auto it = gs.ui_objects.find(panel_paths_[tab]); it != gs.ui_objects.end() && it->second)
      (*it->second)["flags"_key] =
          it->second->get_as<int32_t>("flags"_key, 0) | (1 << 12); // NoFocusOnAppearing
  build_ = dynamic::instantiate<build_window>("genie"_key, "BuildWindow"_key);
  build_->init(ctx(), sync_ctx_);
  for (int32_t v = 0; v < kMaxSceneViews; ++v)
    panel_paths_[scene_window(v)] = internal_root_key_ + "_" + scene_window(v);
  panel_paths_["game"] = internal_root_key_ + "_game";

  auto tree = wish::import_json(build_layout_json(gs));
  path_ids_ = stamp_ids(ctx(), tree);
  // A Scene Window's __path__ is its ImGui identity (and what DockArea
  // names): make it unique per shell rather than the bare relative "scene".
  for (int32_t v = 0; v < kMaxSceneViews; ++v)
    tree.with(scene_window(v), [&](const auto& e) { (*e)["__path__"_key] = panel_paths_[scene_window(v)]; });
  tree.with("game", [&](const auto& e) { (*e)["__path__"_key] = panel_paths_["game"]; });
  sess().ui_objects.merge(std::move(tree), internal_root_key_);

  bind("menu.file.new", action::new_scene);
  bind("menu.file.open", action::open_scene);
  bind("menu.file.save", action::save_scene);
  bind("menu.file.save_as", action::save_scene_as);
  bind("menu.file.close_prefab", action::close_prefab);
  bind("menu.file.build", action::build);
  bind("menu.file.build_run", action::build_run);
  bind("menu.file.clean_build", action::clean_build);
  bind("menu.file.exit", action::exit_application);
  bind("toolbar.build", action::build);
  bind("menu.edit.undo", action::undo);
  bind("menu.edit.redo", action::redo);
  bind("menu.edit.duplicate", action::duplicate);
  bind("menu.edit.delete", action::remove);
  bind("menu.edit.rename", action::rename);
  bind("menu.edit.frame", action::frame_selected);
  bind("menu.edit.play", action::play);
  bind("menu.edit.pause", action::pause);
  bind("menu.edit.step", action::step);
  bind("menu.edit.clear_save_data", action::clear_save_data);
  bind("toolbar.play", action::play);
  bind("toolbar.pause", action::pause);
  bind("toolbar.step", action::step);
  bind("menu.edit.pan", action::tool_pan);
  bind("menu.edit.move", action::tool_move);
  bind("menu.edit.rotate", action::tool_rotate);
  bind("menu.edit.scale", action::tool_scale);
  bind("menu.edit.bone", action::tool_bone);
  bind("menu.edit.rect_tool", action::tool_rect);
  bind("menu.view.grid", action::toggle_grid);
  bind("menu.view.snap", action::toggle_snap);
  bind("menu.view.post_fx", action::toggle_post_preview);
  bind("menu.view.cull", action::toggle_cull_preview);
  bind("menu.view.particles", action::toggle_particle_preview);
  bind("menu.view.nav", action::toggle_nav_overlay);
  bind("menu.view.physics", action::toggle_physics_overlay);
  bind("menu.view.tile_grid", action::toggle_tile_grid);
  bind("menu.view.side_walls", action::toggle_side_walls);
  bind("menu.view.world", action::toggle_world);
  bind("menu.view.view3d", action::toggle_view_perspective);
  bind("menu.view.hide_nearer", action::toggle_nearer_slices);
  bind("menu.view.sketch_mode", action::toggle_sketch_mode);
  bind("menu.view.show_sketch", action::toggle_show_sketch);
  bind("toolbar.tiles", action::toggle_tile_tool);
  bind("toolbar.blocks", action::toggle_block_tool);
  bind("toolbar.sketch", action::toggle_sketch_mode);
  for (size_t i = 0; i < debug_view_names().size(); ++i) {
    bind("menu.view.mode.m" + std::to_string(i), action::debug_view, std::to_string(i));
  }
  for (const char* p :
      {"scene", "scene2", "scene3", "scene4", "game", "layers", "hierarchy", "inspector", "assets", "navigation", "log",
           "tiles", "sketch", "history", "world", "animation", "performance"})
    bind(std::string("menu.window.") + p, action::toggle_panel, p);
  bind("menu.window.reset", action::reset_layout);
  {
    // Same walk order as build_layout_json() filled create_choices_ in.
    size_t flat = 0;
    int cat_index = 0;
    for (auto& [category, list] : object_create_choices(gs.project_dir, gs.resource_dir)) {
      int i = 0;
      for (size_t n = 0; n < list.size(); ++n)
        bind("menu.create.c" + std::to_string(cat_index) + ".i" + std::to_string(i++), action::create_object,
            std::to_string(flat++));
      ++cat_index;
    }
  }
  bind("menu.create.layer", action::create_layer);
  bind("menu.create.sketch_layer", action::create_sketch_layer);
  bind("toolbar.undo", action::undo);
  bind("toolbar.redo", action::redo);
  bind("toolbar.pan", action::tool_pan);
  bind("toolbar.move", action::tool_move);
  bind("toolbar.rotate", action::tool_rotate);
  bind("toolbar.scale", action::tool_scale);
  bind("toolbar.bone", action::tool_bone);
  bind("toolbar.rect_tool", action::tool_rect);
  bind("toolbar.space", action::toggle_gizmo_space);
  bind("toolbar.grid", action::toggle_grid);
  bind("toolbar.snap", action::toggle_snap);
  for (size_t i = 0; i < std::size(kPivotItems); ++i)
    bind("toolbar.pivot.p" + std::to_string(i), action::pivot_mode, std::to_string(i));
  bind("toolbar.post_fx", action::toggle_post_preview);
  bind("toolbar.nav", action::toggle_nav_overlay);
  bind("toolbar.physics", action::toggle_physics_overlay);
  for (int32_t v = 0; v < kMaxSceneViews; ++v) {
    const std::string bar = scene_window(v) + ".bar.";
    bind(bar + "frame", action::frame_selected, {}, v);
    for (view_pitch p : kViewPitches)
      bind(bar + "pitch.p" + std::to_string(static_cast<int>(p)), action::set_view_pitch,
          std::to_string(static_cast<int>(p)), v);
    bind(bar + "view3d", action::toggle_view_perspective, {}, v);
    bind(bar + "reset", action::reset_camera, {}, v);
    for (int i = 0; i < 4; ++i)
      bind(bar + "direction.d" + std::to_string(i), action::view_direction, std::to_string(i), v);
    for (size_t i = 0; i < debug_view_names().size(); ++i)
      bind(bar + "mode.m" + std::to_string(i), action::debug_view, std::to_string(i), v);
    for (size_t i = 0; i < preview_languages_.size(); ++i)
      bind(bar + "language.l" + std::to_string(i), action::preview_language, preview_languages_[i], v);
    for (size_t i = 0; i < gizmo_categories_.size(); ++i)
      bind(bar + "gizmos.g" + std::to_string(i), action::toggle_gizmo_category, gizmo_categories_[i], v);
  }

  for (size_t i = 0; i < std::size(kGameAspects); ++i)
    bind("game.bar.aspect.a" + std::to_string(i), action::game_aspect, std::to_string(i));

  if (gs.editor_manager) {
    frame_requests_seen_ = gs.editor_manager->frame_requests();
    open_requests_seen_ = gs.editor_manager->open_scene_request().first;
    // The editor starts in edit mode: the scene is edited, not simulated,
    // until Play (spec/21_editor_ux/DESIGN.md section 11).
    gs.editor_manager->enter_edit_mode(gs);
  }
  if (gs.event_manager) {
    auto on_change = [this](context& gs, const event&) { refresh_chrome(gs); };
    scene_changed_sub_ = subscribe_locked(gs, sync_ctx_, "on_editor_scene_changed"_key, on_change);
    select_sub_ = subscribe_locked(gs, sync_ctx_, "on_editor_select_object"_key, on_change);
    // Saves and collapses change only the history (the status line's
    // saved/unsaved marker).
    history_sub_ = subscribe_locked(gs, sync_ctx_, editor_manager::kHistoryChannel, on_change);
    view_sub_ = subscribe_locked(gs, sync_ctx_, editor_manager::kViewChannel, on_change);
  }
  // The window's close button asks here first (genie::server).
  gs.on_close_requested = [this](context& g) {
    dispatch_scope scope{g};
    request_application_close(g);
  };
  refresh_chrome(gs);
}

void editor_shell::sync_performance_collection(context& gs) {
  auto it = gs.ui_objects.find(panel_paths_["performance"]);
  if (performance_ && it != gs.ui_objects.end() && it->second)
    performance_->set_collecting(it->second->get_as<bool>("visible"_key, true));
}

void editor_shell::on_panel_visibility_changed(context& gs) {
  sync_performance_collection(gs);
  // A hidden Log panel does not follow the log; let it catch up.
  if (gs.event_manager)
    gs.event_manager->send(log_window::kLogEventChannel, key_t{0U}, nullptr);
}

void editor_shell::destruct_panels() {
  for (dynamic* panel : {static_cast<dynamic*>(layers_.get()), static_cast<dynamic*>(hierarchy_.get()),
                         static_cast<dynamic*>(inspector_.get()),
                         static_cast<dynamic*>(assets_.get()), static_cast<dynamic*>(navigation_.get()),
                         static_cast<dynamic*>(log_.get()), static_cast<dynamic*>(tiles_.get()),
                         static_cast<dynamic*>(history_.get()), static_cast<dynamic*>(world_.get()),
                         static_cast<dynamic*>(animation_.get()), static_cast<dynamic*>(performance_.get())})
    if (panel && panel->findMethod("__destruct"_key))
      panel->call("__destruct"_key, dynamic{});
}

dynamic editor_shell::on_set(const dynamic& patch) {
  if (auto* v = patch.findField<std::string>("scene"_key); v) {
    register_key_name(hash(v->c_str()), *v);
    retarget_scene(static_cast<context&>(sess()), key_t{*v});
  }
  // The file the scene came from: File > Save writes back to it.
  if (auto* p = patch.findField<std::string>("scene_path"_key); p) {
    scene_path_ = *p;
    // The app opened this file: the history starts from it (spec/29_undo_history).
    auto& gs = static_cast<context&>(sess());
    if (!scene_path_.empty() && gs.editor_manager && gs.editor_manager->undo_depth() == 0 &&
        gs.editor_manager->redo_depth() == 0)
      gs.editor_manager->mark_saved(scene_name_, scene_path_, /*opened=*/true);
  }
  return patch;
}

void editor_shell::retarget_scene(context& gs, key_t scene) {
  // The file follows the scene: File > Save must never write one scene over
  // another's file.
  if (!(scene == scene_name_) && gs.scene_manager) {
    if (auto old = gs.scene_manager->find(scene_name_))
      left_paths_[scene_name_.id] = {old, scene_path_};
    scene_path_.clear();
    auto it = left_paths_.find(scene.id);
    if (it != left_paths_.end() && it->second.first.lock() == gs.scene_manager->find(scene))
      scene_path_ = it->second.second;
  }
  scene_name_ = scene;
  if (gs.editor_manager)
    gs.editor_manager->set_active_scene(scene);
  std::string name = lookup_registered_key_name(scene.id).value_or(std::string{});
  for (int32_t v = 0; v < kMaxSceneViews; ++v)
    if (auto view = element(scene_window(v) + ".view"))
      (*view)["scene"_key] = name;
  dynamic patch;
  patch["scene"_key] = name;
  for (dynamic* panel : {static_cast<dynamic*>(layers_.get()), static_cast<dynamic*>(hierarchy_.get()),
                         static_cast<dynamic*>(navigation_.get())})
    if (panel) {
      (*panel)["scene"_key] = name;
      panel->call("__setter"_key, patch);
    }
  refresh_chrome(gs);
}

// ── Chrome refresh ───────────────────────────────────────────────────────────

void editor_shell::refresh_chrome(context& gs) {
  auto set = [&](const std::string& path, key_t field_key, auto value) {
    if (auto e = element(path))
      (*e)[field_key] = value;
  };
  auto* em = gs.editor_manager.get();
  if (!em)
    return;

  // Follow the editor's active scene when something else (an MCP tool)
  // changed it, and leave a scene that no longer exists (e.g. after undoing
  // its creation) for another loaded one.
  {
    auto exists = [&](key_t k) { return k.id != 0U && gs.scene_manager && gs.scene_manager->find(k) != nullptr; };
    key_t want = scene_name_;
    if (exists(em->active_scene())) {
      want = em->active_scene();
    } else if (!exists(scene_name_) && gs.scene_manager) {
      gs.scene_manager->for_each_scene([&](key_t k, scene&) {
        if (!exists(want) || k.id < want.id)
          want = k;
      });
    }
    if (exists(want) && !(want == scene_name_)) {
      retarget_scene(gs, want);
      return;
    }
  }

  // A scene opened or saved by something else (MCP load_scene/save_scene).
  if (std::string path = em->scene_path(scene_name_); !path.empty())
    scene_path_ = std::move(path);

  // The world shown is one the scene is in (docs/worlds.md).
  if (scene_path_ != world_followed_) {
    world_followed_ = scene_path_;
    if (!scene_path_.empty())
      follow_world(gs, scene_path_);
  }

  // A scene picked in the World panel.
  if (auto [count, path] = em->open_scene_request(); count != open_requests_seen_) {
    open_requests_seen_ = count;
    if (path != scene_path_)
      guard_unsaved(gs, [this, path = path](context& g) { open_scene(g, path); });
  }

  // A panel something else (MCP show_panel) asked to see.
  if (auto [count, name] = em->panel_request(); count != panel_requests_seen_) {
    panel_requests_seen_ = count;
    if (auto shown = panel(name)) {
      (*shown)["visible"_key] = true;
      (*shown)["focus_request"_key] = shown->get_as<int32_t>("focus_request"_key, 0) + 1;
      on_panel_visibility_changed(gs);
    }
  }

  sync_scene_views(gs);

  if (auto [count, request] = em->scene_view_request(); count != view_requests_seen_) {
    view_requests_seen_ = count;
    apply_view_request(gs, request);
  }

  // Frame requests from other panels (e.g. a Hierarchy double-click).
  if (em->frame_requests() != frame_requests_seen_) {
    frame_requests_seen_ = em->frame_requests();
    frame_selection(gs);
  }

  // Undo/redo: labels name the command, like Godot/Unity.
  std::string undo = em->undo_description();
  std::string redo = em->redo_description();
  set("menu.edit.undo", "label"_key, std::string(undo.empty() ? "&Undo" : "&Undo " + undo));
  set("menu.edit.redo", "label"_key, std::string(redo.empty() ? "&Redo" : "&Redo " + redo));
  set("menu.edit.undo", "enabled"_key, em->can_undo());
  set("menu.edit.redo", "enabled"_key, em->can_redo());
  set("toolbar.undo", "enabled"_key, em->can_undo());
  set("toolbar.redo", "enabled"_key, em->can_redo());
  set("toolbar.undo", "tooltip"_key, std::string(undo.empty() ? "Undo (Ctrl+Z)" : "Undo " + undo + " (Ctrl+Z)"));
  set("toolbar.redo", "tooltip"_key, std::string(redo.empty() ? "Redo (Ctrl+Y)" : "Redo " + redo + " (Ctrl+Y)"));

  // Prefab edit mode: Save writes the prefab; Close Prefab returns.
  {
    auto sc = gs.scene_manager ? gs.scene_manager->find(scene_name_) : nullptr;
    const bool prefab_mode = sc && prefab_scene_path(*sc);
    set("menu.file.close_prefab", "enabled"_key, prefab_mode);
    set("menu.file.save", "label"_key, std::string(prefab_mode ? "&Save Prefab" : "&Save Scene"));
    set("menu.file.save", "enabled"_key, !em->in_play_session());
    set("menu.file.save_as", "enabled"_key, !em->in_play_session());
  }

  const bool has_selection = em->current_selection().has_value();
  for (const char* p : {"menu.edit.duplicate", "menu.edit.delete", "menu.edit.rename", "menu.edit.frame"})
    set(p, "enabled"_key, has_selection);

  // Tools.
  transform_tool tool = em->current_tool();
  set("toolbar.pan", "checked"_key, tool == transform_tool::none);
  set("toolbar.move", "checked"_key, tool == transform_tool::move);
  set("toolbar.rotate", "checked"_key, tool == transform_tool::rotate);
  set("toolbar.scale", "checked"_key, tool == transform_tool::scale);
  set("toolbar.bone", "checked"_key, tool == transform_tool::bone);
  set("toolbar.rect_tool", "checked"_key, tool == transform_tool::rect);
  set("menu.edit.pan", "checked"_key, tool == transform_tool::none);
  set("menu.edit.move", "checked"_key, tool == transform_tool::move);
  set("menu.edit.rotate", "checked"_key, tool == transform_tool::rotate);
  set("menu.edit.scale", "checked"_key, tool == transform_tool::scale);
  set("menu.edit.bone", "checked"_key, tool == transform_tool::bone);
  set("menu.edit.rect_tool", "checked"_key, tool == transform_tool::rect);

  const auto pivot = static_cast<size_t>(em->current_pivot_mode());
  for (size_t i = 0; i < std::size(kPivotItems); ++i)
    set("toolbar.pivot.p" + std::to_string(i), "checked"_key, i == pivot);
  set("toolbar.pivot", "label"_key, std::string{kPivotLabels[pivot]});
  set("toolbar.space", "label"_key,
      std::string(em->current_gizmo_space() == gizmo_space::world ? "Global" : "Local"));

  // View toggles and render mode.
  set("toolbar.grid", "checked"_key, em->show_grid());
  set("toolbar.snap", "checked"_key, em->snap_to_grid());
  set("menu.view.snap", "checked"_key, em->snap_to_grid());
  // The menus show the active view, each window's bar its own.
  set("menu.view.view3d", "checked"_key, em->view_perspective());
  set("menu.view.hide_nearer", "checked"_key, em->hide_nearer_slices());
  set("toolbar.post_fx", "checked"_key, em->post_preview());
  set("menu.view.post_fx", "checked"_key, em->post_preview());
  set("menu.view.cull", "checked"_key, em->cull_preview());
  set("menu.view.particles", "checked"_key, em->particle_preview());
  if (inspector_)
    inspector_->refresh_particle_preview(gs);
  set("toolbar.nav", "checked"_key, em->show_nav_overlay());
  set("menu.view.grid", "checked"_key, em->show_grid());
  set("menu.view.nav", "checked"_key, em->show_nav_overlay());
  set("toolbar.physics", "checked"_key, em->show_physics_overlay());
  set("menu.view.physics", "checked"_key, em->show_physics_overlay());
  set("menu.view.tile_grid", "checked"_key, em->show_tile_grid());
  set("menu.view.side_walls", "checked"_key, em->show_side_walls());
  set("menu.view.world", "checked"_key, em->show_world());
  set("menu.view.sketch_mode", "checked"_key, em->sketch_mode());
  set("menu.view.show_sketch", "checked"_key, em->show_sketch());
  set("toolbar.tiles", "checked"_key, em->current_tile_tool() != tile_tool::none && !em->blocks_mode());
  set("toolbar.blocks", "checked"_key, em->current_tile_tool() != tile_tool::none && em->blocks_mode());
  set("toolbar.sketch", "checked"_key, em->sketch_mode());
  for (size_t i = 0; i < debug_view_names().size(); ++i)
    set("menu.view.mode.m" + std::to_string(i), "checked"_key, i == static_cast<size_t>(em->current_debug_view()));
  for (int32_t v = 0; v < kMaxSceneViews; ++v) {
    const std::string bar = scene_window(v) + ".bar.";
    set(bar + "view3d", "label"_key, std::string(em->view_perspective(v) ? "3D" : "2D"));
    set(bar + "pitch", "label"_key, std::string(view_pitch_name(em->scene_view_pitch(v))));
    for (view_pitch p : kViewPitches)
      set(bar + "pitch.p" + std::to_string(static_cast<int>(p)), "checked"_key, p == em->scene_view_pitch(v));
    set(bar + "direction", "label"_key, std::string(view_heading_name(em->view_direction(v))));
    for (int i = 0; i < 4; ++i)
      set(bar + "direction.d" + std::to_string(i), "checked"_key, i == static_cast<int>(em->view_direction(v)));
    for (size_t i = 0; i < gizmo_categories_.size(); ++i)
      set(bar + "gizmos.g" + std::to_string(i), "checked"_key, em->gizmo_category_visible(gizmo_categories_[i]));
    const auto mode = static_cast<size_t>(em->current_debug_view(v));
    for (size_t i = 0; i < debug_view_names().size(); ++i)
      set(bar + "mode.m" + std::to_string(i), "checked"_key, i == mode);
    if (mode < debug_view_names().size()) {
      const std::string& name = debug_view_names()[mode];
      set(bar + "mode", "label"_key, name.substr(0, name.find(" (")));
    }
    if (gs.localization_manager) {
      const std::string current = gs.localization_manager->requested_language();
      const std::string shown = gs.localization_manager->language();
      for (size_t i = 0; i < preview_languages_.size(); ++i)
        set(bar + "language.l" + std::to_string(i), "checked"_key,
            preview_languages_[i] == (current == "qps" ? current : shown));
      set(bar + "language", "label"_key, "Language: " + (current == "qps" ? std::string{"qps"} : shown));
    }
  }

  // The Game panel frames what the player would on the chosen screen.
  {
    const auto [width, height] = gs.project_resolution;
    const std::string project_label = "Project (" + std::to_string(width) + "x" + std::to_string(height) + ")";
    for (size_t i = 0; i < std::size(kGameAspects); ++i)
      set("game.bar.aspect.a" + std::to_string(i), "checked"_key, i == game_aspect_);
    set("game.bar.aspect.a" + std::to_string(kProjectAspect), "label"_key, project_label);
    set("game.bar.aspect", "label"_key,
        game_aspect_ == kProjectAspect ? project_label : std::string{kGameAspects[game_aspect_].label});
    const vec2 size = game_reference_size(game_aspect_, {static_cast<float>(width), static_cast<float>(height)});
    set("game.view", "reference_size"_key, std::vector<float>{size.x, size.y});
  }

  // Build (spec/36 section 6.6): off while building, playing, in a built
  // project and in the browser.
  {
    std::string why;
    const bool can = build_window::can_build(gs, &why);
    for (const char* p : {"menu.file.build", "menu.file.build_run", "menu.file.clean_build", "toolbar.build"})
      set(p, "enabled"_key, can);
    set("toolbar.build", "tooltip"_key,
        std::string(can ? "Build packages (Ctrl+B)" : "Build packages: " + why));
  }

  // Play mode: Play is checked while playing or paused (Unity), Pause
  // while paused; the Scene tab says which.
  const auto play = em->current_play_state(gs);
  set("toolbar.play", "checked"_key, play != editor_manager::play_state::editing);
  set("toolbar.play", "tooltip"_key,
      std::string(play == editor_manager::play_state::editing ? "Play (Ctrl+P)" : "Stop (Ctrl+P)"));
  set("toolbar.pause", "checked"_key, play == editor_manager::play_state::paused);
  set("menu.edit.play", "label"_key,
      std::string(play == editor_manager::play_state::editing ? "&Play" : "Sto&p"));
  set("menu.edit.pause", "checked"_key, play == editor_manager::play_state::paused);
  // A window's ImGui identity is its __path__, so retitling it keeps its dock
  // placement.
  for (int32_t v = 0; v < kMaxSceneViews; ++v)
    set(scene_window(v), "title"_key,
        scene_title(v) + (play == editor_manager::play_state::playing ? "  - Playing"
                                 : play == editor_manager::play_state::paused ? "  - Paused"
                                                                              : ""));

  // Window menu: checked = panel visible.
  for (auto& [short_name, path] : panel_paths_) {
    const auto window = panel(short_name);
    set("menu.window." + short_name, "checked"_key, !window || window->get_as<bool>("visible"_key, true));
  }

  // Status line: scene, selection, last action.
  std::string status = lookup_registered_key_name(scene_name_.id).value_or(std::string{});
  if (!scene_path_.empty())
    status += " (" + scene_path_ + ")";
  // Unsaved changes against the scene's file (its newest save point).
  if (!scene_path_.empty() && !em->is_saved(scene_name_, scene_path_))
    status += " *";
  auto selected = em->selected_objects();
  if (!selected.empty()) {
    status += "  |  " + std::to_string(selected.size()) + " selected";
    if (selected.size() == 1)
      if (object* obj = resolve_object(gs, selected.front()))
        status += ": " + obj->get_as<std::string>("name"_key, std::string{});
  }
  if (!undo.empty())
    status += "  |  " + undo;
  if (em->in_play_session())
    status += "  |  play mode: changes are discarded on Stop, saving is off";
  set("menu.status", "text"_key, status);
}

// ── Events ───────────────────────────────────────────────────────────────────

void editor_shell::on_event(key_t widget_id, key_t event_name, const dynamic& payload) {
  event_manager_ptr em;
  bool dispatch = false;
  {
    auto sess_lock = wish::context_wlock{*sync_ctx_};
    dispatch_scope scope{*sess_lock};
    auto& gs = static_cast<context&>(*sess_lock);
    em = gs.event_manager;
    auto it = actions_.find(widget_id.id);
    if (it == actions_.end())
      return;
    bound_action a = it->second;
    const bool closed_modal = event_name == "closed"_key &&
        (a.act == action::dialog_cancel || a.act == action::prompt_cancel);
    if (closed_modal) {
      // The modal really closed (its X, or after request_close_at()):
      // only now is it safe to drop its objects (form::request_close_at()).
      if (a.act == action::dialog_cancel) {
        close_dialog();
        after_save_ = {};
      } else {
        close_prompt();
        pending_ = {};
      }
      auto next = std::exchange(after_close_, {});
      if (!next)
        return;
      next(gs);
      refresh_chrome(gs);
      dispatch = true;
    } else if (a.act == action::dialog_pick || a.act == action::dialog_path_changed) {
      if (event_name != "changed"_key && event_name != "clicked"_key)
        return;
    } else if (event_name != "clicked"_key && event_name != "pressed"_key) {
      return;
    }
    (void)payload;
    if (!closed_modal) {
      run(gs, a);
      dispatch = true;
    }
  }
  if (dispatch && em)
    em->dispatch({"on_editor_scene_changed"_key, "on_editor_select_object"_key, kSketchChangedChannel});
}

void editor_shell::run(context& gs, const bound_action& a) {
  auto* em = gs.editor_manager.get();
  if (!em)
    return;
  sync_scene_views(gs); // the active one may just have been closed
  if (a.view != kActiveView)
    em->set_active_view(a.view);
  // Not even the Save As dialog opens while playing (see save_scene()).
  if ((a.act == action::save_scene || a.act == action::save_scene_as) && em->in_play_session()) {
    log_warning(kLogEditor, "cannot save during play mode: stop first");
    return;
  }
  switch (a.act) {
  case action::new_scene:
    guard_unsaved(gs, [this](context& g) { new_scene(g); });
    break;
  case action::open_scene:
    guard_unsaved(gs, [this](context& g) { show_dialog(g, /*save=*/false); });
    break;
  case action::save_scene:
    // In prefab edit mode, Save writes the prefab (spec/24_prefabs).
    if (auto sc = gs.scene_manager ? gs.scene_manager->find(scene_name_) : nullptr; sc && prefab_scene_path(*sc)) {
      try {
        save_prefab_scene(gs, scene_name_);
      } catch (const std::exception& e) {
        log_error(kLogEditor, std::string("prefab save failed: ") + e.what());
        if (auto status = element("menu.status"))
          (*status)["text"_key] = std::string("Prefab save failed: ") + e.what();
      }
      break;
    }
    if (scene_path_.empty())
      show_dialog(gs, /*save=*/true);
    else
      save_scene(gs, scene_path_);
    break;
  case action::save_scene_as:
    show_dialog(gs, /*save=*/true);
    break;
  case action::close_prefab:
    guard_unsaved(gs, [this](context& g) { close_prefab_scene(g, scene_name_); });
    break;
  case action::undo:
    em->undo(gs);
    break;
  case action::redo:
    em->redo(gs);
    break;
  case action::duplicate:
    duplicate_selection(gs);
    break;
  case action::remove:
    delete_selection(gs);
    break;
  case action::rename:
    em->request_rename();
    break;
  case action::frame_selected:
    em->request_frame(); // handled in refresh_chrome(), like any panel's request
    break;
  case action::reset_camera:
    if (auto view = active_viewport(gs)) {
      (*view)["camera_position"_key] = std::vector<float>{0.0f, 0.0f};
      (*view)["camera_height"_key] = 0.0f;
      (*view)["camera_zoom"_key] = 1.0f;
    }
    break;
  case action::exit_application:
    request_application_close(gs); // the same question as the window's close
    break;
  case action::build:
  case action::build_run:
  case action::clean_build:
    start_build(gs, a.act == action::clean_build, a.act == action::build_run);
    break;
  case action::play:
    if (em->current_play_state(gs) == editor_manager::play_state::editing)
      em->play(gs);
    else
      em->stop(gs);
    break;
  case action::pause:
    if (em->current_play_state(gs) == editor_manager::play_state::paused)
      em->play(gs); // resume
    else
      em->pause(gs);
    break;
  case action::step:
    em->step(gs);
    break;
  case action::prompt_confirm:
    after_close_ = std::exchange(pending_, {});
    request_close_at(prompt_root_);
    break;
  case action::clear_save_data:
    // Play-mode saves of this project (spec/43_persistence section 8).
    if (gs.save_manager) {
      const int removed = gs.save_manager->clear_all();
      log_info(kLogEditor, "Clear Save Data: removed " + std::to_string(removed) + " save(s) from " +
                               gs.save_manager->directory().string());
    }
    break;
  case action::tool_pan:
    em->set_tool(transform_tool::none);
    break;
  case action::tool_move:
    em->set_tool(transform_tool::move);
    break;
  case action::tool_rotate:
    em->set_tool(transform_tool::rotate);
    break;
  case action::tool_scale:
    em->set_tool(transform_tool::scale);
    break;
  case action::tool_bone:
    em->set_tool(transform_tool::bone);
    break;
  case action::tool_rect:
    em->set_tool(transform_tool::rect);
    break;
  case action::pivot_mode:
    em->set_pivot_mode(static_cast<pivot_mode>(std::stoi(a.arg)));
    break;
  case action::toggle_gizmo_space:
    em->set_gizmo_space(em->current_gizmo_space() == gizmo_space::local ? gizmo_space::world : gizmo_space::local);
    break;
  case action::toggle_nearer_slices:
    em->set_hide_nearer_slices(!em->hide_nearer_slices());
    break;
  case action::toggle_view_perspective:
    em->set_view_perspective(!em->view_perspective());
    break;
  case action::set_view_pitch: {
    const auto pitch = static_cast<view_pitch>(std::stoi(a.arg));
    if (pitch == em->scene_view_pitch())
      break;
    em->set_view_pitch(pitch);
    if (pitch == view_pitch::side) {
      // A side view is painted on the faces turned to the viewer.
      em->set_tile_surface(tile_surface::wall);
      em->notify_view_changed(); // for the Tiles panel
    }
    break;
  }
  case action::view_direction:
    em->set_view_direction(static_cast<view_heading>(std::stoi(a.arg)));
    break;
  case action::toggle_grid:
    em->set_show_grid(!em->show_grid());
    break;
  case action::toggle_snap:
    em->set_snap_to_grid(!em->snap_to_grid());
    break;
  case action::toggle_post_preview:
    em->set_post_preview(!em->post_preview());
    break;
  case action::toggle_cull_preview:
    em->set_cull_preview(!em->cull_preview());
    break;
  case action::toggle_particle_preview:
    em->set_particle_preview(!em->particle_preview());
    break;
  case action::toggle_nav_overlay:
    em->set_show_nav_overlay(!em->show_nav_overlay());
    break;
  case action::toggle_physics_overlay:
    em->set_show_physics_overlay(!em->show_physics_overlay());
    break;
  case action::toggle_tile_tool:
  case action::toggle_block_tool: {
    // The other mode's button switches to it with the tool in hand.
    const bool blocks = a.act == action::toggle_block_tool;
    if (em->current_tile_tool() == tile_tool::none)
      em->set_tile_tool(tile_tool::brush);
    else if (em->blocks_mode() == blocks)
      em->set_tile_tool(tile_tool::none);
    em->set_blocks_mode(blocks);
    if (em->current_tile_tool() != tile_tool::none)
      if (auto it = gs.ui_objects.find(panel_paths_["tiles"]); it != gs.ui_objects.end() && it->second)
        (*it->second)["focus_request"_key] = it->second->get_as<int32_t>("focus_request"_key, 0) + 1;
    break;
  }
  case action::toggle_sketch_mode: {
    const bool on = !em->sketch_mode();
    em->set_sketch_mode(on);
    if (on) {
      // Sketching needs a sketch: make one if the scene has none.
      if (gs.scene_manager && scene_name_.id)
        if (auto sc = gs.scene_manager->find(scene_name_))
          if (sketch_layers(*sc).empty()) {
            auto cmd = std::make_unique<create_sketch_layer_command>(scene_name_, "Sketch", active_sketch_plane(*em, *sc));
            auto* raw = cmd.get();
            if (em->execute(gs, std::move(cmd)))
              (*sc)["active_sketch"_key] = raw->used_name();
          }
      em->sketch().set_tool(sketch_tool_kind::select);
      if (auto it = gs.ui_objects.find(panel_paths_["sketch"]); it != gs.ui_objects.end() && it->second)
        (*it->second)["focus_request"_key] = it->second->get_as<int32_t>("focus_request"_key, 0) + 1;
    } else {
      em->sketch().cancel(gs, *em);
    }
    // Enqueue only: dispatching here would call the panel's handler while this
    // handler holds the session lock (the end of on_event() dispatches).
    if (gs.event_manager)
      gs.event_manager->send(kSketchChangedChannel, key_t{0U}, nullptr);
    break;
  }
  case action::toggle_show_sketch:
    em->set_show_sketch(!em->show_sketch());
    break;
  case action::toggle_side_walls:
    em->set_show_side_walls(!em->show_side_walls());
    break;
  case action::toggle_world:
    em->set_show_world(!em->show_world());
    break;
  case action::toggle_tile_grid:
    em->set_show_tile_grid(!em->show_tile_grid());
    break;
  case action::preview_language:
    if (gs.localization_manager)
      gs.localization_manager->set_language(a.arg);
    break;
  case action::game_aspect:
    game_aspect_ = std::min<size_t>(std::stoul(a.arg), kFreeAspect);
    break;
  case action::toggle_gizmo_category:
    em->set_gizmo_category_visible(a.arg, !em->gizmo_category_visible(a.arg));
    break;
  case action::debug_view:
    em->set_debug_view(static_cast<viewport_debug_view>(std::stoi(a.arg)));
    break;
  case action::toggle_panel: {
    if (auto window = panel(a.arg)) {
      bool visible = window->get_as<bool>("visible"_key, true);
      (*window)["visible"_key] = !visible;
      if (!visible) // bring a re-shown panel to the front
        (*window)["focus_request"_key] = window->get_as<int32_t>("focus_request"_key, 0) + 1;
    }
    on_panel_visibility_changed(gs);
    break;
  }
  case action::reset_layout:
    if (auto root = element(""))
      (*root)["layout_reset_request"_key] = root->get_as<int32_t>("layout_reset_request"_key, 0) + 1;
    // The extra Scene windows are opt-in too.
    for (auto& [short_name, path] : panel_paths_)
      if (auto window = panel(short_name))
        (*window)["visible"_key] = !(short_name.starts_with("scene") && short_name != "scene");
    // The Performance panel stays opt-in: showing it starts collection.
    if (auto it = gs.ui_objects.find(panel_paths_["performance"]); it != gs.ui_objects.end() && it->second)
      (*it->second)["visible"_key] = false;
    on_panel_visibility_changed(gs);
    break;
  case action::create_object:
    create_object(gs, static_cast<size_t>(std::stoull(a.arg)));
    break;
  case action::create_layer:
    add_layer(gs, scene_name_, false);
    break;
  case action::create_sketch_layer:
    add_layer(gs, scene_name_, true);
    break;
  case action::dialog_pick:
    if (auto input = gs.ui_objects.find(dialog_root_ + ".vbox.path"); input != gs.ui_objects.end())
      (*input->second)["value"_key] = a.arg;
    sync_dialog_selection(gs);
    break;
  case action::dialog_path_changed:
    sync_dialog_selection(gs);
    break;
  case action::dialog_confirm: {
    std::string path;
    if (auto input = gs.ui_objects.find(dialog_root_ + ".vbox.path"); input != gs.ui_objects.end())
      path = input->second->get_as<std::string>("value"_key, std::string{});
    bool ok = !path.empty() && (dialog_save_ ? save_scene(gs, path) : open_scene(gs, path));
    if (ok) {
      if (dialog_save_)
        after_close_ = std::exchange(after_save_, {});
      request_close_at(dialog_root_);
    }
    break;
  }
  case action::dialog_cancel:
    after_save_ = {};
    request_close_at(dialog_root_);
    break;
  case action::prompt_save:
  case action::prompt_discard:
    // What was asked for runs once the prompt has really closed.
    if (a.act == action::prompt_discard) {
      after_close_ = std::exchange(pending_, {});
    } else if (auto sc = gs.scene_manager ? gs.scene_manager->find(scene_name_) : nullptr;
               sc && prefab_scene_path(*sc)) {
      try {
        save_prefab_scene(gs, scene_name_);
        after_close_ = std::exchange(pending_, {});
      } catch (const std::exception& e) {
        log_error(kLogEditor, std::string("prefab save failed: ") + e.what());
      }
    } else if (scene_path_.empty()) {
      after_close_ = [this, next = std::exchange(pending_, {})](context& g) {
        after_save_ = next;
        show_dialog(g, /*save=*/true);
      };
    } else if (save_scene(gs, scene_path_)) {
      after_close_ = std::exchange(pending_, {});
    }
    request_close_at(prompt_root_);
    break;
  case action::prompt_cancel:
    pending_ = {};
    request_close_at(prompt_root_);
    break;
  }
  refresh_chrome(gs);
}

// ── Actions ──────────────────────────────────────────────────────────────────

void editor_shell::start_build(context& gs, bool clean, bool run) {
  if (!build_)
    return;
  auto* em = gs.editor_manager.get();
  if (gs.animation_session)
    gs.animation_session->stop(gs);
  const bool unsaved =
      em && scene_name_.id && (scene_path_.empty() || !em->is_saved(scene_name_, scene_path_));
  build_->request_build(gs, build_window::request{clean, run}, unsaved, [this](context& g) {
    return !scene_path_.empty() && save_scene(g, scene_path_);
  });
}

void editor_shell::create_object(context& gs, size_t choice) {
  if (choice < create_choices_.size())
    create_under_selection(gs, scene_name_, create_choices_[choice].tmpl);
}

void editor_shell::frame_selection(context& gs) {
  // The bounds are in the active (= primary selection's) layer's coordinates.
  layer* lyr = nullptr;
  if (auto key = gs.editor_manager->active_layer(gs, scene_name_))
    lyr = resolve_layer(gs, scene_name_, *key);
  frame_objects(gs, gs.editor_manager->selected_objects(), lyr);
}

void editor_shell::frame_objects(context& gs, const std::vector<object_ref>& refs, layer* lyr) {
  auto view = active_viewport(gs);
  if (!view)
    return;
  auto bounds = selection_world_bounds(gs, refs);
  if (!bounds)
    return;
  float vw = float(view->get_as<int32_t>("__view_width"_key, 0));
  float vh = float(view->get_as<int32_t>("__view_height"_key, 0));
  // Layer coordinates draw at zoom * parallax_scale: fit that, and centre
  // the camera on them (all layers coincide at the camera centre). A
  // screen-space layer cannot be centred by the camera; only its zoom fits
  // (spec/25_camera_parallax/DESIGN.md section 4).
  const float s = lyr ? lyr->parallax_scale() : 1.0f;
  const float current = view->get_as<float>("camera_zoom"_key, 1.0f);
  // A quarter-turned view sees the world's width along its height.
  const view_heading heading = gs.editor_manager->view_direction();
  if (heading == view_heading::east || heading == view_heading::west)
    std::swap(vw, vh);
  if (gs.editor_manager->scene_view_pitch() == view_pitch::isometric) {
    // The box is drawn as a diamond: frame the rectangle around that.
    view_2d shown;
    shown.camera = (bounds->min + bounds->max) * 0.5f;
    shown.pitch = view_pitch::isometric;
    shown.heading = heading_for(heading, shown.pitch);
    const rect turned = shown.turn_rect(*bounds);
    const vec2 half{(turned.max.x - turned.min.x) * 0.5f, (turned.max.y - turned.min.y) * 0.5f * shown.ground_squash()};
    *bounds = rect{shown.camera - half, shown.camera + half};
    if (heading == view_heading::east || heading == view_heading::west)
      std::swap(vw, vh); // already turned
  }
  auto [center, layer_zoom] = frame_camera(*bounds, vw, vh, current * s);
  const float zoom = std::clamp(layer_zoom / s, 0.05f, 20.0f);
  if (!lyr || !lyr->screen_space())
    (*view)["camera_position"_key] = std::vector<float>{center.x, center.y};
  (*view)["camera_zoom"_key] = zoom;
}

void editor_shell::apply_view_request(context& gs, const view_request& request) {
  if (request.direction && gs.editor_manager)
    gs.editor_manager->set_view_direction(*request.direction);
  if (!request.frame.empty()) {
    layer* lyr = nullptr;
    if (auto loc = locate_object(gs, request.frame.front()))
      lyr = resolve_layer(gs, request.frame.front().scene_name, loc->layer_key);
    frame_objects(gs, request.frame, lyr);
    return;
  }
  auto view = active_viewport(gs);
  if (!view)
    return;
  if (request.center)
    (*view)["camera_position"_key] = std::vector<float>{request.center->x, request.center->y};
  if (request.zoom)
    (*view)["camera_zoom"_key] = *request.zoom;
}

namespace {

/// @brief @p name, numbered while @p taken says so of its key and text.
template <typename Taken>
key_t free_scene_name(const std::string& name, Taken taken) {
  std::string out = name;
  for (int n = 2; taken(key_t{out}, out); ++n)
    out = name + "_" + std::to_string(n);
  register_key_name(hash(out.c_str()), out);
  return key_t{out};
}

/// @brief Make the loaded scene @p name the active one in place of @p old,
///        which is unloaded. If that is refused, @p name is unloaded instead.
void replace_scene(scene_manager& scenes, key_t old, key_t name) {
  if (name == old)
    return;
  try {
    scenes.set_active(name);
  } catch (...) {
    scenes.unload(name);
    throw;
  }
  if (old.id)
    scenes.unload(old);
  scenes.apply_switch(); // no frame without an active scene
}

} // namespace

void editor_shell::new_scene(context& gs) {
  if (!gs.scene_manager || !scene_name_.id)
    return;
  // Save As suggests the file of this name: it must not be another scene's.
  const key_t old = scene_name_;
  const key_t name = free_scene_name("untitled", [&](key_t key, const std::string& text) {
    std::error_code ec;
    return (!(key == old) && gs.scene_manager->find(key)) ||
        std::filesystem::exists(gs.resource_dir / ("scenes/" + text + ".scene"), ec);
  });
  auto sc = gs.scene_manager->create(name);
  auto lyr = dynamic::create_instance("genie"_key, "Layer"_key);
  register_key_name(hash("Layer"), "Layer");
  sc->add_layer(key_t{"Layer"}, lyr);
  gs.scene_manager->add(name, sc);
  try {
    replace_scene(*gs.scene_manager, old, name);
  } catch (const std::exception& e) {
    log_error(kLogScene, std::string("new scene failed: ") + e.what());
    return;
  }
  gs.editor_manager->clear_selection();
  gs.editor_manager->clear_history();
  if (!(name == old))
    retarget_scene(gs, name);
  scene_path_.clear();
}

bool editor_shell::save_scene(context& gs, const std::string& path) {
  // Play mode runs on a throwaway copy, which may even be another scene loaded
  // under this name: it must never reach a file (spec/21_editor_ux section 11).
  if (gs.editor_manager && gs.editor_manager->in_play_session()) {
    log_warning(kLogScene, "cannot save during play mode: stop first");
    return false;
  }
  try {
    std::error_code ec;
    std::filesystem::create_directories((gs.resource_dir / path).parent_path(), ec);
    if (gs.animation_session)
      gs.animation_session->suspend(gs); // save the real values
    gs.scene_manager->save(scene_name_, path);
    // A project's scenes are source assets: keep assets/ in step.
    if (gs.asset_manager)
      gs.asset_manager->write_back_copy(path);
    scene_path_ = path;
    if (gs.editor_manager)
      gs.editor_manager->mark_saved(scene_name_, path);
    // Its picture in the World panel and around the scenes next to it.
    thumbnails_of(gs).request_preview(path);
    log_info(kLogScene, "saved scene " + path);
    return true;
  } catch (const std::exception& e) {
    log_error(kLogScene, "save failed: " + path + ": " + e.what());
    if (auto status = element("menu.status"))
      (*status)["text"_key] = std::string("Save failed: ") + e.what();
    return false;
  }
}

bool editor_shell::open_scene(context& gs, const std::string& path) {
  try {
    auto& scenes = *gs.scene_manager;
    const key_t old = scene_name_;
    const std::string stem = std::filesystem::path{path}.stem().string();
    const key_t name = stem.empty()
        ? old
        : free_scene_name(stem, [&](key_t key, const std::string&) { return !(key == old) && scenes.find(key); });
    scenes.load(path, name);
    replace_scene(scenes, old, name);
    gs.editor_manager->clear_selection();
    gs.editor_manager->clear_history();
    gs.editor_manager->mark_saved(name, path, /*opened=*/true);
    if (!(name == old))
      retarget_scene(gs, name);
    scene_path_ = path;
    log_info(kLogScene, "opened scene " + path);
    return true;
  } catch (const std::exception& e) {
    log_error(kLogScene, "open failed: " + path + ": " + e.what());
    if (auto status = element("menu.status"))
      (*status)["text"_key] = std::string("Open failed: ") + e.what();
    return false;
  }
}

// ── Open/Save dialog ─────────────────────────────────────────────────────────

void editor_shell::show_dialog(context& gs, bool save) {
  close_dialog();
  dialog_save_ = save;
  dialog_root_ = internal_root_key_ + "_dialog";

  std::string scene_name = lookup_registered_key_name(scene_name_.id).value_or("scene");
  std::string initial = scene_path_.empty() ? "scenes/" + scene_name + ".scene" : scene_path_;
  auto files = list_scene_files(gs.resource_dir);
  dialog_files_ = files;

  children_builder list;
  for (size_t i = 0; i < files.size(); ++i)
    list.add(
        "f" + std::to_string(i),
        "\"type\":\"Selectable\",\"label\":" + q(files[i]) + ",\"selected\":false");
  if (files.empty())
    list.add("none", "\"type\":\"Label\",\"text\":\"No .scene files in the project yet.\"");

  children_builder buttons;
  buttons.add("ok", "\"type\":\"Button\",\"label\":" + q(save ? "&Save" : "&Open") + ",\"width\":90,\"shortcut\":\"Enter\"")
      .add("cancel", "\"type\":\"Button\",\"label\":\"&Cancel\",\"width\":90,\"shortcut\":\"Esc\"");
  children_builder preview;
  preview.add("thumbnail", "\"type\":\"Image\",\"src\":\"\",\"width\":128,\"height\":128")
      .add("description", "\"type\":\"Label\",\"text\":\"\",\"wrap\":true");
  children_builder body;
  body.add("files", "\"type\":\"VerticalLayout\",\"width\":440,\"height\":200,\"scroll\":true," + list.str())
      .add("preview", "\"type\":\"VerticalLayout\",\"width\":240,\"height\":200,\"scroll\":true," + preview.str());
  children_builder vbox;
  vbox.add("hint", "\"type\":\"Label\",\"text\":\"Scene file (relative to the project folder):\"")
      .add("path", "\"type\":\"InputText\",\"label\":\"##path\",\"value\":" + q(initial) + ",\"width\":-1")
      .add("body", "\"type\":\"HorizontalLayout\",\"height\":200,\"spacing\":8.0," + body.str())
      .add("buttons", "\"type\":\"HorizontalLayout\",\"spacing\":8.0," + buttons.str());
  children_builder root;
  root.add("vbox", "\"type\":\"VerticalLayout\"," + vbox.str());
  std::string json = "{\"type\":\"Window\",\"title\":" + q(save ? "Save Scene As" : "Open Scene") +
      ",\"modal\":true,\"closable\":true,\"width\":720,\"height\":340," + root.str() + "}";

  auto tree = wish::import_json(json);
  auto ids = stamp_ids(ctx(), tree);
  for (auto& [path, id] : ids)
    dialog_ids_.push_back(std::to_string(id));
  auto bind_dialog = [&](const std::string& path, action act, std::string arg = {}) {
    if (auto it = ids.find(path); it != ids.end())
      actions_[it->second] = bound_action{act, std::move(arg)};
  };
  bind_dialog("", action::dialog_cancel); // the Window's own close ("closed")
  bind_dialog("vbox.buttons.ok", action::dialog_confirm);
  bind_dialog("vbox.buttons.cancel", action::dialog_cancel);
  bind_dialog("vbox.path", action::dialog_path_changed);
  for (size_t i = 0; i < files.size(); ++i)
    bind_dialog("vbox.body.files.f" + std::to_string(i), action::dialog_pick, files[i]);

  auto root_elem = tree[""];
  sess().ui_objects.merge(std::move(tree), dialog_root_);
  (*root_elem)["__path__"_key] = dialog_root_;
  auto& s = sess();
  s.top_level_objects[key_t{dialog_root_}] = root_elem;
  s.top_level_handlers[key_t{dialog_root_}] = this;
  sync_dialog_selection(gs);
}

void editor_shell::sync_dialog_selection(context& gs) {
  auto find = [&](const std::string& path) -> wish::ui_element_ptr {
    auto it = gs.ui_objects.find(dialog_root_ + path);
    return it == gs.ui_objects.end() ? wish::ui_element_ptr{} : it->second;
  };
  auto input = find(".vbox.path");
  if (!input)
    return;
  const std::string path = input->get_as<std::string>("value"_key, std::string{});
  bool listed = false;
  for (size_t i = 0; i < dialog_files_.size(); ++i) {
    const bool match = dialog_files_[i] == path;
    listed = listed || match;
    if (auto item = find(".vbox.body.files.f" + std::to_string(i)))
      (*item)["selected"_key] = match;
  }

  // Only a listed file is previewed: the typed path is not otherwise checked.
  std::string thumbnail;
  std::string description;
  if (listed) {
    std::error_code ec;
    if (std::filesystem::exists(gs.resource_dir / (path + ".thumbnail.png"), ec))
      thumbnail = path + ".thumbnail.png";
    if (gs.asset_manager && !gs.asset_manager->source_dir().empty()) {
      if (auto file = metadata::resolve_info_path(gs.asset_manager->sources(), path)) {
        try {
          description = metadata::read_asset_info(*file).description;
        } catch (const metadata::info_error&) {
          // A malformed sidecar only loses the description.
        }
      }
    }
  }
  if (auto image = find(".vbox.body.preview.thumbnail"))
    (*image)["src"_key] = thumbnail;
  if (auto label = find(".vbox.body.preview.description"))
    (*label)["text"_key] = description;
}

void editor_shell::close_dialog() {
  if (dialog_root_.empty())
    return;
  for (auto& id : dialog_ids_) {
    actions_.erase(std::stoull(id));
    ctx().objects.erase(static_cast<hash_t>(std::stoull(id)));
  }
  dialog_ids_.clear();
  remove_objects_at(dialog_root_);
  dialog_root_.clear();
}

// ── Unsaved changes ──────────────────────────────────────────────────────────

bool editor_shell::has_unsaved_changes(context& gs) const {
  auto* em = gs.editor_manager.get();
  if (!em || !gs.scene_manager || !scene_name_.id)
    return false;
  auto sc = gs.scene_manager->find(scene_name_);
  if (!sc)
    return false;
  std::string path = scene_path_;
  if (auto prefab = prefab_scene_path(*sc))
    path = *prefab;
  else if (path.empty())
    return em->undo_depth() > 0; // never saved: only edits are worth keeping
  return em->undo_depth() + em->redo_depth() > 0 && !em->is_saved(scene_name_, path);
}

void editor_shell::guard_unsaved(context& gs, std::function<void(context&)> next) {
  if (!prompt_root_.empty())
    return; // already asking
  if (gs.editor_manager && gs.editor_manager->current_play_state(gs) != editor_manager::play_state::editing)
    gs.editor_manager->stop(gs); // judge (and save) the edited scene, not the played one
  if (!has_unsaved_changes(gs)) {
    next(gs);
    return;
  }
  pending_ = std::move(next);
  show_prompt();
}

void editor_shell::show_prompt() {
  prompt_root_ = internal_root_key_ + "_unsaved";
  children_builder buttons;
  buttons.add("save", "\"type\":\"Button\",\"label\":\"&Save\",\"width\":110,\"shortcut\":\"Enter\"")
      .add("discard", "\"type\":\"Button\",\"label\":\"&Don't Save\",\"width\":110")
      .add("cancel", "\"type\":\"Button\",\"label\":\"&Cancel\",\"width\":110,\"shortcut\":\"Esc\"");
  children_builder vbox;
  vbox.add("text", "\"type\":\"Label\",\"wrap\":true,\"text\":\"The scene has unsaved changes. Save them?\"")
      .add("buttons", "\"type\":\"HorizontalLayout\",\"spacing\":8.0," + buttons.str());
  children_builder root;
  root.add("vbox", "\"type\":\"VerticalLayout\",\"spacing\":8.0," + vbox.str());
  const std::string json = "{\"type\":\"Window\",\"title\":\"Unsaved Changes\",\"modal\":true,\"closable\":true,"
                           "\"width\":400,\"height\":120," + root.str() + "}";

  open_prompt(json,
      {{"", action::prompt_cancel}, {"vbox.buttons.save", action::prompt_save},
          {"vbox.buttons.discard", action::prompt_discard}, {"vbox.buttons.cancel", action::prompt_cancel}});
}

void editor_shell::open_prompt(const std::string& json, const std::vector<std::pair<std::string, action>>& bindings) {
  auto tree = wish::import_json(json);
  auto ids = stamp_ids(ctx(), tree);
  for (auto& [path, id] : ids)
    prompt_ids_.push_back(id);
  for (const auto& [path, act] : bindings)
    actions_[ids[path]] = bound_action{act, {}};

  auto root_elem = tree[""];
  sess().ui_objects.merge(std::move(tree), prompt_root_);
  (*root_elem)["__path__"_key] = prompt_root_;
  auto& s = sess();
  s.top_level_objects[key_t{prompt_root_}] = root_elem;
  s.top_level_handlers[key_t{prompt_root_}] = this;
}

void editor_shell::close_prompt() {
  if (prompt_root_.empty())
    return;
  for (auto id : prompt_ids_) {
    actions_.erase(id);
    ctx().objects.erase(static_cast<hash_t>(id));
  }
  prompt_ids_.clear();
  remove_objects_at(prompt_root_);
  prompt_root_.clear();
}

void editor_shell::request_application_close(context& gs) {
  guard_unsaved(gs, [](context& g) {
    if (g.on_quit_requested)
      g.on_quit_requested();
  });
  refresh_chrome(gs);
}

// ── Registration ─────────────────────────────────────────────────────────────

void register_editor_shell() {
  auto proto = dynamic_ptr{"EditorShell"_rkey, {}};
  proto->addField(
      "scene"_rkey,
      field{
          std::string{},
          attr<DisplayName>("Scene"),
          attr<Description>("Name of the loaded scene the workspace edits (Scene view, Hierarchy, "
                            "Navigation)."),
          attr<Category>("Content")});
  proto->addField(
      "scene_path"_rkey,
      field{
          std::string{},
          attr<DisplayName>("Scene Path"),
          attr<Description>("Resource-relative file the scene was loaded from; File > Save writes back "
                            "to it (empty: Save asks for a path)."),
          attr<Category>("Content")});
  proto->addMethod(
      "__setter"_rkey,
      method{[](dynamic& s, const dynamic& p) -> dynamic { return static_cast<editor_shell&>(s).on_set(p); }});
  // Runs before bison clear()s the session's object table on disconnect:
  // forwards to each panel's own "__destruct" hook while that table is
  // still intact (the panels are not in it themselves -- the shell owns
  // them), e.g. so InspectorWindow can erase its nested object_inspectors'
  // entries safely (see inspector_window's registration).
  proto->addMethod(
      "__destruct"_rkey, method{[](dynamic& self, const dynamic&) -> dynamic {
        static_cast<editor_shell&>(self).destruct_panels();
        return dynamic{};
      }});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("EditorShell"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("The editor's docked workspace: menu bar, toolbar, Scene view and the "
                        "Hierarchy/Inspector/Assets/Navigation panels in a default dock layout. "
                        "See spec/21_editor_ux/DESIGN.md."));
  dynamic::addClass(
      "genie"_key, std::move(proto), key_t{0U}, dynamic::make_factory<editor_shell>("genie"_key, "EditorShell"_key));
}

} // namespace bdg::genie
