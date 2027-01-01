// MIT License © 2026 Binary Dice Games
/// @file inspector_window.cpp
/// @brief Implementation of the InspectorWindow form.
#include "src/imgui/ui_scale.hpp"
#include "src/assets/animation_asset.hpp"
#include "src/baked/baked_input_map.hpp"
#include "src/editor/inspector_window.hpp"
#include "src/editor/shape_commands.hpp"
#include "src/editor/editor_ui_util.hpp"
#include "src/events/event_manager.hpp"
#include "src/game_ui/ui_components.hpp"
#include "src/scene/object_ref.hpp"
#include "src/scene/field_codec.hpp"
#include "src/editor/package_commands.hpp"
#include "src/assets/post_effect_asset.hpp"
#include "src/editor/asset_settings_commands.hpp"
#include "src/editor/sprite_meta.hpp"
#include "src/packaging/vfs.hpp"
#include "src/scene/camera_component.hpp"
#include "src/editor/asset_window.hpp"
#include "src/editor/file_preview.hpp"
#include "src/editor/string_sources.hpp"
#include "src/imgui/asset_preview.hpp"
#include "src/editor/info_commands.hpp"
#include "src/metadata/asset_info.hpp"
#include "src/metadata/info_paths.hpp"
#include "src/metadata/tags.hpp"
#include "src/editor/layer_commands.hpp"
#include "src/editor/prefab_commands.hpp"
#include "src/editor/prefab_mode.hpp"
#include "src/logging/genie_log.hpp"
#include "src/scene/prefab_links.hpp"
#include "src/scene/script_component.hpp"
#include "src/scripting/script_manager.hpp"
#include "src/server/genie_context.hpp"
#include "src/server/package_manager.hpp"
#include "src/server/scene_manager.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/assets/asset_ref.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/baked/baked_file.hpp"
#include "src/editor/atlas_coverage.hpp"
#include "src/editor/editor_command.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/particle/particle_emitter_component.hpp"
#include "src/particle/particle_manager.hpp"
#include "src/scene/animated_sprite_component.hpp"
#include "src/scene/tilemap_component.hpp"
#include "src/scene/vision_map_component.hpp"
#include "src/vision/vision_memory.hpp"
#include "src/assets/tileset_asset.hpp"
#include "src/scene/component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/sprite_component.hpp"
#include "src/scene/object.hpp"
#include "src/server/genie_context.hpp"
#include "src/toolchains/asset_meta.hpp"
#include "src/toolchains/import_pipeline.hpp"
#include "src/toolchains/importer.hpp"
#include "src/editor/asset_files.hpp"

#include "src/bison/bison_common.hpp"
#include "src/rmi/shared/ids.hpp"

#include <unordered_map>
#include <fstream>
#include <iterator>
#include <functional>
#include <tuple>
#include <charconv>
#include <ui/ui_importer.hpp>

#include <algorithm>
#include <set>
#include <sstream>
#include <stdexcept>
#include <unordered_set>
#include <utility>

// Declared here rather than through <ui/forms/file_browser_utils.hpp>, whose
// helpers clash (by argument-dependent lookup) with this file's own.
namespace bdg::wish {
bool open_in_host_shell(const std::string& target);
} // namespace bdg::wish

namespace bdg::genie {

using namespace bdg::bison;
namespace wish = bdg::wish;

namespace {

/// @brief Give @p target's key-enum fields their prototype's attributes back.
///        Values read from a scene or prefab file are plain fields, and the
///        object inspector ignores a combo change on one.
void restore_key_enums(key_t klass, dynamic& target) {
  auto proto = find_class_prototype("genie"_key, klass);
  if (!proto)
    return;
  proto->forEach([&](key_t field_key, const field& declared) {
    if (!declared.is<key_t>() || !declared.findAttribute<Enum>())
      return;
    field& live = target[field_key];
    if (!live.is<key_t>() || live.findAttribute<Enum>())
      return;
    field restored = declared;
    restored.as<key_t>() = live.as<key_t>();
    live = std::move(restored);
  });
}

/// "PostEffectAsset" -> "Post Effect Asset" (a drag class as display text).
std::string class_label(const std::string& klass) {
  std::string out;
  for (char c : klass) {
    if (!out.empty() && c >= 'A' && c <= 'Z')
      out += ' ';
    out += c;
  }
  return out;
}

template <typename Element>
key_t wish_id_of(const Element& element) {
  return element->template as<key_t>("__wish_id"_key);
}

/// @brief `wish::object_inspector::set_target()` takes a `dynamic_ptr`, but
///        every object this file reflects over is only ever alive for the
///        duration of the current refresh cycle -- every `object_inspector`
///        instance is torn down and rebuilt on the very next
///        `refresh_from_selection()` (see `inspector_window`'s own doc
///        comment's "Widget rebuild" section), so a real *owning*
///        `dynamic_ptr` isn't needed. Alias the live reference instead,
///        matching how this file's field-building code always just took a
///        plain `dynamic&` before `object_inspector` existed.
dynamic_ptr alias_ptr(dynamic* raw) {
  return dynamic_ptr{std::shared_ptr<dynamic>(raw, [](dynamic*) {})};
}

/// @brief Renders a shader parameter's `std::vector<float>` value as a
///        comma-separated string for editing in a plain `InputText` widget
///        -- a mesh's `shader_params` are per-instance, not declared on
///        `SpriteComponent`'s prototype, so `object_inspector` can never
///        discover them via reflection.
std::string floats_to_text(const std::vector<float>& values) {
  std::string out;
  for (size_t i = 0; i < values.size(); ++i) {
    if (i)
      out += ", ";
    out += std::to_string(values[i]);
  }
  return out;
}

/// @brief Inverse of `floats_to_text()`: parses up to @p count comma-
///        separated floats from @p text, left-padding missing/unparsable
///        trailing components with `0.0f` rather than rejecting the whole
///        edit.
std::vector<float> text_to_floats(const std::string& text, size_t count) {
  std::vector<float> out(count, 0.0f);
  size_t pos = 0;
  for (size_t i = 0; i < count && pos <= text.size(); ++i) {
    size_t comma = text.find(',', pos);
    std::string token = text.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
    try {
      out[i] = std::stof(token);
    } catch (const std::exception&) {
      // Leave this component at its 0.0f default.
    }
    if (comma == std::string::npos)
      break;
    pos = comma + 1;
  }
  return out;
}

// Unpositioned, so it docks: EditorShell's DockLayout places it
// (spec/21_editor_ux/DESIGN.md section 3); standalone it floats where ImGui
// puts it.
constexpr const char* kInspectorLayout = R"({
  "type": "Window",
  "title": "Inspector",
  "width": 340, "height": 300,
  "children": {
    "vbox": {
      "type": "VerticalLayout",
      "children": {
        "title": {
          "type": "HorizontalLayout",
          "spacing": 4.0,
          "order": 0,
          "visible": false,
          "children": {
            "icon": { "type": "Image", "width": 18, "height": 18, "tint": "#DCDFE4", "order": 0 },
            "visible": { "type": "Button", "label": "", "tooltip": "Visible", "order": 1 },
            "lock": { "type": "Button", "label": "", "order": 2 },
            "name": { "type": "InputText", "label": "##name", "width": -1, "flags": 64, "order": 3 },
            "collapse": { "type": "Button", "label": "", "order": 4 },
            "menu": {
              "type": "MenuButton", "label": "", "tooltip": "Object", "order": 5,
              "children": {
                "duplicate": { "type": "MenuItem", "label": "Duplicate", "order": 0 },
                "delete": { "type": "MenuItem", "label": "Delete", "order": 1 },
                "copy_id": { "type": "MenuItem", "label": "Copy ID", "order": 2 }
              }
            }
          }
        },
        "header": { "type": "Label", "text": "No object selected.", "text_color": "#8A909A", "order": 1 },
        "sections": { "type": "VerticalLayout", "order": 2 },
        "add": { "type": "MenuButton", "label": "Add Component", "order": 3, "visible": false }
      }
    }
  }
})";

/// Consecutive keystrokes in an asset's info become a single history entry.
constexpr uint64_t kAssetInfoMergeId = 0x1a5bec7003ULL;

// Sizes in the Preview section, in unscaled pixels.
constexpr float kThumbnailPreviewSize = 192.0f;
constexpr float kTextPreviewHeight = 320.0f;
constexpr float kTextPreviewFontSize = 14.0f;

} // namespace

// ── inspector_window ─────────────────────────────────────────────────────────

inspector_window::inspector_window(dynamic&& base) : form(std::move(base)) {}

void inspector_window::release_nested_inspectors(context& gs) {
  for (auto& sec : sections_) {
    if (sec.inspector) {
      sec.inspector->release(gs);
      sec.inspector.reset();
    }
  }
  if (asset_settings_ && asset_settings_->inspector) {
    asset_settings_->inspector->release(gs);
    asset_settings_->inspector.reset();
  }
  if (sprite_ && sprite_->inspector) {
    sprite_->inspector->release(gs);
    sprite_->inspector.reset();
  }
  if (info_inspector_) {
    info_inspector_->release(gs);
    info_inspector_.reset();
  }
}

inspector_window::~inspector_window() {
  if (!sync_ctx_)
    return;
  auto do_unsubscribe = [&](const context& gs) {
    if (gs.event_manager) {
      gs.event_manager->unsubscribe(scene_changed_sub_);
      gs.event_manager->unsubscribe(select_sub_);
      gs.event_manager->unsubscribe(thumbnails_sub_);
    }
  };
  auto release_inspectors = [&](context& gs) { release_nested_inspectors(gs); };
  // Same dispatch/non-dispatch branching as ~hierarchy_window() -- a
  // destructor is not always "outside dispatch" (bison::rmi::server's
  // disconnect-cleanup path destroys session objects while the session's
  // wlock is already held and detail::current_context is already set).
  if (wish::detail::current_context) {
    auto& gs = static_cast<context&>(*wish::detail::current_context);
    release_inspectors(gs);
    do_unsubscribe(gs);
  } else {
    auto sess = wish::context_wlock{*sync_ctx_};
    auto& gs = static_cast<context&>(*sess);
    release_inspectors(gs);
    do_unsubscribe(gs);
  }
}

// ── on_init ───────────────────────────────────────────────────────────────────

void inspector_window::on_init() {
  internal_root_key_ = next_available_key("__form_inspector_window_");
  auto tree = wish::import_json(kInspectorLayout);

  auto& c = ctx();
  for (auto& [key, elem] : tree) {
    key_t id = rmi::shared::generate_id();
    c.put_object(id, elem);
    elem["__wish_id"_key] = id;
    scale_ui_sizes(*elem);
  }

  window_id_ = (*tree[""])["__wish_id"_key].as<key_t>();
  tree.with("vbox.header", [&](const auto& e) { header_ptr_ = e; });
  tree.with("vbox.sections", [&](const auto& e) { sections_ptr_ = e; });
  tree.with("vbox.title", [&](const auto& e) { title_ptr_ = e; });
  tree.with("vbox.title.icon", [&](const auto& e) { title_icon_ptr_ = e; });
  tree.with("vbox.title.name", [&](const auto& e) {
    name_ptr_ = e;
    name_id_ = wish_id_of(e);
  });
  tree.with("vbox.title.visible", [&](const auto& e) {
    visible_ptr_ = e;
    visible_id_ = wish_id_of(e);
  });
  tree.with("vbox.title.lock", [&](const auto& e) {
    lock_ptr_ = e;
    lock_id_ = wish_id_of(e);
  });
  tree.with("vbox.title.collapse", [&](const auto& e) {
    collapse_ptr_ = e;
    collapse_id_ = wish_id_of(e);
  });
  tree.with("vbox.title.menu", [&](const auto& e) { (*e)["icon"_key] = wish_icon("more"); });
  tree.with("vbox.title.menu.duplicate", [&](const auto& e) {
    duplicate_id_ = wish_id_of(e);
    (*e)["icon"_key] = wish_icon("copy");
  });
  tree.with("vbox.title.menu.delete", [&](const auto& e) {
    delete_id_ = wish_id_of(e);
    (*e)["icon"_key] = wish_icon("delete");
  });
  tree.with("vbox.title.menu.copy_id", [&](const auto& e) { copy_id_ptr_ = e; });
  tree.with("vbox.add", [&](const auto& e) {
    add_ptr_ = e;
    (*e)["icon"_key] = wish_icon("add");
  });

  sess().ui_objects.merge(std::move(tree), internal_root_key_);

  auto& gs = static_cast<context&>(sess());
  if (gs.event_manager) {
    scene_changed_sub_ = subscribe_locked(gs, sync_ctx_, "on_editor_scene_changed"_key,
        [this](context& gs, const event&) {
      // An edit made in this window's own widgets already shows its result.
      if (std::exchange(suppress_refresh_, false))
        return;
      refresh_from_selection(gs);
    });
    select_sub_ = subscribe_locked(gs, sync_ctx_, "on_editor_select_object"_key,
        [this](context& gs, const event&) { refresh_from_selection(gs); });
    thumbnails_sub_ = subscribe_locked(gs, sync_ctx_, "on_asset_thumbnails_ready"_key,
        [this](context& gs, const event&) {
      std::error_code ec;
      if (!awaited_thumbnail_.empty() && std::filesystem::exists(gs.resource_dir / awaited_thumbnail_, ec))
        refresh_from_selection(gs);
    });
  }

  if (gs.editor_manager)
    rename_requests_seen_ = gs.editor_manager->rename_requests();
  refresh_from_selection(gs);
}

// ── Selection -> component sections ──────────────────────────────────────────

wish::ui_element_ptr inspector_window::stamp_widget(context& gs, key_t klass, const std::string& path) {
  // ui_element_ptr::create() (not the `dynamic&&` ctor) so the node is the
  // actual registered C++ type (e.g. ui_horizontal_layout for
  // "HorizontalLayout", ui_combo for "Combo") -- wish's per-class render_*
  // functions static_cast the node to that subclass and read typed members
  // off it, which is out-of-bounds on a type-sliced plain ui_element.
  wish::ui_element_ptr elem = wish::ui_element_ptr::create("wish"_key, klass);
  auto& c = ctx();
  key_t id = rmi::shared::generate_id();
  c.put_object(id, elem);
  elem["__wish_id"_key] = id;
  scale_ui_sizes(*elem);
  dynamic_widget_ids_.push_back(id);
  gs.ui_objects[path] = elem;
  dynamic_widget_paths_.push_back(path);
  return elem;
}

std::shared_ptr<wish::object_inspector> inspector_window::stamp_object_inspector(
    context& gs, const std::string& path) {
  auto oi = dynamic::instantiate<wish::object_inspector>("wish"_key, "ObjectInspector"_key);
  oi->init(ctx(), sync_ctx_);
  // Godot/Unity-style property grid: stretching, resizable name/value
  // columns, descriptions as name tooltips instead of a panel per section.
  (*oi)["label_ratio"_key] = 0.4f;
  (*oi)["show_description_panel"_key] = false;
  (*oi)["read_only"_key] = read_only_;
  auto& c = ctx();
  key_t id = rmi::shared::generate_id();
  c.put_object(id, dynamic_ptr{oi});
  (*oi)["__wish_id"_key] = id;
  dynamic_widget_ids_.push_back(id);
  gs.ui_objects[path] = wish::ui_element_ptr{std::static_pointer_cast<wish::ui_element>(oi)};
  dynamic_widget_paths_.push_back(path);
  return oi;
}

void inspector_window::build_animation_combo_row(context& gs, const std::string& base_path, int32_t& field_idx,
    key_t component_class, animated_sprite_component& comp, dynamic_ptr& section_children, int32_t& idx) {
  auto proto = find_class_prototype("genie"_key, component_class);
  const field* proto_field = proto ? proto->findField("animation"_key) : nullptr;

  std::string display_name = "Animation";
  if (proto_field) {
    if (const auto* dn = proto_field->findAttribute<DisplayName>())
      display_name = dn->name();
  }

  std::vector<std::string> names;
  if (gs.asset_manager) {
    if (atlas_asset* atlas = comp.resolved_atlas(*gs.asset_manager))
      names = atlas->animation_names(comp.base_name());
  }
  std::string current = comp["animation"_key].as<std::string>();
  std::string items;
  int32_t selected_index = 0;
  // Newline-*separated* (no trailing '\n'): wish's Combo turns a trailing
  // newline into an empty last option, which ImGui rejects (empty ID).
  for (size_t i = 0; i < names.size(); ++i) {
    if (i != 0)
      items += '\n';
    items += names[i];
    if (names[i] == current)
      selected_index = static_cast<int32_t>(i);
  }

  std::string field_path = base_path + ".field" + std::to_string(field_idx++);
  auto widget = build_combo_row(gs, field_path, display_name, items, selected_index, section_children, idx);
  animation_combo_widgets_[wish_id_of(widget)] = field_binding{component_class, "animation"_key};
}

void inspector_window::build_tilemap_rows(context& gs, const std::string& base_path, int32_t& field_idx,
    key_t component_class, tilemap_component& map, dynamic_ptr& section_children, int32_t& idx) {
  std::string items = "(default)";
  int32_t selected = 0;
  int32_t index = 1;
  // Direction sets first, then the pages, like the Animation dropdown.
  std::vector<std::string> names = map.page_sets();
  const std::vector<std::string> pages = map.page_names();
  names.insert(names.end(), pages.begin(), pages.end());
  for (const std::string& name : names) {
    items += "\n" + name;
    if (name == map.page())
      selected = index;
    ++index;
  }
  if (!map.has_page(map.page()) && !map.directional()) {
    items += "\n" + map.page();
    selected = index;
  }
  auto widget = build_combo_row(
      gs, base_path + ".field" + std::to_string(field_idx++), "Page", items, selected, section_children, idx);
  animation_combo_widgets_[wish_id_of(widget)] = field_binding{component_class, "page"_key};

  auto button = stamp_widget(gs, "Button"_key, base_path + ".center_pivot");
  (*button)["label"_key] = std::string{"Center Flip Pivot"};
  (*button)["tooltip"_key] = std::string{"Mirror around the centre of the painted tiles of all pages"};
  center_pivot_button_id_ = wish_id_of(button);
  center_pivot_class_ = component_class;
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{button};
}

void inspector_window::on_center_pivot_clicked(context& gs) {
  auto selection = inspected_selection(gs);
  object* obj = selection ? resolve_object(gs, *selection) : nullptr;
  auto* map = obj ? dynamic_cast<tilemap_component*>(obj->find_component(center_pivot_class_)) : nullptr;
  if (!map)
    return;
  tileset_asset* ts = gs.asset_manager ? map->resolved_tileset(*gs.asset_manager) : map->cached_tileset();
  const vec2 old = map->flip_pivot();
  map->center_flip_pivot(ts);
  const vec2 centre = map->flip_pivot();
  // Put the old value back so the command captures it for undo.
  (*map)["flip_pivot"_key] = std::vector<float>{old.x, old.y};
  dynamic value;
  value["flip_pivot"_key] = std::vector<float>{centre.x, centre.y};
  gs.editor_manager->execute(gs,
      std::make_unique<set_field_command>(*selection, "flip_pivot"_key, std::move(value), center_pivot_class_));
}

void inspector_window::build_clip_combo_row(context& gs, const std::string& base_path, int32_t& field_idx,
    key_t component_class, component& comp, dynamic_ptr& section_children, int32_t& idx) {
  const std::string path = comp.get_as<std::string>("asset"_key, std::string{});
  const std::string current = comp.get_as<std::string>("animation"_key, std::string{});
  // "(none)" first; the current name stays listed even if the asset lacks it
  // or has not finished loading.
  std::vector<std::string> names{std::string{}};
  if (gs.asset_manager && !path.empty()) {
    asset_ptr loaded;
    try {
      loaded = gs.asset_manager->load(path, "AnimationAsset"_key);
    } catch (const std::runtime_error&) {
      // A path outside the sandbox: nothing to list.
    }
    if (auto* animations = dynamic_cast<animation_asset*>(loaded.get()))
      for (const anim_clip& clip : animations->data()->clips)
        names.push_back(clip.name);
  }
  if (std::find(names.begin(), names.end(), current) == names.end())
    names.push_back(current);
  std::string items;
  int32_t selected_index = 0;
  for (size_t i = 0; i < names.size(); ++i) {
    items += (i ? "\n" : "") + (names[i].empty() ? std::string{"(none)"} : names[i]);
    if (names[i] == current)
      selected_index = static_cast<int32_t>(i);
  }

  auto widget = build_combo_row(gs, base_path + ".field" + std::to_string(field_idx++), "Animation", items,
      selected_index, section_children, idx);
  animation_combo_widgets_[wish_id_of(widget)] = field_binding{component_class, "animation"_key};
}

wish::ui_element_ptr inspector_window::build_combo_row(context& gs, const std::string& field_path,
    const std::string& caption, const std::string& items, int32_t selected, dynamic_ptr& section_children,
    int32_t& idx) {
  if (property_rows_) {
    auto label = stamp_widget(gs, "Label"_key, field_path + ".caption");
    (*label)["text"_key] = caption;
    auto combo = stamp_widget(gs, "Combo"_key, field_path);
    (*combo)["label"_key] = std::string{};
    (*combo)["items"_key] = items;
    (*combo)["value"_key] = selected;
    (*combo)["width"_key] = -1.0f;
    append_property_row(gs, field_path, label, combo);
    return combo;
  }
  // Same two columns and proportions as object_inspector's property rows.
  auto table = stamp_widget(gs, "Table"_key, field_path + ".row");
  (*table)["columns"_key] = int32_t{2};
  (*table)["headers"_key] = false;
  (*table)["flags"_key] = int32_t{64 | 1 | (3 << 13)}; // RowBg | Resizable | SizingStretchProp
  auto col_caption = stamp_widget(gs, "TableColumn"_key, field_path + ".row.col_caption");
  (*col_caption)["label"_key] = std::string{"Field"};
  (*col_caption)["flags"_key] = int32_t{8};
  (*col_caption)["init_width"_key] = 0.4f;
  auto col_value = stamp_widget(gs, "TableColumn"_key, field_path + ".row.col_value");
  (*col_value)["label"_key] = std::string{"Value"};
  (*col_value)["flags"_key] = int32_t{8};
  (*col_value)["init_width"_key] = 0.6f;

  auto label = stamp_widget(gs, "Label"_key, field_path + ".caption");
  (*label)["text"_key] = caption;
  auto combo = stamp_widget(gs, "Combo"_key, field_path);
  (*combo)["label"_key] = std::string{};
  (*combo)["items"_key] = items;
  (*combo)["value"_key] = selected;
  (*combo)["width"_key] = -1.0f;

  auto row = stamp_widget(gs, "TableRow"_key, field_path + ".row.r0");
  auto row_children = dynamic_ptr{key_t{0U}, {}};
  (*row_children)[size_t{0}] = dynamic_ptr{label};
  (*row_children)[size_t{1}] = dynamic_ptr{combo};
  (*row)["children"_key] = row_children;
  auto table_children = dynamic_ptr{key_t{0U}, {}};
  (*table_children)[size_t{0}] = dynamic_ptr{col_caption};
  (*table_children)[size_t{1}] = dynamic_ptr{col_value};
  (*table_children)[size_t{2}] = dynamic_ptr{row};
  (*table)["children"_key] = table_children;
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{table};
  return combo;
}

void inspector_window::build_particle_curve_row(context& gs, const std::string& base_path, int32_t& field_idx,
    key_t field_key, key_t component_class, particle_emitter_component& comp, dynamic_ptr& section_children,
    int32_t& idx) {
  auto proto = find_class_prototype("genie"_key, component_class);
  const field* proto_field = proto ? proto->findField(field_key) : nullptr;
  const ParticleCurve* pc = proto_field ? proto_field->findAttribute<ParticleCurve>() : nullptr;
  if (!pc)
    return;

  std::string display_name;
  if (proto_field) {
    if (const auto* dn = proto_field->findAttribute<DisplayName>())
      display_name = dn->name();
  }
  if (display_name.empty())
    display_name = "#" + std::to_string(field_key.id);

  std::string field_path = base_path + ".field" + std::to_string(field_idx++);
  auto widget = stamp_widget(gs, "CurveEditor"_key, field_path);
  (*widget)["keyframes"_key] = comp[field_key].get_as<std::vector<float>>();
  (*widget)["value_components"_key] = pc->value_components();
  (*widget)["stride"_key] = 1 + pc->value_components();
  (*widget)["interpolation"_key] = pc->mode() == curve_interpolation::step ? "Step"_key : "Linear"_key;
  (*widget)["over_life"_key] = comp.curves_over_life();
  (*widget)["domain_max"_key] = comp.curves_over_life() ? 1.0f : pc->domain_max();
  (*widget)["value_min"_key] = pc->value_min();
  (*widget)["value_max"_key] = pc->value_max();
  (*widget)["target_component_class"_key] = component_class;
  (*widget)["target_field"_key] = field_key;
  if (auto shown = inspected_selection(gs))
    (*widget)["target_object"_key] = shown->object_id;
  (*widget)["label"_key] = display_name;
  // Commits directly via set_field_command in render_curve_editor()
  // (genie_ui_renderer.cpp), not through on_event() -- mirrors the
  // transform gizmo's identical direct-commit choice.
  if (property_rows_) {
    auto caption = stamp_widget(gs, "Label"_key, field_path + ".caption");
    (*caption)["text"_key] = display_name;
    if (const auto* description = proto_field->findAttribute<Description>())
      (*caption)["tooltip"_key] = std::string{description->text()};
    (*widget)["width"_key] = -1.0f;
    (*widget)["height"_key] = 90.0f;
    append_property_row(gs, field_path, caption, widget);
    return;
  }
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{widget};
}

void inspector_window::build_particle_preview_row(
    context& gs, const std::string& base_path, dynamic_ptr& section_children, int32_t& idx) {
  const std::string path = base_path + ".preview";
  auto restart = stamp_widget(gs, "Button"_key, path + ".restart");
  (*restart)["label"_key] = std::string{"Restart"};
  (*restart)["tooltip"_key] = std::string{
      "Play the effect from its beginning. It runs while its object is selected; View > Preview Particles turns "
      "that off. Collision needs play mode."};
  auto pause = stamp_widget(gs, "Button"_key, path + ".pause");
  auto count = stamp_widget(gs, "Label"_key, path + ".count");
  auto row = stamp_widget(gs, "HorizontalLayout"_key, path);
  dynamic_ptr children;
  (*children)[size_t{0}] = dynamic_ptr{restart};
  (*children)[size_t{1}] = dynamic_ptr{pause};
  (*children)[size_t{2}] = dynamic_ptr{count};
  (*row)["children"_key] = children;
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{row};
  particle_preview_ = {restart, pause, count};
  refresh_particle_preview(gs);
}

void inspector_window::refresh_particle_preview(context& gs) {
  const particle_preview_row& row = particle_preview_;
  if (!row.count || !gs.editor_manager)
    return;
  const auto show = [](const wish::ui_element_ptr& widget, key_t name, auto value) {
    if (widget->get_as<decltype(value)>(name, decltype(value){}) != value)
      (*widget)[name] = std::move(value);
  };
  const bool on = gs.editor_manager->particle_preview() && !gs.editor_manager->in_play_session();
  show(row.restart, "enabled"_key, on);
  show(row.pause, "enabled"_key, on);
  show(row.pause, "label"_key, std::string{gs.editor_manager->particle_preview_paused() ? "Resume" : "Pause"});
  const auto shown = inspected_selection(gs);
  const size_t live = shown && gs.particle_manager ? gs.particle_manager->debug_live_particle_count(shown->object_id) : 0;
  show(row.count, "text"_key, std::to_string(live) + (live == 1 ? " particle" : " particles"));
}

wish::ui_element_ptr inspector_window::build_asset_slot(context& gs, const std::string& field_path,
    const std::string& caption, const std::string& current, const std::string& kind, dynamic_ptr& section_children,
    int32_t& idx, const std::string& open_class, const std::vector<wish::ui_element_ptr>& actions) {
  // A caption and a full-width target (Unity's object field): it shows the
  // assigned asset, or a drop hint, and is never drawn as a button. It is a
  // row of the shared property table, or else its own two-column table.
  const bool has_open = !open_class.empty() && !current.empty();

  auto caption_label = stamp_widget(gs, "Label"_key, field_path + ".caption");
  (*caption_label)["text"_key] = caption;

  // A plain Selectable (its own label, no children) so nothing overlaps; the
  // text is the assigned asset or a drop hint.
  auto slot = stamp_widget(gs, "Selectable"_key, field_path);
  (*slot)["label"_key] = current.empty() ? "None - drop " + kind + " here" : current;
  (*slot)["selected"_key] = false;
  // As tall as the rows that have buttons and input boxes, set or not.
  (*slot)["height"_key] = ui_frame_height();
  (*slot)["drag_type"_key] = std::string{};
  (*slot)["drop_type"_key] = std::string{"GenieAsset"};
  (*slot)["tooltip"_key] = "Drag a " + kind + " from the Assets panel and drop it here to assign it.";

  std::vector<wish::ui_element_ptr> buttons;
  if (has_open) {
    auto open_btn = stamp_widget(gs, "Button"_key, field_path + ".open");
    (*open_btn)["label"_key] = std::string{};
    (*open_btn)["icon"_key] = wish_icon("edit");
    (*open_btn)["tooltip"_key] = "Open " + current + " in the Inspector";
    asset_open_buttons_[wish_id_of(open_btn)] = {open_class, current};
    buttons.push_back(open_btn);
  }
  buttons.insert(buttons.end(), actions.begin(), actions.end());

  if (property_rows_) {
    wish::ui_element_ptr value = slot;
    if (!buttons.empty()) {
      // The slot stretches over what the buttons after it leave. The stretch
      // goes on a wrapper: a Selectable would take a negative "width" as its
      // own size.
      value = stamp_widget(gs, "HorizontalLayout"_key, field_path + ".row.value");
      (*value)["spacing"_key] = 2.0f;
      auto stretch = stamp_widget(gs, "VerticalLayout"_key, field_path + ".row.stretch");
      (*stretch)["width"_key] = -1.0f;
      auto stretch_children = dynamic_ptr{key_t{0U}, {}};
      (*stretch_children)[size_t{0}] = dynamic_ptr{slot};
      (*stretch)["children"_key] = stretch_children;
      auto value_children = dynamic_ptr{key_t{0U}, {}};
      size_t n = 0;
      (*value_children)[n++] = dynamic_ptr{stretch};
      for (const auto& button : buttons)
        (*value_children)[n++] = dynamic_ptr{button};
      (*value)["children"_key] = value_children;
    }
    append_property_row(gs, field_path, caption_label, value);
    return slot;
  }

  auto table = stamp_widget(gs, "Table"_key, field_path + ".row");
  const int32_t button_count = static_cast<int32_t>(buttons.size());
  (*table)["columns"_key] = int32_t{2 + button_count};
  (*table)["headers"_key] = false;
  (*table)["flags"_key] = int32_t{64 | 1 | (3 << 13)}; // RowBg | Resizable | SizingStretchProp
  auto col_caption = stamp_widget(gs, "TableColumn"_key, field_path + ".row.col_caption");
  (*col_caption)["label"_key] = std::string{"Field"};
  (*col_caption)["flags"_key] = int32_t{8};
  (*col_caption)["init_width"_key] = 0.4f;
  auto col_value = stamp_widget(gs, "TableColumn"_key, field_path + ".row.col_value");
  (*col_value)["label"_key] = std::string{"Value"};
  (*col_value)["flags"_key] = int32_t{8};
  (*col_value)["init_width"_key] = has_open && actions.empty() ? 0.5f : 0.6f;

  auto row = stamp_widget(gs, "TableRow"_key, field_path + ".row.r0");
  auto row_children = dynamic_ptr{key_t{0U}, {}};
  (*row_children)[size_t{0}] = dynamic_ptr{caption_label};
  (*row_children)[size_t{1}] = dynamic_ptr{slot};
  size_t cell = 2;
  for (const auto& button : buttons)
    (*row_children)[cell++] = dynamic_ptr{button};
  (*row)["children"_key] = row_children;

  auto table_children = dynamic_ptr{key_t{0U}, {}};
  size_t tc = 0;
  (*table_children)[tc++] = dynamic_ptr{col_caption};
  (*table_children)[tc++] = dynamic_ptr{col_value};
  // One narrow column per button: a fixed width when there are several, so
  // they stay icon-sized however wide the panel is.
  for (int32_t b = 0; b < button_count; ++b) {
    auto col = stamp_widget(gs, "TableColumn"_key, field_path + ".row.col_button" + std::to_string(b));
    (*col)["label"_key] = std::string{"Button"};
    (*col)["flags"_key] = int32_t{actions.empty() ? 8 : 16}; // WidthStretch : WidthFixed
    (*col)["init_width"_key] = actions.empty() ? 0.1f : ui_px(24.0f);
    (*table_children)[tc++] = dynamic_ptr{col};
  }
  (*table_children)[tc++] = dynamic_ptr{row};
  (*table)["children"_key] = table_children;
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{table};
  return slot;
}

// ── Shared property table ───────────────────────────────────────────────────

void inspector_window::share_property_table(wish::object_inspector& oi, key_t owner_class) {
  property_rows_.reset();
  const auto* children = oi.findField<dynamic_ptr>("children"_key);
  if (!children || !*children)
    return;
  auto table = (**children)[size_t{0}].get_as<dynamic_ptr>();
  if (!table)
    return;
  // wish keys a widget's ImGui state by "__path__": a stable one keeps the
  // column separator where the user dragged it across rebuilds.
  (*table)["__path__"_key] = "genie.inspector." + std::to_string(owner_class.id);
  property_rows_ = table->get_as<dynamic_ptr>("children"_key, dynamic_ptr{});
}

void inspector_window::append_property_row(context& gs, const std::string& row_path,
    const wish::ui_element_ptr& caption, const wish::ui_element_ptr& value) {
  auto row = stamp_widget(gs, "TableRow"_key, row_path + ".row.r0");
  auto cells = dynamic_ptr{key_t{0U}, {}};
  (*cells)[size_t{0}] = dynamic_ptr{caption};
  (*cells)[size_t{1}] = dynamic_ptr{value};
  (*row)["children"_key] = cells;
  (*property_rows_)[property_rows_->size()] = dynamic_ptr{row};
}

namespace {

/// Calls @p fn on @p node and its descendants with a key naming each one's
/// position: sections by their header label, the rest by child index.
void walk_widgets(dynamic& node, const std::string& key,
    const std::function<void(const std::string&, wish::ui_element&)>& fn) {
  auto* children = node.findField<dynamic_ptr>("children"_key);
  if (!children || !*children)
    return;
  int index = 0;
  (*children)->forEach([&](key_t, const field& f) {
    if (!f.is<dynamic_ptr>())
      return;
    auto* element = dynamic_cast<wish::ui_element*>(f.as<dynamic_ptr>().get());
    if (!element)
      return;
    std::string name = std::to_string(index++);
    if (key.empty())
      name = element->get_as<std::string>("label"_key, name);
    const std::string child_key = key + "/" + name;
    fn(child_key, *element);
    walk_widgets(*element, child_key, fn);
  });
}

} // namespace

std::unordered_map<std::string, std::pair<float, float>> inspector_window::drawn_sizes() const {
  std::unordered_map<std::string, std::pair<float, float>> sizes;
  if (sections_ptr_)
    walk_widgets(*sections_ptr_, {}, [&](const std::string& key, wish::ui_element& element) {
      const auto size = element.last_rendered_size();
      sizes.emplace(key, std::pair<float, float>{size.x, size.y});
    });
  return sizes;
}

void inspector_window::restore_drawn_sizes(const std::unordered_map<std::string, std::pair<float, float>>& sizes) {
  if (!sections_ptr_)
    return;
  walk_widgets(*sections_ptr_, {}, [&](const std::string& key, wish::ui_element& element) {
    if (auto it = sizes.find(key); it != sizes.end())
      element.set_last_rendered_size({it->second.first, it->second.second});
  });
}

wish::ui_element_ptr inspector_window::build_object_section(context& gs, object& obj) {
  // The object's own fields beyond the header's name/id (both Hidden on
  // Object): only a registered subclass has any, shown as a section named
  // after its class.
  key_t obj_class = obj.as<key_t>(dynamic::CLASS);
  std::string base_path = internal_root_key_ + ".vbox.sections.object";
  auto header = stamp_widget(gs, "CollapsingHeader"_key, base_path);
  (*header)["label"_key] = class_display_name("genie"_key, obj_class);
  (*header)["icon"_key] = class_icon("genie"_key, obj_class, genie_icon("object"));
  (*header)["open"_key] = !collapsed_sections_.count(obj_class);
  section_headers_[wish_id_of(header)] = obj_class;

  auto section_children = dynamic_ptr{key_t{0U}, {}};
  auto oi = stamp_object_inspector(gs, base_path + ".fields");
  oi->set_field_decorator(field_decorator_for(obj, key_t{0U}));
  oi->set_target(gs, alias_ptr(&obj));
  sections_.push_back(inspector_section{std::nullopt, oi});
  (*section_children)[size_t{0}] = dynamic_ptr{oi};
  (*header)["children"_key] = section_children;
  return header;
}

wish::ui_element_ptr inspector_window::build_component_section(
    context& gs, key_t component_class, component& comp) {
  auto proto = find_class_prototype("genie"_key, component_class);

  std::string header_label;
  if (proto) {
    if (const auto* dn = (*proto)[dynamic::CLASS].findAttribute<DisplayName>())
      header_label = dn->name();
  }
  if (header_label.empty()) {
    auto name = lookup_registered_key_name(component_class.id);
    header_label = name ? *name : ("#" + std::to_string(component_class.id));
  }

  std::string base_path = internal_root_key_ + ".vbox.sections.c" + std::to_string(component_class.id);

  // A CollapsingHeader per component (Godot/Unity), with its menu on a
  // right click or the header's "more" button. Its open state is
  // server-authoritative (wish forces it every frame), remembered per class
  // in collapsed_sections_ across the rebuild every commit triggers.
  auto header = stamp_widget(gs, "CollapsingHeader"_key, base_path);
  (*header)["label"_key] = header_label;
  (*header)["icon"_key] = class_icon("genie"_key, component_class);
  (*header)["open"_key] = !collapsed_sections_.count(component_class);
  (*header)["menu_button"_key] = true;
  section_headers_[wish_id_of(header)] = component_class;

  auto section_children = dynamic_ptr{key_t{0U}, {}};
  int32_t idx = 0;

  auto menu = stamp_widget(gs, "ContextMenu"_key, base_path + ".menu");
  auto menu_items = dynamic_ptr{key_t{0U}, {}};
  auto remove_item = stamp_widget(gs, "MenuItem"_key, base_path + ".menu.remove");
  (*remove_item)["label"_key] = std::string{"Remove Component"};
  (*remove_item)["icon"_key] = wish_icon("delete");
  remove_buttons_[wish_id_of(remove_item)] = component_class;
  (*menu_items)[size_t{0}] = dynamic_ptr{remove_item};
  (*menu)["children"_key] = menu_items;
  (*menu)["order"_key] = int32_t{-1};
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{menu};

  auto oi = stamp_object_inspector(gs, base_path + ".fields");
  // The object being inspected (the selection): a component's own
  // component_owner back-pointer is not trusted here, since a cloned
  // component keeps its original's until something relinks it.
  object* owner_obj = nullptr;
  if (auto sel = inspected_selection(gs))
    owner_obj = resolve_object(gs, *sel);
  if (owner_obj && owner_obj->find_component(component_class) == &comp) {
    oi->set_field_decorator(field_decorator_for(*owner_obj, component_class));
    // A component this prefab instance added: say so on its header, with
    // Revert (remove it) / Apply (add it to the prefab).
    if (auto loc = locate_prefab_node(*owner_obj))
      if (find_prefab_instance(*loc->outermost)
              ->has_record(override_kind::added_component, override_record{loc->path, component_class, {}})) {
        (*header)["label"_key] = header_label + "  (added to instance)";
        int32_t mi = 1;
        for (auto [action, label] : {std::pair<const char*, const char*>{"revert", "Revert Added Component"},
                 std::pair<const char*, const char*>{"apply", "Apply Added Component to Prefab"}}) {
          auto item = stamp_widget(gs, "MenuItem"_key, base_path + ".menu.prefab_" + action);
          (*item)["label"_key] = std::string{label};
          (*item)["order"_key] = mi;
          prefab_component_items_[wish_id_of(item)] = {component_class, action};
          (*menu_items)[static_cast<size_t>(mi++)] = dynamic_ptr{item};
        }
        menu->refresh_children_order();
      }
  }
  restore_key_enums(component_class, comp);
  oi->set_target(gs, alias_ptr(&comp));
  sections_.push_back(inspector_section{component_class, oi});
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{oi};

  if (auto* scripts = dynamic_cast<script_component*>(&comp)) {
    int32_t menu_idx = 1;
    build_script_slots(gs, base_path, *scripts, section_children, idx, menu_items, menu_idx);
    menu->refresh_children_order();
  }
  if (auto* cam = dynamic_cast<camera_component*>(&comp)) {
    int32_t menu_idx = 1;
    build_post_effect_slots(gs, base_path, *cam, section_children, idx, menu_items, menu_idx);
    menu->refresh_children_order();
  }

  if (auto* shaped = dynamic_cast<shaped_component*>(&comp)) {
    share_property_table(*oi, component_class);
    build_shape_rows(gs, base_path, component_class, *shaped, menu_items);
    menu->refresh_children_order();
  }

  // Hand-built rows for fields object_inspector can't produce generically
  // (see each builder's own doc comment for why). The list slots above keep
  // their own tables, each followed by its item's parameters.
  share_property_table(*oi, component_class);
  int32_t field_idx = 0;
  if (auto* map = dynamic_cast<tilemap_component*>(&comp)) { // or a tile sprite
    build_tilemap_rows(gs, base_path, field_idx, component_class, *map, section_children, idx);
  } else if (component_class.id == "AnimatedSpriteComponent"_key.id) {
    if (auto* anim_comp = dynamic_cast<animated_sprite_component*>(&comp))
      build_animation_combo_row(gs, base_path, field_idx, component_class, *anim_comp, section_children, idx);
  } else if (component_class.id == "AnimationComponent"_key.id) {
    build_clip_combo_row(gs, base_path, field_idx, component_class, comp, section_children, idx);
  } else if (component_class.id == "UiRectComponent"_key.id) {
    build_anchor_preset_row(gs, base_path, field_idx, comp, section_children, idx);
  } else if (component_class.id == "ParticleEmitterComponent"_key.id) {
    if (auto* particle_comp = dynamic_cast<particle_emitter_component*>(&comp)) {
      build_particle_preview_row(gs, base_path, section_children, idx);
      for (const key_t curve : {"frame_curve"_key, "tint_curve"_key, "size_curve"_key})
        build_particle_curve_row(
            gs, base_path, field_idx, curve, component_class, *particle_comp, section_children, idx);
    }
  }

  build_reference_slots(gs, base_path, component_class, comp, section_children, idx);

  if (component_class.id == "VisionMapComponent"_key.id) {
    // The cells are session state, not scene data: no undo entry.
    auto reset = stamp_widget(gs, "Button"_key, base_path + ".reset_exploration");
    (*reset)["label"_key] = std::string{"Reset exploration"};
    (*reset)["tooltip"_key] = std::string{"Forget every cell this map has seen in this session."};
    reset_exploration_buttons_.insert(wish_id_of(reset));
    (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{reset};
  }

  if (auto* mesh = dynamic_cast<sprite_component*>(&comp))
    build_mesh_shader_rows(gs, base_path, *mesh, section_children, idx);
  property_rows_.reset();

  (*header)["children"_key] = section_children;
  return header;
}

void inspector_window::build_shape_rows(context& gs, const std::string& base_path, key_t component_class,
    const shaped_component& comp, dynamic_ptr& menu_items) {
  const ShapeFields* fields = shape_fields_of(component_class);
  const dynamic_ptr proto = find_class_prototype("genie"_key, component_class);
  if (!fields || !proto || !property_rows_)
    return;
  const shape_params& params = comp.shape().params();

  // The rows are in the order of the fields; they are told by their names.
  std::set<std::string> unused;
  const auto values = shape_field_values(params);
  for (const key_t name : {"offset"_key, "width"_key, "height"_key, "radius"_key, "points"_key, "closed"_key}) {
    const field* f = proto->findField(name);
    const auto* label = f ? f->findAttribute<DisplayName>() : nullptr;
    const bool used = params.kind != shape_kind::none && name.id != "points"_key.id &&
        std::any_of(values.begin(), values.end(), [&](const auto& v) { return v.first.id == name.id; });
    // A component may read them for an extra value: "Sprite" falls back to a box.
    const bool fallback = params.kind == shape_kind::none && name.id != "points"_key.id && name.id != "closed"_key.id;
    if (label && !used && !fallback)
      unused.insert(label->name());
  }
  property_rows_->forEachChild<wish::ui_element>([&](key_t, wish::ui_element& row) {
    const auto* cells = row.findField<dynamic_ptr>("children"_key);
    if (!cells || !*cells || (*cells)->size() == 0) // a column
      return;
    const field& first = (**cells)[size_t{0}];
    const auto caption = first.is<dynamic_ptr>() ? first.as<dynamic_ptr>() : dynamic_ptr{nullptr};
    if (caption && unused.count(caption->get_as<std::string>("text"_key, std::string{})))
      row["visible"_key] = false;
  });

  if (params.kind == shape_kind::line || params.kind == shape_kind::polygon || params.kind == shape_kind::spline) {
    auto caption = stamp_widget(gs, "Label"_key, base_path + ".shape_points.caption");
    (*caption)["text"_key] = "Points: " + std::to_string(params.points.size());
    (*caption)["tooltip"_key] = std::string{
        "Drag them in the Scene view. The small handle in the middle of a section adds one, Alt+click removes one."};
    auto reset = stamp_widget(gs, "Button"_key, base_path + ".shape_points.reset");
    (*reset)["label"_key] = std::string{"Reset"};
    (*reset)["tooltip"_key] = std::string{"Go back to the few points this shape starts with"};
    (*reset)["enabled"_key] = !read_only_;
    shape_buttons_[wish_id_of(reset)] = {component_class, shape_action::reset_points};
    append_property_row(gs, base_path + ".shape_points", caption, reset);
  }

  const auto add_item = [&](const char* label, const char* icon, shape_action action, bool enabled) {
    auto item = stamp_widget(gs, "MenuItem"_key, base_path + ".menu.shape" + std::to_string(static_cast<int>(action)));
    const auto index = static_cast<int32_t>(menu_items->size());
    (*item)["label"_key] = std::string{label};
    if (icon)
      (*item)["icon"_key] = wish_icon(icon);
    (*item)["enabled"_key] = enabled;
    (*item)["order"_key] = index;
    shape_buttons_[wish_id_of(item)] = {component_class, action};
    (*menu_items)[static_cast<size_t>(index)] = dynamic_ptr{item};
  };
  add_item("Copy Shape", "copy", shape_action::copy, params.kind != shape_kind::none);
  // What was copied may change while the menu is built: checked on the click.
  add_item("Paste Shape", nullptr, shape_action::paste, !read_only_);
}

void inspector_window::on_shape_button(context& gs, key_t widget_id) {
  const auto it = shape_buttons_.find(widget_id);
  const auto selection = inspected_selection(gs);
  object* obj = selection && it != shape_buttons_.end() ? resolve_object(gs, *selection) : nullptr;
  if (!obj || !gs.editor_manager)
    return;
  const auto [klass, action] = it->second;
  auto* comp = dynamic_cast<shaped_component*>(obj->find_component(klass));
  const ShapeFields* fields = shape_fields_of(klass);
  if (!comp || !fields)
    return;
  const shape_params from = comp->shape().params();
  gs.editor_manager->set_active_shape(klass);
  if (action == shape_action::copy) {
    gs.editor_manager->set_copied_shape(from);
    return;
  }
  if (action == shape_action::reset_points) {
    shape_params box{.kind = shape_kind::box, .width = 64.0f, .height = 64.0f};
    edit_shape(gs, *selection, klass, from, converted_shape(box, from.kind), "Reset shape points");
    return;
  }
  const auto copied = gs.editor_manager->copied_shape();
  if (!copied)
    return;
  const shape_kind kind = fitting_kind(*fields, copied->kind);
  if (kind == shape_kind::none) {
    log_warning(kLogEditor, "a " + shape_kind_name(copied->kind) + " cannot be pasted on a " +
                                class_display_name("genie"_key, klass));
    return;
  }
  edit_shape(gs, *selection, klass, from, converted_shape(*copied, kind), "Paste shape");
}

void inspector_window::build_reference_slots(context& gs, const std::string& base_path, key_t component_class,
    component& comp, dynamic_ptr& section_children, int32_t& idx) {
  // Walk the class prototype: an instance only gains a field once set.
  auto class_proto = find_class_prototype("genie"_key, component_class);
  if (!class_proto)
    return;
  struct reference {
    std::string category;
    int32_t order;
    std::string caption;
    key_t key;
    const AssetRef* asset;
    const ObjectRef* object;
  };
  std::vector<reference> refs;
  class_proto->forEach([&](key_t field_key, const field& f) {
    const auto* asset = f.findAttribute<AssetRef>();
    const auto* ref = f.findAttribute<ObjectRef>();
    if ((!asset || !f.is<std::string>()) && (!ref || !f.is<key_t>()))
      return;
    reference r{{}, 0, "#" + std::to_string(field_key.id), field_key, asset, ref};
    if (const auto* c = f.findAttribute<Category>())
      r.category = c->name();
    if (const auto* o = f.findAttribute<Order>())
      r.order = o->priority();
    if (const auto* dn = f.findAttribute<DisplayName>())
      r.caption = dn->name();
    refs.push_back(std::move(r));
  });
  std::sort(refs.begin(), refs.end(), [](const reference& a, const reference& b) {
    return std::tie(a.category, a.order, a.caption) < std::tie(b.category, b.order, b.caption);
  });

  int32_t slot_idx = 0;
  for (const reference& r : refs) {
    const std::string path = base_path + ".ref" + std::to_string(slot_idx++);
    std::string current;
    if (r.asset) {
      current = comp.get_as<std::string>(r.key, std::string{});
    } else if (const key_t id = comp.get_as<key_t>(r.key, key_t{0U}); id.id != 0U) {
      // Shown by the referenced object's name; the field keeps its id.
      auto selection = inspected_selection(gs);
      object* target = selection ? resolve_object(gs, object_ref{selection->scene_name, id}) : nullptr;
      current = target ? target->get_as<std::string>("name"_key, std::string{}) : std::string{"Missing object"};
    }
    // A field with a setter has no "empty" assignment to offer.
    std::vector<wish::ui_element_ptr> actions;
    if (!current.empty() && (!r.asset || r.asset->setter().empty())) {
      auto clear = stamp_widget(gs, "Button"_key, path + ".clear");
      (*clear)["label"_key] = std::string{};
      (*clear)["icon"_key] = wish_icon("delete");
      (*clear)["tooltip"_key] = "Clear " + r.caption;
      clear_buttons_[wish_id_of(clear)] = {component_class, r.key};
      actions.push_back(clear);
    }
    if (r.asset) {
      std::string kind = r.asset->drag_class();
      if (kind.size() > 5 && kind.compare(kind.size() - 5, 5, "Asset") == 0)
        kind.resize(kind.size() - 5);
      auto slot = build_asset_slot(
          gs, path, r.caption, current, kind, section_children, idx, r.asset->drag_class(), actions);
      asset_ref_widgets_[wish_id_of(slot)] =
          asset_ref_binding{component_class, r.key, r.asset->drag_class(), r.asset->setter()};
    } else {
      auto slot = build_asset_slot(gs, path, r.caption, current, "object", section_children, idx, {}, actions);
      (*slot)["drop_type"_key] = std::string{"HierarchyObject"};
      (*slot)["tooltip"_key] = std::string{"Drag an object from the Hierarchy and drop it here to reference it."};
      object_ref_widgets_[wish_id_of(slot)] = object_ref_binding{component_class, r.key, r.object->component()};
    }
  }
}

void inspector_window::on_object_ref_dropped(context& gs, key_t widget_id, const dynamic& payload) {
  const object_ref_binding binding = object_ref_widgets_.at(widget_id);
  auto selection = inspected_selection(gs);
  object* owner = selection ? resolve_object(gs, *selection) : nullptr;
  if (!owner || !gs.scene_manager || !owner->find_component(binding.component_class))
    return;
  if (payload.get_as<std::string>("type"_key, std::string{}) != "HierarchyObject")
    return;
  const std::string text = payload.get_as<std::string>("payload"_key, std::string{});
  uint64_t id = 0;
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), id);
  if (error != std::errc{} || end != text.data() + text.size())
    return; // a layer row, not an object
  const key_t target_id{static_cast<hash_t>(id)};
  object* target = resolve_object(gs, object_ref{selection->scene_name, target_id});
  if (!target)
    return;
  if (!binding.required_component.empty() && !target->find_component(key_t{binding.required_component})) {
    log_warning(kLogEditor,
        "'" + target->get_as<std::string>("name"_key, std::string{}) + "' has no " + binding.required_component);
    return;
  }
  dynamic fields;
  fields[binding.field_name] = target_id;
  gs.editor_manager->execute(gs,
      std::make_unique<set_field_command>(*selection, binding.field_name, std::move(fields), binding.component_class));
}

void inspector_window::build_asset_info_section(context& gs, const std::string& asset_class,
    const std::string& path, dynamic_ptr& section_children, int32_t& idx) {
  // The part every picked asset shows first: where it lives and how it is
  // built, so the source can be changed and rebuilt.
  const std::string base_path = internal_root_key_ + ".vbox.sections.asset";
  auto header = stamp_widget(gs, "CollapsingHeader"_key, base_path);
  (*header)["label"_key] = class_label(asset_class) + ": " + path;
  (*header)["icon"_key] = wish_icon("file");
  (*header)["open"_key] = true;
  auto children = dynamic_ptr{key_t{0U}, {}};
  int32_t ci = 0;
  auto add_line = [&](const std::string& text) {
    auto label = stamp_widget(gs, "Label"_key, base_path + ".line" + std::to_string(ci));
    (*label)["text"_key] = text;
    (*children)[static_cast<size_t>(ci++)] = dynamic_ptr{label};
  };
  add_line("Type: " + class_label(asset_class));
  add_line("File: " + path);
  {
    auto open = stamp_widget(gs, "Button"_key, base_path + ".open_external");
    (*open)["label"_key] = std::string{"Open Externally"};
    (*open)["icon"_key] = wish_icon("open_in_new");
    (*open)["tooltip"_key] =
        std::string{"Open the source file with the program the system associates with its extension"};
    external_open_id_ = wish_id_of(open);
    external_open_asset_ = path;
    (*children)[static_cast<size_t>(ci++)] = dynamic_ptr{open};
  }
  if (asset_class == "PrefabAsset") {
    auto open = stamp_widget(gs, "Button"_key, base_path + ".open_prefab");
    (*open)["label"_key] = std::string{"Open Prefab"};
    (*open)["tooltip"_key] = std::string{"Edit the prefab in isolation"};
    prefab_buttons_[wish_id_of(open)] = "open:" + path;
    (*children)[static_cast<size_t>(ci++)] = dynamic_ptr{open};
  }
  if (gs.asset_manager && !gs.asset_manager->source_dir().empty()) {
    // The .meta describing the baked file: "<dir>/<name up to the first '.'>.meta".
    const std::string meta_path = meta_path_of(path);
    std::string error;
    auto meta = toolchains::parse_asset_meta(gs.asset_manager->sources().resolve(meta_path), error);
    if (meta && !meta->toolchain.empty()) {
      add_line("Toolchain: " + meta->toolchain);
      for (const auto& src : meta->sources)
        add_line("Source (" + src.role + "): " + src.relative_path);
    } else if (path.ends_with(".strings")) {
      // Baked with the other languages by one .meta of another name.
      const source_tree& assets = gs.asset_manager->sources();
      const std::string language = std::filesystem::path(path).stem().string();
      int found = 0;
      for (const string_source& src : string_sources_of(assets, path))
        if (src.language == language && ++found)
          add_line("Source: " + assets.relative(src.file).generic_string());
      if (!found)
        add_line("No source asset (baked or generated file).");
    } else {
      add_line("No source asset (baked or generated file).");
    }
    if (const auto entry = toolchains::find_import_of(gs.asset_manager->sources(), meta_path)) {
      const source_tree& assets = gs.asset_manager->sources();
      toolchains::import_options options;
      options.importers_dir = toolchains::find_importers_dir(gs.asset_manager->processor_path().parent_path());
      if (const auto project = gs.package_manager ? gs.package_manager->source_project() : std::nullopt)
        options.project_dir = project->root;
      const auto state = toolchains::import_status(*entry, assets, gs.resource_dir, options);
      import_owner_ = entry->owner;
      add_line("Imported by: " + entry->section.importer + " (" + entry->owner + ")");
      for (const std::string& source : entry->section.sources)
        add_line("Imported from: " + source);
      add_line(state.stale ? "Import: out of date, " + state.reason : "Import: up to date");
      auto add_button = [&](const char* id, const char* label, const char* tooltip) {
        auto button = stamp_widget(gs, "Button"_key, base_path + "." + id);
        (*button)["label"_key] = std::string{label};
        (*button)["tooltip"_key] = std::string{tooltip};
        import_buttons_[wish_id_of(button)] = id;
        (*children)[static_cast<size_t>(ci++)] = dynamic_ptr{button};
      };
      add_button("reimport", "Reimport", "Run the importer again. Your edits of what it made are kept");
      add_button("reimport_discard", "Reimport and Discard Edits",
          "Run the importer again and drop every edit made to the files it made");
      if (pending_discard_ == entry->owner) {
        add_line("Edits made to the imported files are lost. This cannot be undone.");
        add_button("reimport_confirm", "Discard Edits", "");
        add_button("reimport_cancel", "Cancel", "");
      }
      add_button("detach", "Detach",
          "Remove the import: its files become ordinary assets, and are no longer updated from the source");
    }
  }
  (*header)["children"_key] = children;
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{header};
}

void inspector_window::build_agent_info_section(
    context& gs, const std::string& path, dynamic_ptr& section_children, int32_t& idx) {
  // Agent metadata of the asset (spec/31): description, tags, notes, license,
  // written to its `.info` sidecar. Only assets with a `.meta` can hold it.
  if (!gs.asset_manager || gs.asset_manager->source_dir().empty())
    return;
  const std::string file = path.substr(0, path.find('#'));
  auto info_file = metadata::resolve_info_path(gs.asset_manager->sources(), file);
  if (!info_file)
    return;
  metadata::asset_info info;
  try {
    info = metadata::read_asset_info(*info_file);
  } catch (const metadata::info_error&) {
    return; // a corrupt sidecar is never edited from here
  }
  info_asset_path_ = file;
  const std::string base_path = internal_root_key_ + ".vbox.sections.agent_info";
  auto header = stamp_widget(gs, "CollapsingHeader"_key, base_path);
  (*header)["label"_key] = std::string{"Agent Info"};
  (*header)["icon"_key] = genie_icon("component");
  (*header)["open"_key] = true;
  // The same property grid as the Agent Info component: names on the left.
  auto text = [](const char* caption, const std::string& value, int order, const char* help, int lines) {
    field f{value, attr<DisplayName>(caption), attr<Description>(help), attr<Order>(order)};
    if (lines > 0)
      f.addAttribute(attr<Multiline>(lines));
    return f;
  };
  const std::vector<std::pair<std::string, field>> fields{
      {"description", text("Description", info.description, 0, "What this asset is and what it is for.", 3)},
      {"tags", text("Tags", metadata::join_tags(info.tags), 1, "Comma-separated classification tags.", 0)},
      {"notes", text("Notes", info.notes, 2, "Guidance for whoever edits or uses it.", 3)},
      {"license", text("License", info.license, 3, "License and attribution.", 0)}};
  auto children = dynamic_ptr{key_t{0U}, {}};
  info_inspector_ = stamp_object_inspector(gs, base_path + ".fields");
  info_inspector_->set_target(gs, make_view("genie.AssetInfoView", fields));
  (*children)[size_t{0}] = dynamic_ptr{info_inspector_};
  (*header)["children"_key] = children;
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{header};
}

void inspector_window::on_asset_info_changed(context& gs, const std::string& field, const std::string& value) {
  if (!gs.asset_manager || gs.asset_manager->source_dir().empty() || info_asset_path_.empty() || !gs.editor_manager)
    return;
  auto info_file = metadata::resolve_info_path(gs.asset_manager->sources(), info_asset_path_);
  if (!info_file)
    return;
  try {
    metadata::asset_info info = metadata::read_asset_info(*info_file);
    nlohmann::json patch = nlohmann::json::object();
    if (field == "tags")
      patch["tags"] = metadata::split_tags(value);
    else
      patch[field] = value;
    patch["authored_by"] = "human"; // edited in the editor: a person wrote it
    if (!metadata::apply_patch(info, patch))
      return;
    const std::string text = info.empty() && info.extra.empty() ? std::string{} : metadata::serialize_asset_info(info);
    gs.editor_manager->execute(
        gs, std::make_unique<set_asset_info_command>(*info_file, text, info_asset_path_), kAssetInfoMergeId);
  } catch (const std::exception& e) {
    log_warning("editor", std::string{"cannot save asset info: "} + e.what());
  }
}

void inspector_window::build_prefab_section(context& gs, object& obj, dynamic_ptr& section_children, int32_t& idx) {
  auto loc = locate_prefab_node(obj);
  if (!loc)
    return;
  auto* pic = find_prefab_instance(*loc->outermost);
  if (!pic)
    return;
  const std::string base_path = internal_root_key_ + ".vbox.sections.prefab";
  auto header = stamp_widget(gs, "CollapsingHeader"_key, base_path);
  (*header)["label"_key] = "Prefab: " + pic->prefab_path();
  (*header)["icon"_key] = genie_icon("prefab");
  (*header)["open"_key] = !collapsed_sections_.count("PrefabInstanceComponent"_key);
  section_headers_[wish_id_of(header)] = "PrefabInstanceComponent"_key;
  auto children = dynamic_ptr{key_t{0U}, {}};
  int32_t ci = 0;

  const size_t fields = pic->records(override_kind::field).size();
  const size_t comps = pic->records(override_kind::added_component).size() +
                       pic->records(override_kind::removed_component).size();
  auto summary = stamp_widget(gs, "Label"_key, base_path + ".summary");
  (*summary)["text"_key] = loc->path.empty()
      ? std::to_string(fields) + " overridden field(s), " + std::to_string(comps) + " component change(s)"
      : std::string{"Part of instance '"} + loc->outermost->get_as<std::string>("name"_key) + "'";
  (*children)[static_cast<size_t>(ci++)] = dynamic_ptr{summary};

  auto row = stamp_widget(gs, "HorizontalLayout"_key, base_path + ".buttons");
  auto buttons = dynamic_ptr{key_t{0U}, {}};
  int32_t bi = 0;
  auto button = [&](const char* key, const char* label, const char* tooltip) {
    auto b = stamp_widget(gs, "Button"_key, base_path + ".buttons." + key);
    (*b)["label"_key] = std::string{label};
    (*b)["tooltip"_key] = std::string{tooltip};
    (*b)["order"_key] = bi;
    prefab_buttons_[wish_id_of(b)] = key;
    (*buttons)[static_cast<size_t>(bi++)] = dynamic_ptr{b};
  };
  button("open", "Open", "Edit the prefab in isolation");
  button("apply", "Apply All", "Write this instance's overrides into the prefab");
  button("revert", "Revert All", "Drop this instance's overrides");
  if (loc->path.empty())
    button("unpack", "Unpack", "Break the link to the prefab, keeping the objects");
  (*row)["children"_key] = buttons;
  row->refresh_children_order();
  (*children)[static_cast<size_t>(ci++)] = dynamic_ptr{row};

  (*header)["children"_key] = children;
  header->refresh_children_order();
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{header};
}

// ── Game UI (spec/44_game_ui section 11) ────────────────────────────────────

namespace {

/// Fields the UI layout pass writes on an object with a UiRectComponent:
/// its pose, its mesh and text boxes, and (under a UiLayoutComponent) its
/// own offsets.
bool driven_by_ui_layout(object& obj, key_t component_class, key_t field_key) {
  auto* rc = dynamic_cast<ui_rect_component*>(obj.find_component("UiRectComponent"_key));
  if (!rc)
    return false;
  const hash_t c = component_class.id, f = field_key.id;
  if (c == "PoseComponent"_key.id)
    return f == "position"_key.id || f == "scale"_key.id;
  if (c == "SpriteComponent"_key.id || c == "TextComponent"_key.id)
    return f == "width"_key.id || f == "height"_key.id || f == "pivot"_key.id;
  if (c == "UiRectComponent"_key.id && !rc->ignore_layout()) {
    auto ud = std::dynamic_pointer_cast<object_parent>(obj.getUserdata());
    if (ud && ud->parent && ud->parent->find_component("UiLayoutComponent"_key))
      return f == "anchor_min"_key.id || f == "anchor_max"_key.id || f == "offset_min"_key.id ||
             f == "offset_max"_key.id;
  }
  return false;
}

} // namespace

wish::object_inspector::field_decorator inspector_window::field_decorator_for(object& obj, key_t component_class) {
  auto prefab = prefab_field_decorator(obj, component_class);
  std::unordered_set<hash_t> driven;
  if (component_class.id != 0U)
    if (auto proto = find_class_prototype("genie"_key, component_class))
      proto->forEach([&](key_t k, const field&) {
        if (driven_by_ui_layout(obj, component_class, k))
          driven.insert(k.id);
      });
  if (driven.empty())
    return prefab;
  return [prefab, driven](key_t field_key) {
    wish::object_inspector::field_decoration d;
    if (prefab)
      d = prefab(field_key);
    if (driven.count(field_key.id)) {
      if (d.name_color.empty())
        d.name_color = "#8A8F98";
      d.tooltip_note += std::string{d.tooltip_note.empty() ? "" : "\n"} + "Driven by UI layout";
    }
    return d;
  };
}

void inspector_window::build_anchor_preset_row(context& gs, const std::string& base_path, int32_t& field_idx,
                                               component& comp, dynamic_ptr& section_children, int32_t& idx) {
  auto* rc = dynamic_cast<ui_rect_component*>(&comp);
  if (!rc)
    return;
  const ui::rect_spec spec = rc->spec();
  const auto current = ui::find_anchor_preset(spec.anchor_min, spec.anchor_max);
  std::string items = "Custom";
  for (const auto& preset : ui::anchor_presets())
    items += std::string{"\n"} + preset.name;
  auto widget = build_combo_row(gs, base_path + ".field" + std::to_string(field_idx++), "Anchors", items,
      current ? static_cast<int32_t>(*current + 1) : 0, section_children, idx);
  anchor_combo_id_ = wish_id_of(widget);
}

void inspector_window::on_anchor_preset_changed(context& gs, const dynamic& payload) {
  auto* em = gs.editor_manager.get();
  auto selection = inspected_selection(gs);
  object* obj = selection ? resolve_object(gs, *selection) : nullptr;
  auto* rc = obj ? dynamic_cast<ui_rect_component*>(obj->find_component("UiRectComponent"_key)) : nullptr;
  const int32_t index = payload.get_as<int32_t>("value"_key, 0);
  const auto& presets = ui::anchor_presets();
  if (!rc || index < 1 || static_cast<std::size_t>(index) > presets.size())
    return; // "Custom" changes nothing
  const ui::anchor_preset& preset = presets[static_cast<std::size_t>(index - 1)];
  ui::rect_spec spec = rc->spec();
  if (const auto parent = ui_parent_rect(*obj))
    spec = ui::rebase_anchors(*parent, spec, preset.anchor_min, preset.anchor_max);
  else
    spec.anchor_min = preset.anchor_min, spec.anchor_max = preset.anchor_max;
  const bool own_group = em->begin_group(std::string{"Anchors: "} + preset.name);
  auto set = [&](key_t name, vec2 v) {
    dynamic value;
    value[name] = std::vector<float>{v.x, v.y};
    em->execute(gs, std::make_unique<set_field_command>(*selection, name, std::move(value), "UiRectComponent"_key));
  };
  set("anchor_min"_key, spec.anchor_min);
  set("anchor_max"_key, spec.anchor_max);
  set("offset_min"_key, spec.offset_min);
  set("offset_max"_key, spec.offset_max);
  if (own_group)
    em->end_group();
}

wish::object_inspector::field_decorator inspector_window::prefab_field_decorator(object& obj, key_t component_class) {
  auto loc = locate_prefab_node(obj);
  if (!loc)
    return nullptr;
  auto* pic = find_prefab_instance(*loc->outermost);
  if (!pic)
    return nullptr;
  // Snapshot the marks: the decorator runs during this rebuild only.
  std::unordered_set<hash_t> overridden;
  for (const auto& r : pic->records(override_kind::field))
    if (r.component.id == component_class.id && r.path.size() == loc->path.size() &&
        std::equal(r.path.begin(), r.path.end(), loc->path.begin(),
                   [](key_t a, key_t b) { return a.id == b.id; }))
      overridden.insert(r.field.id);
  if (overridden.empty())
    return nullptr;
  return [overridden](key_t field_key) {
    wish::object_inspector::field_decoration d;
    if (overridden.count(field_key.id)) {
      d.name_color = "#4FA3FF";
      d.tooltip_note = "Overridden in this prefab instance";
      d.menu = {{"revert", "Revert"}, {"apply", "Apply to Prefab"}};
    }
    return d;
  };
}

void inspector_window::run_prefab_override_action(
    context& gs, const std::string& action, key_t component_class, std::optional<key_t> field) {
  auto sel = inspected_selection(gs);
  object* obj = sel ? resolve_object(gs, *sel) : nullptr;
  auto loc = obj ? locate_prefab_node(*obj) : std::nullopt;
  if (!loc)
    return;
  const object_ref inst{sel->scene_name, loc->outermost->id()};
  override_filter filter;
  filter.path = loc->path;
  filter.exact_path = true;
  filter.component = component_class;
  filter.field = field;
  if (action == "apply")
    gs.editor_manager->execute(gs, std::make_unique<apply_prefab_command>(
                                       inst, find_prefab_instance(*loc->outermost)->prefab_path(), *sel, filter));
  else if (action == "revert")
    gs.editor_manager->execute(gs, std::make_unique<revert_prefab_command>(inst, *sel, filter));
}

bool inspector_window::prefab_field_menu_clicked(context& gs, key_t widget_id) {
  for (auto& sec : sections_) {
    if (!sec.inspector)
      continue;
    if (auto click = sec.inspector->handle_menu_clicked(widget_id)) {
      run_prefab_override_action(gs, click->action, sec.component_class.value_or(key_t{0U}), click->field_name);
      return true;
    }
  }
  return false;
}

void inspector_window::on_import_button(context& gs, const std::string& action) {
  const std::string owner = import_owner_;
  pending_discard_ = action == "reimport_discard" ? owner : std::string{};
  if (action == "reimport" || action == "reimport_confirm") {
    if (!asset_window::reimport(gs, owner, action == "reimport_confirm"))
      log_warning(kLogEditor, "reimport: open the Assets panel first");
  } else if (action == "detach" && gs.asset_manager) {
    std::string error;
    if (toolchains::detach_import(gs.asset_manager->sources(), owner, error))
      log_info(kLogEditor, "detached the import in " + owner);
    else
      log_warning(kLogEditor, "detach: " + error);
  }
  refresh_from_selection(gs);
}

void inspector_window::on_prefab_button(context& gs, const std::string& action) {
  if (action.rfind("open:", 0) == 0) {
    try {
      open_prefab_scene(gs, action.substr(5));
    } catch (const std::exception& e) {
      log_error(kLogEditor, std::string("cannot open prefab: ") + e.what());
    }
    return;
  }
  auto sel = inspected_selection(gs);
  object* obj = sel ? resolve_object(gs, *sel) : nullptr;
  auto loc = obj ? locate_prefab_node(*obj) : std::nullopt;
  if (!loc)
    return;
  const object_ref inst{sel->scene_name, loc->outermost->id()};
  const std::string prefab = find_prefab_instance(*loc->outermost)->prefab_path();
  if (action == "open") {
    try {
      open_prefab_scene(gs, prefab);
    } catch (const std::exception& e) {
      log_error(kLogEditor, std::string("cannot open prefab: ") + e.what());
    }
  } else if (action == "apply") {
    gs.editor_manager->execute(gs, std::make_unique<apply_prefab_command>(inst, prefab, inst, override_filter{}));
  } else if (action == "revert") {
    gs.editor_manager->execute(gs, std::make_unique<revert_prefab_command>(inst, inst, override_filter{}));
  } else if (action == "unpack") {
    gs.editor_manager->execute(gs, std::make_unique<unpack_prefab_command>(inst, false));
  }
}

void inspector_window::focus_name_field(context& gs) {
  (void)gs;
  if (name_ptr_)
    (*name_ptr_)["focus_request"_key] = name_ptr_->get_as<int32_t>("focus_request"_key, 0) + 1;
}

std::optional<object_ref> inspector_window::inspected_selection(context& gs) const {
  if (locked_)
    return locked_;
  return gs.editor_manager ? gs.editor_manager->current_selection() : std::nullopt;
}

void inspector_window::update_title_buttons(const object& obj) {
  (*visible_ptr_)["icon"_key] = wish_icon(obj.visible() ? "visibility" : "visibility_off");
  (*visible_ptr_)["tooltip"_key] = std::string{obj.visible() ? "Visible (click to hide)" : "Hidden (click to show)"};
  (*lock_ptr_)["icon"_key] = wish_icon(locked_ ? "lock" : "lock_open");
  (*lock_ptr_)["tooltip"_key] = std::string{
      locked_ ? "Locked on this object (click to follow the selection)" : "Keep showing this object"};
}

bool inspector_window::any_section_open() const {
  return std::any_of(section_headers_.begin(), section_headers_.end(),
      [&](const auto& header) { return !collapsed_sections_.count(header.second); });
}

void inspector_window::update_collapse_button() {
  const bool open = any_section_open();
  (*collapse_ptr_)["icon"_key] = wish_icon(open ? "expand_less" : "expand_more");
  (*collapse_ptr_)["tooltip"_key] = std::string{open ? "Collapse all" : "Expand all"};
}

void inspector_window::toggle_all_sections(context& gs) {
  const bool collapse = any_section_open();
  for (const auto& [widget, shown_class] : section_headers_) {
    if (collapse)
      collapsed_sections_.insert(shown_class);
    else
      collapsed_sections_.erase(shown_class);
  }
  refresh_from_selection(gs);
}

void inspector_window::refresh_from_selection(context& gs) {
  // A lock ends with its object (deleted, or its scene closed).
  if (locked_ && !resolve_object(gs, *locked_))
    locked_.reset();
  std::optional<object_ref> selection = inspected_selection(gs);

  // Only a single selected object is shown and edited.
  const size_t selected_count =
      locked_ ? 1 : (gs.editor_manager ? gs.editor_manager->selected_objects().size() : 0);
  if (selected_count > 1)
    selection.reset();

  object* obj = selection ? resolve_object(gs, *selection) : nullptr;

  // An asset picked in the Assets panel replaces the object selection; its
  // settings are shown below.
  std::optional<std::pair<std::string, std::string>> asset_selection;
  if (!obj && gs.editor_manager && gs.asset_manager) {
    asset_selection = gs.editor_manager->current_asset();
  }
  // A layer picked in the Hierarchy (spec/25_camera_parallax/DESIGN.md 7.3).
  layer* selected_layer = nullptr;
  std::string layer_name;
  if (!obj && !asset_selection && gs.editor_manager) {
    if (auto sel = gs.editor_manager->selected_layer()) {
      selected_layer = resolve_layer(gs, sel->first, sel->second);
      layer_name = selected_layer ? layer_display_name(*selected_layer, sel->second) : std::string{};
      if (layer_name.empty())
        layer_name = "Layer #" + std::to_string(sel->second.id);
    }
  }

  // The scene itself, picked by clicking the Hierarchy's root row.
  scene* selected_scene = nullptr;
  std::string scene_label;
  if (!obj && !asset_selection && !selected_layer && gs.editor_manager && gs.scene_manager)
    if (auto sk = gs.editor_manager->selected_scene())
      if (auto sc = gs.scene_manager->find(*sk)) {
        selected_scene = sc.get();
        scene_label = lookup_registered_key_name(sk->id).value_or(std::string{"Scene"});
      }
  // A locked layer's object (or the locked layer itself) shows read-only.
  read_only_ = (obj && is_object_locked(gs, *selection)) || (selected_layer && selected_layer->locked());
  const std::string locked_suffix = read_only_ ? "  |  locked" : "";

  // Header: icon + editable name + object menu, and a dim "Class | #id"
  // line below it (Unity's header row).
  (*title_ptr_)["visible"_key] = obj != nullptr;
  (*add_ptr_)["visible"_key] = obj != nullptr && !read_only_;
  if (obj) {
    key_t obj_class = obj->as<key_t>(dynamic::CLASS);
    (*title_icon_ptr_)["src"_key] = object_icon(*obj);
    (*name_ptr_)["value"_key] = obj->get_as<std::string>("name"_key, std::string{});
    update_title_buttons(*obj);
    (*header_ptr_)["text"_key] =
        class_display_name("genie"_key, obj_class) + "  |  #" + std::to_string(obj->id().id) + locked_suffix;
    (*copy_id_ptr_)["copy_text"_key] = std::to_string(obj->id().id);
  } else if (asset_selection) {
    (*header_ptr_)["text"_key] = class_label(asset_selection->first) + "  |  " + asset_selection->second;
  } else if (selected_layer) {
    (*header_ptr_)["text"_key] = "Layer  |  " + layer_name + locked_suffix;
  } else if (selected_scene) {
    (*header_ptr_)["text"_key] = "Scene  |  " + scene_label;
  } else if (selected_count > 1) {
    (*header_ptr_)["text"_key] =
        std::to_string(selected_count) + " objects selected. Select a single object to edit it.";
  } else {
    (*header_ptr_)["text"_key] = std::string{"No object selected."};
  }
  if (gs.editor_manager && gs.editor_manager->rename_requests() != rename_requests_seen_) {
    rename_requests_seen_ = gs.editor_manager->rename_requests();
    // F2 renames the selection: not an object the lock keeps here instead.
    if (obj && (!locked_ || *locked_ == gs.editor_manager->current_selection()))
      focus_name_field(gs);
  }

  const auto sizes = drawn_sizes(); // before the old widgets go
  // Release every object_inspector instance's own built children before
  // erasing the instances themselves (see the class doc comment's "Widget
  // rebuild" section -- object_inspector::release() is not automatic).
  for (auto& sec : sections_)
    if (sec.inspector)
      sec.inspector->release(gs);
  sections_.clear();
  for (auto& sec : script_sections_)
    if (sec.inspector)
      sec.inspector->release(gs);
  script_sections_.clear();
  if (info_inspector_)
    info_inspector_->release(gs);
  info_inspector_.reset();
  if (asset_settings_ && asset_settings_->inspector)
    asset_settings_->inspector->release(gs);
  asset_settings_.reset();
  if (sprite_ && sprite_->inspector)
    sprite_->inspector->release(gs);
  sprite_.reset();
  sprite_name_widgets_.clear();
  sprite_point_widgets_.clear();
  sprite_buttons_.clear();

  // Erase the previous rebuild's dynamic widgets before creating fresh ones
  // -- see dynamic_widget_ids_/dynamic_widget_paths_'s doc comments.
  auto& c = ctx();
  for (key_t old_id : dynamic_widget_ids_)
    c.objects.erase(old_id.id);
  dynamic_widget_ids_.clear();
  for (const auto& old_path : dynamic_widget_paths_)
    gs.ui_objects.erase(old_path);
  dynamic_widget_paths_.clear();
  animation_combo_widgets_.clear();
  center_pivot_button_id_ = {};
  external_open_id_ = key_t{0U};
  anchor_combo_id_ = key_t{0U};
  asset_ref_widgets_.clear();
  object_ref_widgets_.clear();
  clear_buttons_.clear();
  reset_exploration_buttons_.clear();
  particle_preview_ = {};
  mesh_param_widgets_.clear();
  mesh_texture_widgets_.clear();
  asset_lists_.clear();
  list_drop_widgets_.clear();
  list_button_widgets_.clear();
  effect_region_widgets_.clear();
  solo_widgets_.clear();
  effect_texture_widgets_.clear();
  asset_open_buttons_.clear();
  awaited_thumbnail_.clear();
  prefab_buttons_.clear();
  import_buttons_.clear();
  prefab_component_items_.clear();
  remove_buttons_.clear();
  shape_buttons_.clear();
  package_unlink_buttons_.clear();
  package_drop_widgets_.clear();
  package_confirm_button_ = key_t{0U};
  section_headers_.clear();
  add_menu_items_.clear();

  auto* sections_children_p = sections_ptr_->findField<dynamic_ptr>("children"_key);
  if (!sections_children_p)
    return;
  auto& sections_children = *sections_children_p;
  sections_children->clear();

  std::unordered_set<key_t, key_t, key_t> attached_classes;
  int32_t section_idx = 0;
  if (obj) {
    // A subclass's own fields first, above the components (a plain
    // Object has none beyond the header's name and id).
    if (obj->as<key_t>(dynamic::CLASS) != "Object"_key) {
      auto object_header = build_object_section(gs, *obj);
      (*sections_children)[static_cast<size_t>(section_idx)] = dynamic_ptr{object_header};
      ++section_idx;
    }

    build_prefab_section(gs, *obj, sections_children, section_idx);

    auto* comps = obj->findField<dynamic_ptr>("components"_key);
    if (comps && *comps) {
      (*comps)->forEachChild<component>([&](key_t class_key, component& comp) {
        attached_classes.insert(class_key);
        if (class_key == "PrefabInstanceComponent"_key)
          return; // shown as the Prefab section above
        auto header = build_component_section(gs, class_key, comp);
        (*sections_children)[static_cast<size_t>(section_idx)] = dynamic_ptr{header};
        ++section_idx;
      });
    }
  }
  if (selected_scene) {
    // The scene's own fields (name, navigation grid, ...), edited through
    // set_scene_field_command (on_field_changed()).
    std::string base_path = internal_root_key_ + ".vbox.sections.scene";
    auto header = stamp_widget(gs, "CollapsingHeader"_key, base_path);
    (*header)["label"_key] = std::string{"Scene"};
    (*header)["icon"_key] = genie_icon("scene");
    (*header)["open"_key] = !collapsed_sections_.count("Scene"_key);
    section_headers_[wish_id_of(header)] = "Scene"_key;
    auto section_children = dynamic_ptr{key_t{0U}, {}};
    auto oi = stamp_object_inspector(gs, base_path + ".fields");
    restore_key_enums("Scene"_key, *selected_scene);
    oi->set_target(gs, alias_ptr(selected_scene));
    sections_.push_back(inspector_section{std::nullopt, oi});
    (*section_children)[size_t{0}] = dynamic_ptr{oi};
    size_t package_idx = 1;
    if (auto sk = gs.editor_manager->selected_scene())
      build_packages_rows(gs, *sk, base_path + ".packages", section_children, package_idx);
    (*header)["children"_key] = section_children;
    (*sections_children)[static_cast<size_t>(section_idx)] = dynamic_ptr{header};
    ++section_idx;
  }
  if (selected_layer) {
    // The layer's own fields (order, visibility, parallax), edited through
    // set_layer_field_command (on_field_changed()).
    std::string base_path = internal_root_key_ + ".vbox.sections.layer";
    auto header = stamp_widget(gs, "CollapsingHeader"_key, base_path);
    (*header)["label"_key] = std::string{"Layer"};
    (*header)["icon"_key] = genie_icon("layers");
    (*header)["open"_key] = !collapsed_sections_.count("Layer"_key);
    section_headers_[wish_id_of(header)] = "Layer"_key;
    auto section_children = dynamic_ptr{key_t{0U}, {}};
    auto oi = stamp_object_inspector(gs, base_path + ".fields");
    oi->set_target(gs, alias_ptr(selected_layer));
    sections_.push_back(inspector_section{std::nullopt, oi});
    (*section_children)[size_t{0}] = dynamic_ptr{oi};
    // A layer drawn after post-processing is above every post-processed
    // layer whatever its order (spec/34_post_processing/DESIGN.md 3.9).
    if (selected_layer->after_post_processing() && gs.scene_manager) {
      std::string above;
      if (auto sel = gs.editor_manager->selected_layer()) {
        if (auto sc = gs.scene_manager->find(sel->first)) {
          const int32_t order = selected_layer->get_as<int32_t>("order"_key, 0);
          sc->for_each_layer_ordered([&](key_t k, layer& l) {
            if (&l != selected_layer && !l.after_post_processing() && l.get_as<int32_t>("order"_key, 0) > order)
              above = layer_display_name(l, k);
          });
        }
      }
      if (!above.empty()) {
        auto warning = stamp_widget(gs, "Label"_key, base_path + ".post_order_warning");
        (*warning)["text"_key] = "Drawn after post-processing: shown above \"" + above +
            "\" although that layer has a higher order.";
        (*warning)["wrap"_key] = true;
        (*section_children)[size_t{1}] = dynamic_ptr{warning};
      }
    }
    (*header)["children"_key] = section_children;
    (*sections_children)[static_cast<size_t>(section_idx)] = dynamic_ptr{header};
    ++section_idx;
  }
  if (asset_selection) {
    // Every asset type has the same layout: its info, then the fields that
    // can be edited, then the agent info.
    const auto& [asset_class, path] = *asset_selection;
    build_asset_info_section(gs, asset_class, path, sections_children, section_idx);
    if (asset_class == "AtlasImage")
      build_sprite_section(gs, path, sections_children, section_idx);
    if (asset_class == "TilesetAsset")
      build_tileset_section(gs, path, sections_children, section_idx);
    build_atlas_coverage_section(gs, path, sections_children, section_idx);
    if (is_previewable_asset(path))
      build_asset_preview_section(gs, path, sections_children, section_idx);
    else
      build_file_preview_section(gs, path, sections_children, section_idx);
    if (asset_class == "PostEffectAsset") {
      build_effect_asset_section(gs, path, sections_children, section_idx);
    } else {
      build_meta_settings_section(gs, path, sections_children, section_idx);
    }
    if (is_previewable_asset(path))
      bind_asset_preview_rows(gs, path);
    build_agent_info_section(gs, path, sections_children, section_idx);
  }
  sections_ptr_->refresh_children_order();

  // Add Component: every registered component class, grouped by class
  // Category, with its icon; classes already attached are shown disabled
  // (reflection over the registry, never a hardcoded list).
  auto menus = dynamic_ptr{key_t{0U}, {}};
  if (obj) {
    int32_t ci = 0;
    for (auto& [category, list] : classes_by_category("genie"_key, "Component"_key, /*include_base=*/false)) {
      std::string cat_path = internal_root_key_ + ".vbox.add.cat" + std::to_string(ci);
      auto cat = stamp_widget(gs, "Menu"_key, cat_path);
      (*cat)["label"_key] = category;
      (*cat)["order"_key] = ci;
      auto items = dynamic_ptr{key_t{0U}, {}};
      int32_t ii = 0;
      for (auto& choice : list) {
        auto item = stamp_widget(gs, "MenuItem"_key, cat_path + ".item" + std::to_string(ii));
        (*item)["label"_key] = choice.label;
        (*item)["icon"_key] = choice.icon;
        (*item)["order"_key] = ii;
        (*item)["enabled"_key] = attached_classes.count(choice.klass) == 0;
        add_menu_items_[wish_id_of(item)] = choice.klass;
        (*items)[static_cast<size_t>(ii++)] = dynamic_ptr{item};
      }
      (*cat)["children"_key] = items;
      cat->refresh_children_order();
      (*menus)[static_cast<size_t>(ci++)] = dynamic_ptr{cat};
    }
  }
  (*add_ptr_)["children"_key] = menus;
  add_ptr_->refresh_children_order();
  if (sections_ptr_)
    wrap_multiline_inputs(*sections_ptr_);
  restore_drawn_sizes(sizes);
  update_collapse_button();
}

// ── Event routing ─────────────────────────────────────────────────────────────

namespace {

/// Merge id for the Inspector's property edits (spec/29_undo_history
/// section 6): consecutive edits of the same property (a number drag, a
/// color drag, typing a name) become one history entry. wish reports no
/// gesture start/end for these widgets, so the gesture is "until something
/// else happens": another property, undo/redo, a save, any other command.
constexpr uint64_t kInspectorMergeId = 0x1a5bec7001ULL;

} // namespace

void inspector_window::on_field_changed(
    context& gs, const wish::object_inspector::field_edit& edit, std::optional<key_t> component_class) {
  if (!gs.editor_manager)
    return;
  auto selection = inspected_selection(gs);
  if (!selection) {
    // The scene section: an undoable scene field edit.
    if (auto sk = gs.editor_manager->selected_scene()) {
      gs.editor_manager->execute(
          gs, std::make_unique<set_scene_field_command>(*sk, edit.field_name, edit.new_value), kInspectorMergeId);
      return;
    }
    // The layer section (refresh_from_selection()): an undoable layer edit.
    if (auto sel = gs.editor_manager->selected_layer()) {
      if (edit.field_name.id == "name"_key.id) {
        // Renaming keeps the layer's identity and refuses a taken or empty name.
        auto new_name = edit.new_value.get_as<std::string>("name"_key, std::string{});
        if (auto sc = gs.scene_manager ? gs.scene_manager->find(sel->first) : nullptr)
          if (!layer_name_taken(*sc, new_name, &sel->second))
            gs.editor_manager->execute(
                gs, std::make_unique<rename_layer_command>(sel->first, sel->second, new_name), kInspectorMergeId);
        return;
      }
      gs.editor_manager->execute(
          gs, std::make_unique<set_layer_field_command>(sel->first, sel->second, edit.field_name, edit.new_value),
          kInspectorMergeId);
    }
    return;
  }
  object* obj = component_class ? resolve_object(gs, *selection) : nullptr;
  if (component_class && component_class->id == "ParticleEmitterComponent"_key.id &&
      edit.field_name.id == "curve_time"_key.id) {
    suppress_refresh_ = false; // the curves show other times
    edit_curve_time(gs, *selection, edit.new_value.get_as<key_t>("curve_time"_key, key_t{}));
    return;
  }
  if (const auto* shaped = obj ? dynamic_cast<shaped_component*>(obj->find_component(*component_class)) : nullptr) {
    // Its handles are the ones to show now.
    gs.editor_manager->set_active_shape(*component_class);
    if (edit.field_name.id == "shape"_key.id) {
      suppress_refresh_ = false; // another kind has other rows
      const shape_params from = shaped->shape().params();
      const shape_kind to = shape_kind_of(edit.new_value.get_as<key_t>("shape"_key, key_t{}));
      // Another kind keeps about the same size and place.
      if (from.kind != shape_kind::none && to != shape_kind::none) {
        edit_shape(gs, *selection, *component_class, from, converted_shape(from, to), "Change shape");
        return;
      }
    }
  }
  auto cmd = std::make_unique<set_field_command>(*selection, edit.field_name, edit.new_value, component_class);
  gs.editor_manager->execute(gs, std::move(cmd), kInspectorMergeId);
}

void inspector_window::on_field_dropped(
    context& gs, const wish::object_inspector::field_drop& drop, std::optional<key_t> component_class) {
  if (!gs.editor_manager || !gs.asset_manager)
    return;
  auto selection = inspected_selection(gs);
  if (!selection)
    return;
  auto* obj = resolve_object(gs, *selection);
  if (!obj)
    return;
  if (component_class && !obj->find_component(*component_class))
    return;

  // AssetWindow's drag_payload convention (spec/09_editor/DESIGN.md): "<asset
  // class>|<sandboxed path>", with an empty class for a browsable-but-not-
  // yet-assignable file type (no dynamic_ptr field to point at) -- a no-op
  // here rather than an error.
  auto sep = drop.payload.find('|');
  if (sep == std::string::npos || sep == 0)
    return;
  key_t asset_class{drop.payload.substr(0, sep)};
  std::string path = drop.payload.substr(sep + 1);
  if (path.empty())
    return;

  auto loaded = gs.asset_manager->load(path, asset_class);
  if (!loaded)
    return;

  dynamic new_value;
  new_value[drop.field_name] = std::static_pointer_cast<dynamic>(loaded);
  auto cmd = std::make_unique<set_field_command>(*selection, drop.field_name, std::move(new_value), component_class);
  gs.editor_manager->execute(gs, std::move(cmd));
}

void inspector_window::build_mesh_shader_rows(context& gs, const std::string& base_path, sprite_component& mesh,
    dynamic_ptr& section_children, int32_t& idx) {
  // Resolving rebuilds the slots for the current shader first.
  if (!gs.asset_manager || !mesh.resolved_shader(*gs.asset_manager))
    return;
  int32_t row = 0;
  if (auto* params = mesh.findField<dynamic_ptr>("shader_params"_key); params && *params) {
    (*params)->forEach([&](key_t slot, const field& f) {
      if (!f.is<std::vector<float>>())
        return;
      const auto* dn = f.findAttribute<DisplayName>();
      auto widget = stamp_widget(gs, "InputText"_key, base_path + ".shaderparam" + std::to_string(row++));
      (*widget)["label"_key] = (dn ? dn->name() : "#" + std::to_string(slot.id)) + " (param)";
      (*widget)["value"_key] = floats_to_text(f.get_as<std::vector<float>>());
      mesh_param_widgets_[wish_id_of(widget)] = mesh_shader_slot{"shader_params"_key, slot};
      (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{widget};
    });
  }
  if (auto* textures = mesh.findField<dynamic_ptr>("shader_textures"_key); textures && *textures) {
    (*textures)->forEach([&](key_t slot, const field& f) {
      if (!f.is<std::string>())
        return;
      const auto* dn = f.findAttribute<DisplayName>();
      auto widget = build_asset_slot(gs, base_path + ".shadertex" + std::to_string(row++),
          (dn ? dn->name() : "#" + std::to_string(slot.id)) + " (texture)", f.as<std::string>(), "Texture",
          section_children, idx, "TextureAsset");
      mesh_texture_widgets_[wish_id_of(widget)] = mesh_shader_slot{"shader_textures"_key, slot};
    });
  }
}

void inspector_window::commit_mesh_shader_slot(context& gs, const mesh_shader_slot& slot, const field& value) {
  auto selection = inspected_selection(gs);
  object* obj = selection ? resolve_object(gs, *selection) : nullptr;
  component* mesh = obj ? obj->find_component("SpriteComponent"_key) : nullptr;
  const auto* current = mesh ? mesh->findField<dynamic_ptr>(slot.nested_field) : nullptr;
  if (!current || !*current)
    return;
  // A copy, so undo keeps the old object intact.
  dynamic_ptr copy = (*current)->clone_ptr();
  static_cast<field_base&>((*copy)[slot.slot]) = static_cast<const field_base&>(value);
  dynamic fields;
  fields[slot.nested_field] = copy;
  gs.editor_manager->execute(
      gs, std::make_unique<set_field_command>(*selection, slot.nested_field, std::move(fields), "SpriteComponent"_key));
}

void inspector_window::on_asset_ref_dropped(context& gs, key_t widget_id, const dynamic& payload) {
  auto it = asset_ref_widgets_.find(widget_id);
  if (it == asset_ref_widgets_.end() || !gs.editor_manager || !gs.asset_manager)
    return;
  const asset_ref_binding binding = it->second;
  auto selection = inspected_selection(gs);
  auto* obj = selection ? resolve_object(gs, *selection) : nullptr;
  component* comp = obj ? obj->find_component(binding.component_class) : nullptr;
  if (!comp)
    return;

  // "<asset class>|<path>" drag payload; only a tile of the slot's kind fits.
  std::string raw = payload.as<std::string>("payload"_key);
  auto sep = raw.find('|');
  if (sep == std::string::npos)
    return;
  std::string path = raw.substr(sep + 1);
  // An atlas has no tile of its own: any of its images names it.
  if (binding.drag_class == "AtlasAsset" && raw.substr(0, sep) == "AtlasImage")
    path = path.substr(0, path.find('#'));
  else if (raw.substr(0, sep) != binding.drag_class)
    return;
  if (path.empty())
    return;
  // A file asset must be loadable now (an atlas image names "<atlas>#<name>"
  // and is resolved by the component itself).
  if (binding.drag_class != "AtlasImage" && binding.drag_class != "AtlasAsset") {
    try {
      if (!gs.asset_manager->load(path, key_t{binding.drag_class}))
        return;
    } catch (const std::runtime_error&) {
      return;
    }
  }

  const std::string old_value = comp->get_as<std::string>(binding.field_name, std::string{});
  if (binding.setter.empty()) {
    dynamic fields;
    fields[binding.field_name] = path;
    gs.editor_manager->execute(gs,
        std::make_unique<set_field_command>(*selection, binding.field_name, std::move(fields), binding.component_class));
    return;
  }
  dynamic np, op;
  np["name"_key] = path;
  op["name"_key] = old_value;
  const key_t setter{binding.setter};
  gs.editor_manager->execute(gs,
      std::make_unique<call_method_command>(
          *selection, setter, std::move(np), setter, std::move(op), binding.component_class));
}

void inspector_window::on_animation_combo_changed(context& gs, key_t widget_id, const dynamic& payload) {
  auto it = animation_combo_widgets_.find(widget_id);
  if (it == animation_combo_widgets_.end() || !gs.editor_manager)
    return;
  auto selection = inspected_selection(gs);
  if (!selection)
    return;

  // Combo's "changed" payload is {value: index, text: string} -- "text" is
  // the selected animation name directly, no index->name lookup needed on
  // this side (see animation_combo_widgets_'s doc comment).
  dynamic new_value;
  const std::string text = payload.as<std::string>("text"_key);
  if (it->second.field_name.id == "page"_key.id) {
    // Through set_page(), which also re-indexes the map.
    object* obj = resolve_object(gs, *selection);
    const key_t map_class = it->second.component_class.value_or("TilemapComponent"_key);
    auto* map = obj ? dynamic_cast<tilemap_component*>(obj->find_component(map_class)) : nullptr;
    if (!map)
      return;
    dynamic redo, undo;
    redo["name"_key] = text == "(default)" ? std::string{} : text;
    undo["name"_key] = map->page();
    gs.editor_manager->execute(gs, std::make_unique<call_method_command>(*selection, "set_page"_key, std::move(redo),
                                       "set_page"_key, std::move(undo), it->second.component_class));
    return;
  }
  new_value[it->second.field_name] = text == "(none)" ? std::string{} : text;
  auto cmd = std::make_unique<set_field_command>(
      *selection, it->second.field_name, std::move(new_value), it->second.component_class);
  gs.editor_manager->execute(gs, std::move(cmd));
}

void inspector_window::on_remove_component_clicked(context& gs, key_t widget_id) {
  auto it = remove_buttons_.find(widget_id);
  if (it == remove_buttons_.end() || !gs.editor_manager)
    return;
  auto selection = inspected_selection(gs);
  if (!selection)
    return;
  auto cmd = std::make_unique<remove_component_command>(*selection, it->second);
  gs.editor_manager->execute(gs, std::move(cmd));
}

void inspector_window::on_add_component_clicked(context& gs, key_t widget_id) {
  auto it = add_menu_items_.find(widget_id);
  if (it == add_menu_items_.end() || !gs.editor_manager)
    return;
  auto selection = inspected_selection(gs);
  if (!selection)
    return;
  auto* obj = resolve_object(gs, *selection);
  if (!obj || obj->find_component(it->second))
    return; // already attached
  gs.editor_manager->execute(gs, std::make_unique<add_component_command>(*selection, it->second));
}

void inspector_window::on_name_changed(context& gs, const dynamic& payload) {
  if (!gs.editor_manager)
    return;
  auto selection = inspected_selection(gs);
  if (!selection)
    return;
  auto* obj = resolve_object(gs, *selection);
  std::string name = payload.get_as<std::string>("value"_key, std::string{});
  if (!obj || obj->get_as<std::string>("name"_key, std::string{}) == name)
    return;
  dynamic new_value;
  new_value["name"_key] = name;
  gs.editor_manager->execute(gs, std::make_unique<set_field_command>(*selection, "name"_key, new_value, std::nullopt),
                             kInspectorMergeId);
}

void inspector_window::on_object_menu(context& gs, key_t widget_id) {
  if (!gs.editor_manager)
    return;
  auto selection = inspected_selection(gs);
  if (!selection)
    return;
  auto loc = locate_object(gs, *selection);
  if (!loc)
    return;
  if (widget_id == duplicate_id_) {
    auto cmd = std::make_unique<duplicate_object_command>(*selection, *loc);
    auto* raw = cmd.get();
    if (gs.editor_manager->execute(gs, std::move(cmd)) && raw->created_id().id)
      gs.editor_manager->select(object_ref{selection->scene_name, raw->created_id()});
  } else if (widget_id == delete_id_) {
    gs.editor_manager->execute(
        gs, std::make_unique<remove_object_command>(*selection, loc->layer_key, loc->parent_object, loc->own_key));
    gs.editor_manager->clear_selection();
  }
}

void inspector_window::on_event(key_t widget_id, key_t event_name, const dynamic& payload) {
  event_manager_ptr em;
  {
    auto sess = wish::context_wlock{*sync_ctx_};
    dispatch_scope scope{*sess};
    auto& gs = static_cast<context&>(*sess);
    em = gs.event_manager;

    if (widget_id == window_id_ && event_name == "closed"_key) {
      remove_internal_objects();
      return;
    }

    if (event_name == "toggled"_key) {
      // Collapse state is local UI state: remember it, no scene change.
      if (auto it = section_headers_.find(widget_id); it != section_headers_.end()) {
        if (payload.get_as<bool>("open"_key, true))
          collapsed_sections_.erase(it->second);
        else
          collapsed_sections_.insert(it->second);
        update_collapse_button();
      }
      return;
    }
    if (on_package_event(gs, widget_id, event_name, payload)) {
      // handled: linked packages
    } else if (event_name == "changed"_key && sprite_name_widgets_.count(widget_id)) {
      on_sprite_point_renamed(
          gs, sprite_name_widgets_.at(widget_id), payload.get_as<std::string>("value"_key, std::string{}));
    } else if (event_name == "changed"_key && sprite_point_widgets_.count(widget_id)) {
      const auto [point, own] = sprite_point_widgets_.at(widget_id);
      const auto v = payload.get_as<std::vector<float>>("value"_key, std::vector<float>{});
      if (v.size() == 2 && sprite_ && gs.editor_manager) {
        // Overriding an inherited point rebuilds the row: it gains its name
        // box and remove button.
        suppress_refresh_ = own;
        set_sprite_point(gs, point, {v[0], v[1]});
      }
    } else if (event_name == "clicked"_key && sprite_buttons_.count(widget_id)) {
      on_sprite_button(gs, sprite_buttons_.at(widget_id));
    } else if (widget_id == name_id_ && event_name == "changed"_key) {
      suppress_refresh_ = true;
      on_name_changed(gs, payload);
    } else if (widget_id == visible_id_ && event_name == "clicked"_key) {
      if (auto selection = inspected_selection(gs))
        if (const object* shown = resolve_object(gs, *selection)) {
          dynamic value;
          value["visible"_key] = !shown->visible();
          gs.editor_manager->execute(
              gs, std::make_unique<set_field_command>(*selection, "visible"_key, value, std::nullopt));
        }
    } else if (widget_id == lock_id_ && event_name == "clicked"_key) {
      if (locked_)
        locked_.reset();
      else
        locked_ = inspected_selection(gs);
      refresh_from_selection(gs);
    } else if (widget_id == collapse_id_ && event_name == "clicked"_key) {
      toggle_all_sections(gs);
    } else if (event_name == "clicked"_key && (widget_id == duplicate_id_ || widget_id == delete_id_)) {
      on_object_menu(gs, widget_id);
    } else if (event_name == "clicked"_key && center_pivot_button_id_.id != 0U
        && widget_id == center_pivot_button_id_) {
      on_center_pivot_clicked(gs);
    } else if (event_name == "clicked"_key && external_open_id_.id != 0U && widget_id == external_open_id_) {
      const auto file = asset_source_location(gs, external_open_asset_, std::string{});
      std::error_code ec;
      if (!std::filesystem::is_regular_file(file, ec))
        log_warning(kLogEditor, "no file on disk for " + external_open_asset_);
      else if (!wish::open_in_host_shell(file.string()))
        log_warning(kLogEditor, "the system could not open " + file.string());
    } else if (event_name == "clicked"_key && add_menu_items_.count(widget_id)) {
      on_add_component_clicked(gs, widget_id);
    } else if (event_name == "row_selected"_key || event_name == "row_activated"_key) {
      for (auto& sec : sections_)
        if (sec.inspector)
          sec.inspector->handle_row_event(widget_id, event_name, payload);
    } else if (event_name == "changed"_key) {
      bool handled = false;
      if (info_inspector_) {
        if (auto edit = info_inspector_->handle_changed(widget_id, payload)) {
          suppress_refresh_ = true;
          if (const auto name = lookup_registered_key_name(edit->field_name.id))
            on_asset_info_changed(gs, *name, edit->new_value.get_as<std::string>(edit->field_name, std::string{}));
          handled = true;
        }
      }
      for (auto& sec : script_sections_) {
        if (!sec.inspector)
          continue;
        if (auto edit = sec.inspector->handle_changed(widget_id, payload)) {
          // A copy: the commit may rebuild the sections.
          on_script_param_changed(gs, script_slot_section{sec}, *edit);
          handled = true;
          break;
        }
      }
      if (!handled && sprite_ && sprite_->inspector) {
        if (auto edit = sprite_->inspector->handle_changed(widget_id, payload)) {
          on_sprite_value_changed(gs, *edit);
          handled = true;
        }
      }
      if (!handled && asset_settings_ && asset_settings_->inspector) {
        if (auto edit = asset_settings_->inspector->handle_changed(widget_id, payload)) {
          suppress_refresh_ = true;
          on_asset_setting_changed(gs, *edit);
          handled = true;
        }
      }
      for (auto& sec : sections_) {
        if (handled)
          break;
        if (!sec.inspector)
          continue;
        if (auto edit = sec.inspector->handle_changed(widget_id, payload)) {
          suppress_refresh_ = true;
          on_field_changed(gs, *edit, sec.component_class);
          handled = true;
          break;
        }
      }
      if (!handled && effect_region_widgets_.count(widget_id))
        edit_asset_list(gs, effect_region_widgets_.at(widget_id),
            std::to_string(payload.get_as<int32_t>("value"_key, 0)));
      else if (!handled && animation_combo_widgets_.count(widget_id))
        on_animation_combo_changed(gs, widget_id, payload);
      else if (!handled && anchor_combo_id_.id != 0U && widget_id == anchor_combo_id_)
        on_anchor_preset_changed(gs, payload);
      else if (!handled && mesh_param_widgets_.count(widget_id)) {
        const mesh_shader_slot slot = mesh_param_widgets_.at(widget_id);
        auto selection = inspected_selection(gs);
        object* obj = selection ? resolve_object(gs, *selection) : nullptr;
        component* mesh = obj ? obj->find_component("SpriteComponent"_key) : nullptr;
        const auto* params = mesh ? mesh->findField<dynamic_ptr>(slot.nested_field) : nullptr;
        const auto* current = params && *params ? (*params)->findField<std::vector<float>>(slot.slot) : nullptr;
        if (current)
          commit_mesh_shader_slot(
              gs, slot, field{text_to_floats(payload.as<std::string>("value"_key), current->size())});
      }
    } else if (event_name == "dropped"_key) {
      bool handled = false;
      // An asset of a package the scene has not linked links it first, in
      // the same undo step (spec/36_asset_packages section 6.6).
      std::optional<drop_link_scope> link_scope;
      if (payload.get_as<std::string>("type"_key, std::string{}) == "GenieAsset") {
        const std::string raw = payload.get_as<std::string>("payload"_key, std::string{});
        const auto sep = raw.find('|');
        if (sep != std::string::npos)
          link_scope.emplace(gs, edited_scene(gs), raw.substr(sep + 1));
      }
      for (auto& sec : sections_) {
        if (!sec.inspector)
          continue;
        if (auto drop = sec.inspector->handle_dropped(widget_id, payload)) {
          on_field_dropped(gs, *drop, sec.component_class);
          handled = true;
          break;
        }
      }
      if (!handled && effect_texture_widgets_.count(widget_id) && asset_settings_) {
        const std::string raw = payload.as<std::string>("payload"_key);
        const auto sep = raw.find('|');
        if (sep != std::string::npos && raw.substr(0, sep) == "TextureAsset" && gs.editor_manager)
          if (auto cmd = make_effect_texture_command(
                  gs, asset_settings_->path, effect_texture_widgets_.at(widget_id), raw.substr(sep + 1)))
            gs.editor_manager->execute(gs, std::move(cmd));
        handled = true;
      }
      if (!handled && list_drop_widgets_.count(widget_id)) {
        const asset_list_binding binding = list_drop_widgets_.at(widget_id);
        const std::string raw = payload.as<std::string>("payload"_key);
        const auto sep = raw.find('|');
        if (sep != std::string::npos && raw.substr(0, sep) == asset_lists_[binding.list].drag_class &&
            sep + 1 < raw.size())
          edit_asset_list(gs, binding, raw.substr(sep + 1));
        handled = true;
      }
      if (!handled && mesh_texture_widgets_.count(widget_id)) {
        const std::string raw = payload.as<std::string>("payload"_key);
        const auto sep = raw.find('|');
        if (sep != std::string::npos && raw.substr(0, sep) == "TextureAsset" && sep + 1 < raw.size())
          commit_mesh_shader_slot(gs, mesh_texture_widgets_.at(widget_id), field{raw.substr(sep + 1)});
        handled = true;
      }
      if (!handled && asset_ref_widgets_.count(widget_id))
        on_asset_ref_dropped(gs, widget_id, payload);
      else if (!handled && object_ref_widgets_.count(widget_id))
        on_object_ref_dropped(gs, widget_id, payload);
    } else if (event_name == "clicked"_key && prefab_buttons_.count(widget_id)) {
      on_prefab_button(gs, prefab_buttons_.at(widget_id));
    } else if (event_name == "clicked"_key && import_buttons_.count(widget_id)) {
      on_import_button(gs, std::string{import_buttons_.at(widget_id)}); // the refresh clears the map
    } else if (event_name == "clicked"_key && prefab_component_items_.count(widget_id)) {
      const auto& [klass, action] = prefab_component_items_.at(widget_id);
      run_prefab_override_action(gs, action, klass, std::nullopt);
    } else if (event_name == "clicked"_key && prefab_field_menu_clicked(gs, widget_id)) {
      // handled: a field row's Revert / Apply to Prefab
    } else if (event_name == "clicked"_key && asset_open_buttons_.count(widget_id)) {
      const auto target = asset_open_buttons_.at(widget_id);
      if (gs.editor_manager)
        gs.editor_manager->select_asset(target.first, target.second);
    } else if (event_name == "clicked"_key && particle_preview_.count &&
        (widget_id.id == wish_id_of(particle_preview_.restart).id ||
            widget_id.id == wish_id_of(particle_preview_.pause).id)) {
      if (gs.editor_manager && widget_id.id == wish_id_of(particle_preview_.pause).id)
        gs.editor_manager->set_particle_preview_paused(!gs.editor_manager->particle_preview_paused());
      else if (gs.particle_manager)
        gs.particle_manager->restart_preview();
      refresh_particle_preview(gs);
    } else if (event_name == "clicked"_key && reset_exploration_buttons_.count(widget_id)) {
      if (auto selection = inspected_selection(gs))
        if (object* owner = resolve_object(gs, *selection))
          if (auto* map = dynamic_cast<vision_map_component*>(owner->find_component("VisionMapComponent"_key)))
            if (map->memory())
              map->memory()->clear();
    } else if (event_name == "clicked"_key && clear_buttons_.count(widget_id)) {
      const auto [component_class, field_name] = clear_buttons_.at(widget_id);
      if (gs.editor_manager)
        if (auto selection = inspected_selection(gs)) {
          dynamic fields;
          const field* proto = class_field_proto(component_class, field_name);
          if (proto && proto->is<key_t>())
            fields[field_name] = key_t{0U}; // an object reference
          else
            fields[field_name] = std::string{};
          gs.editor_manager->execute(
              gs, std::make_unique<set_field_command>(*selection, field_name, std::move(fields), component_class));
        }
    } else if (event_name == "clicked"_key && shape_buttons_.count(widget_id)) {
      on_shape_button(gs, widget_id);
    } else if (event_name == "clicked"_key && remove_buttons_.count(widget_id)) {
      on_remove_component_clicked(gs, widget_id);
    } else if (event_name == "clicked"_key && solo_widgets_.count(widget_id)) {
      // Debug view: run only slots 0..N; again to turn it off (DESIGN 5.6).
      const int32_t slot = solo_widgets_.at(widget_id);
      if (gs.editor_manager)
        gs.editor_manager->set_post_solo_slot(gs.editor_manager->post_solo_slot() == slot ? -1 : slot);
    } else if (event_name == "clicked"_key && list_button_widgets_.count(widget_id)) {
      edit_asset_list(gs, list_button_widgets_.at(widget_id), std::string{});
    }
  }
  // Lock released above -- safe to dispatch now (mirrors
  // hierarchy_window::on_event()'s own comment on why dispatching from
  // inside a render function would deadlock instead).
  if (em) {
    em->dispatch({"on_editor_scene_changed"_key, "on_editor_select_object"_key});
    suppress_refresh_ = false;
  }
}

// ── Linked packages (spec/36_asset_packages/DESIGN.md section 6.6) ───────────

void inspector_window::build_packages_rows(
    context& gs, key_t scene_name, const std::string& base_path, dynamic_ptr& section_children, size_t& idx) {
  if (!gs.package_manager || !gs.scene_manager)
    return;
  scene_ptr sc = gs.scene_manager->find(scene_name);
  if (!sc)
    return;
  const std::string scene_file = gs.editor_manager ? gs.editor_manager->scene_path(scene_name) : std::string{};
  const std::string own = scene_file.empty() ? std::string{} : gs.package_manager->find_package(scene_file);
  const std::string startup = gs.package_manager->startup_package();
  const auto linked = sc->packages();
  const auto names = gs.package_manager->package_names();

  auto add = [&](const wish::ui_element_ptr& w) { (*section_children)[idx++] = dynamic_ptr{w}; };
  auto title = stamp_widget(gs, "Label"_key, base_path + ".title");
  (*title)["text"_key] = std::string{"Packages"};
  (*title)["tooltip"_key] = std::string{
      "The packages this scene may use: its own, the startup package and the linked ones. The Assets panel "
      "shows their files; the build checks every asset the scene uses against them."};
  add(title);
  auto fixed_row = [&](const std::string& key, const std::string& name, const std::string& why) {
    auto label = stamp_widget(gs, "Label"_key, base_path + "." + key);
    (*label)["text"_key] = "  " + name + "  (" + why + ")";
    (*label)["text_color"_key] = std::string{"#8A909A"};
    add(label);
  };
  if (!own.empty())
    fixed_row("own", own, "this scene's package");
  else
    fixed_row("own", scene_file.empty() ? "not saved" : "in no package", "this scene");
  if (!startup.empty() && startup != own)
    fixed_row("startup", startup, "startup package");

  // The linked packages, as a list of drop slots like the camera's effects.
  int32_t slot_idx = static_cast<int32_t>(idx);
  auto package_slot = [&](const std::string& path, const std::string& caption, const std::string& current,
                          const std::vector<wish::ui_element_ptr>& actions, int32_t index) {
    auto slot = build_asset_slot(
        gs, path, caption, current, "Package", section_children, slot_idx, std::string{}, actions);
    (*slot)["tooltip"_key] = std::string{
        "Drag a package folder from the Assets panel and drop it here to link it. Packages that are not linked "
        "yet are listed with Packages set to All Packages."};
    package_drop_widgets_[wish_id_of(slot)] = index;
  };
  for (int32_t i = 0; i < static_cast<int32_t>(linked.size()); ++i) {
    const std::string& name = linked[static_cast<size_t>(i)];
    const std::string row_path = base_path + ".linked" + std::to_string(i);
    auto remove = stamp_widget(gs, "Button"_key, row_path + ".remove");
    (*remove)["label"_key] = std::string{};
    (*remove)["icon"_key] = wish_icon("delete");
    (*remove)["tooltip"_key] = "Unlink \"" + name + "\"";
    (*remove)["enabled"_key] = !read_only_;
    package_unlink_buttons_[wish_id_of(remove)] = name;
    const bool known = std::find(names.begin(), names.end(), name) != names.end();
    package_slot(row_path, "Package " + std::to_string(i + 1), name + (known ? "" : "  (unknown package)"),
        {remove}, i);
  }
  package_slot(base_path + ".add", "Add Package", std::string{}, {}, -1);
  idx = static_cast<size_t>(slot_idx);

  if (!pending_unlink_.empty()) {
    const auto users = objects_using_package(gs, scene_name, pending_unlink_);
    std::string list;
    for (size_t i = 0; i < users.size() && i < 8; ++i)
      list += (i ? ", " : "") + users[i];
    if (users.size() > 8)
      list += ", ...";
    auto warning = stamp_widget(gs, "Label"_key, base_path + ".unlink_warning");
    (*warning)["text"_key] = "\"" + pending_unlink_ + "\" is still used by: " + list +
        ". The build will fail until they stop using it.";
    (*warning)["wrap"_key] = true;
    add(warning);
    auto confirm = stamp_widget(gs, "Button"_key, base_path + ".unlink_confirm");
    (*confirm)["label"_key] = pending_replacement_.empty()
        ? "Unlink \"" + pending_unlink_ + "\" anyway"
        : "Replace with \"" + pending_replacement_ + "\" anyway";
    package_confirm_button_ = wish_id_of(confirm);
    add(confirm);
  }
}

void inspector_window::unlink_package(
    context& gs, key_t scene_name, const std::string& name, const std::string& replacement) {
  scene_ptr sc = gs.scene_manager ? gs.scene_manager->find(scene_name) : nullptr;
  if (!sc || !gs.editor_manager)
    return;
  std::vector<std::string> list = sc->packages();
  auto it = std::find(list.begin(), list.end(), name);
  if (it == list.end())
    return;
  if (replacement.empty())
    list.erase(it);
  else
    *it = replacement;
  gs.editor_manager->execute(gs, std::make_unique<set_scene_packages_command>(scene_name, std::move(list)));
}

void inspector_window::request_unlink_package(
    context& gs, key_t scene_name, const std::string& name, const std::string& replacement) {
  // Unlinking a package the scene still uses asks first (DESIGN 6.6).
  if (!objects_using_package(gs, scene_name, name).empty()) {
    pending_unlink_ = name;
    pending_replacement_ = replacement;
    refresh_from_selection(gs);
  } else {
    pending_unlink_.clear();
    pending_replacement_.clear();
    unlink_package(gs, scene_name, name, replacement);
  }
}

void inspector_window::on_package_dropped(context& gs, int32_t index, const std::string& package) {
  auto sk = gs.editor_manager ? gs.editor_manager->selected_scene() : std::nullopt;
  scene_ptr sc = sk && gs.scene_manager ? gs.scene_manager->find(*sk) : nullptr;
  if (!sc || read_only_ || !gs.package_manager)
    return;
  const auto linked = sc->packages();
  const std::string file = gs.editor_manager->scene_path(*sk);
  const std::string own = file.empty() ? std::string{} : gs.package_manager->find_package(file);
  const auto names = gs.package_manager->package_names();
  // Unknown, already visible or already linked packages are not linked again.
  if (std::find(names.begin(), names.end(), package) == names.end() || package == own ||
      package == gs.package_manager->startup_package() ||
      std::find(linked.begin(), linked.end(), package) != linked.end())
    return;
  if (index < 0)
    gs.editor_manager->execute(gs, set_scene_packages_command::link(gs, *sk, package));
  else if (static_cast<size_t>(index) < linked.size())
    request_unlink_package(gs, *sk, linked[static_cast<size_t>(index)], package);
}

bool inspector_window::on_package_event(context& gs, key_t widget_id, key_t event_name, const dynamic& payload) {
  if (!gs.editor_manager)
    return false;
  // "AssetPackage|<name>" drags (a package folder of the Assets panel) are
  // only meaningful on the package slots; every other drop target ignores them.
  if (event_name == "dropped"_key) {
    const std::string raw = payload.get_as<std::string>("payload"_key, std::string{});
    const bool is_package = raw.rfind("AssetPackage|", 0) == 0;
    auto it = package_drop_widgets_.find(widget_id);
    if (it != package_drop_widgets_.end() && is_package)
      on_package_dropped(gs, it->second, raw.substr(raw.find('|') + 1));
    return is_package || it != package_drop_widgets_.end();
  }
  if (event_name != "clicked"_key)
    return false;
  auto sk = gs.editor_manager->selected_scene();
  if (widget_id == package_confirm_button_ && package_confirm_button_.id != 0U) {
    if (sk && !pending_unlink_.empty())
      unlink_package(gs, *sk, pending_unlink_, pending_replacement_);
    pending_unlink_.clear();
    pending_replacement_.clear();
    return true;
  }
  auto it = package_unlink_buttons_.find(widget_id);
  if (it == package_unlink_buttons_.end())
    return false;
  if (sk)
    request_unlink_package(gs, *sk, it->second, std::string{});
  return true;
}

// ── Script slots (spec/23_scripting/DESIGN.md section 11) ────────────────────

namespace {

/// @brief What the Inspector edits for a parameter @p f with fixed choices:
///        the choice's index, as a Combo. (`object_inspector` has no Combo
///        for a string.) A value that is no longer a choice is shown as an
///        extra entry rather than as the first choice.
field choice_view(const field& f, const Enum& choices) {
  const auto& entries = choices.entries();
  Enum::table table;
  int32_t selected = -1;
  for (size_t i = 0; i < entries.size(); ++i) {
    const int32_t index = static_cast<int32_t>(i);
    table.emplace_back(entries[i].first, index);
    const bool match = f.is<std::string>() ? f.as<std::string>() == entries[i].first
                                           : f.get_as<int32_t>() == entries[i].second;
    if (match && selected < 0)
      selected = index;
  }
  if (selected < 0) {
    selected = static_cast<int32_t>(table.size());
    table.emplace_back(f.get_as<std::string>() + " (not an option)", selected);
  }
  field view{selected, attr<Enum>(std::move(table))};
  if (const auto* a = f.findAttribute<DisplayName>())
    view.addAttribute(attr<DisplayName>(*a));
  if (const auto* a = f.findAttribute<Description>())
    view.addAttribute(attr<Description>(*a));
  if (const auto* a = f.findAttribute<Order>())
    view.addAttribute(attr<Order>(*a));
  return view;
}

/// @brief The type and attributes of @p f as text, for make_view()'s
///        signature: a hot reload may change only the attributes.
std::string view_signature(const field& f) {
  std::ostringstream out;
  out << '|' << f.index();
  if (const auto* a = f.findAttribute<DisplayName>())
    out << "|name " << a->name();
  if (const auto* a = f.findAttribute<Description>())
    out << "|hint " << a->text();
  if (const auto* a = f.findAttribute<Order>())
    out << "|order " << a->priority();
  if (const auto* a = f.findAttribute<Range>())
    out << "|range " << a->min() << ' ' << a->max();
  if (const auto* a = f.findAttribute<Step>())
    out << "|step " << a->step();
  if (const auto* a = f.findAttribute<Enum>())
    for (const auto& [name, value] : a->entries())
      out << "|option " << name << ' ' << value;
  if (const auto* a = f.findAttribute<Multiline>())
    out << "|multiline " << a->lines();
  if (f.findAttribute<ColorField>())
    out << "|color";
  if (f.findAttribute<wish::Angle>())
    out << "|angle";
  return out.str();
}

} // namespace

void inspector_window::build_script_slots(context& gs, const std::string& base_path, script_component& comp,
                                          dynamic_ptr& section_children, int32_t& idx, dynamic_ptr& menu_items,
                                          int32_t& menu_idx) {
  const size_t list = asset_lists_.size();
  asset_lists_.push_back(asset_list{"ScriptComponent"_key, "slots"_key, "script"_key, "ScriptAsset",
      [](component& c) { return static_cast<script_component&>(c).clone_slots(); },
      [](dynamic& entry) {
        entry["class_name"_key] = std::string{};
        entry["params"_key] = dynamic_ptr{std::make_shared<dynamic>()};
      },
      [](dynamic&) {}});
  for (int32_t i = 0; i < comp.slot_count(); ++i) {
    auto slot = comp.slot(i);
    std::string slot_path = base_path + ".slot" + std::to_string(i);
    std::string script = slot->get_as<std::string>("script"_key);
    std::string class_name = slot->get_as<std::string>("class_name"_key);

    build_asset_list_row(gs, slot_path + ".script", slot_path, list, i, comp.slot_count(),
                         "Script " + std::to_string(i + 1), script, slot->get_as<bool>("enabled"_key, true), "Script",
                         section_children, idx);

    // The script's declared params (defaults from its schema, overlaid with
    // the slot's saved values), preceded by "class_name" when one is set or
    // needed; one table per category, the parameters without one first.
    // Nothing to show: no table, so list rows stay together.
    std::string error;
    dynamic_ptr schema;
    if (!script.empty() && gs.script_manager && gs.script_manager->runtime())
      schema = gs.script_manager->runtime()->param_schema(script, class_name, &error);
    const auto* saved = slot->findField<dynamic_ptr>("params"_key);
    using named_fields = std::vector<std::pair<std::string, field>>;
    named_fields fields;
    std::vector<std::tuple<int32_t, std::string, named_fields>> categories; // (first parameter's order, name, fields)
    if (!class_name.empty() || !error.empty())
      fields.emplace_back("class_name",
          field{class_name, attr<DisplayName>("Class"), attr<Order>(-1),
                attr<Description>("Behaviour subclass to run; empty = the script's only Behaviour subclass.")});
    if (schema) {
      schema->forEach([&](key_t k, const field& f) {
        if (k.id == "__kind"_key.id || k.id == dynamic::CLASS || k.id == dynamic::NAMESPACE)
          return;
        if (f.findAttribute<Hidden>())
          return;
        field value = f;
        if (saved && *saved) {
          if (const field* v = (*saved)->findField(k); v && v->index() == f.index())
            static_cast<field_base&>(value) = static_cast<const field_base&>(*v);
        }
        if (const auto* choices = f.findAttribute<Enum>())
          value = choice_view(value, *choices);
        named_fields* group = &fields;
        if (const auto* category = f.findAttribute<Category>()) {
          const auto* order = f.findAttribute<Order>();
          const int32_t priority = order ? order->priority() : 0;
          auto it = std::find_if(categories.begin(), categories.end(),
              [&](const auto& c) { return std::get<1>(c) == category->name(); });
          if (it == categories.end())
            it = categories.insert(categories.end(), {priority, category->name(), {}});
          std::get<0>(*it) = std::min(std::get<0>(*it), priority);
          group = &std::get<2>(*it);
        }
        group->emplace_back(lookup_registered_key_name(k.id).value_or("#" + std::to_string(k.id)), std::move(value));
      });
    }
    auto build_table = [&](const std::string& path, const named_fields& shown) {
      std::string signature = "ScriptParamsView_" + script;
      for (const auto& [name, f] : shown)
        signature += "|" + name + view_signature(f);
      auto oi = stamp_object_inspector(gs, path);
      oi->set_target(gs, make_view(signature, shown));
      script_sections_.push_back(script_slot_section{i, oi, schema});
      return oi;
    };
    if (!fields.empty())
      (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{build_table(slot_path + ".params", fields)};
    std::sort(categories.begin(), categories.end(),
        [](const auto& a, const auto& b) { return std::get<0>(a) < std::get<0>(b); });
    for (size_t c = 0; c < categories.size(); ++c) {
      const auto& [order, name, shown] = categories[c];
      const std::string path = slot_path + ".category" + std::to_string(c);
      const key_t collapse_key{"ScriptParams|" + script + "|" + name};
      auto header = stamp_widget(gs, "CollapsingHeader"_key, path);
      (*header)["label"_key] = name;
      (*header)["open"_key] = !collapsed_sections_.count(collapse_key);
      section_headers_[wish_id_of(header)] = collapse_key;
      auto children = dynamic_ptr{key_t{0U}, {}};
      (*children)[size_t{0}] = dynamic_ptr{build_table(path + ".params", shown)};
      (*header)["children"_key] = children;
      (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{header};
    }

    // Compile errors and faults, inline (DESIGN 8.4).
    std::string problem = error;
    if (problem.empty() && gs.script_manager && gs.script_manager->runtime() && gs.editor_manager) {
      auto selection = inspected_selection(gs);
      for (const auto& st : gs.script_manager->runtime()->status())
        if (selection && st.object_id == selection->object_id.id && st.slot == i && !st.error.empty())
          problem = st.state + ": " + st.error;
    }
    if (!problem.empty()) {
      auto label = stamp_widget(gs, "Label"_key, slot_path + ".error");
      (*label)["text"_key] = problem;
      (*label)["wrap"_key] = true;
      (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{label};
    }
  }
  build_asset_list_add(gs, base_path + ".slot_add", list, "Script", section_children, idx);
}

void inspector_window::commit_script_slots(context& gs, const std::function<void(dynamic& slots)>& mutate) {
  if (!gs.editor_manager)
    return;
  auto selection = inspected_selection(gs);
  auto* obj = selection ? resolve_object(gs, *selection) : nullptr;
  auto* comp = obj ? dynamic_cast<script_component*>(obj->find_component("ScriptComponent"_key)) : nullptr;
  if (!comp)
    return;
  dynamic_ptr slots = comp->clone_slots();
  mutate(*slots);
  dynamic fields;
  fields["slots"_key] = slots;
  gs.editor_manager->execute(
      gs, std::make_unique<set_field_command>(*selection, "slots"_key, std::move(fields), "ScriptComponent"_key));
}

void inspector_window::on_script_param_changed(context& gs, const script_slot_section& section,
                                               const wish::object_inspector::field_edit& edit) {
  const field* value = edit.new_value.findField(edit.field_name);
  if (!value)
    return;
  field copy = *value;
  // A choice arrives as its label: save the parameter's own value.
  const field* declared = section.schema ? section.schema->findField(edit.field_name) : nullptr;
  if (const auto* choices = declared ? declared->findAttribute<Enum>() : nullptr) {
    const std::string label = value->get_as<std::string>();
    const auto& entries = choices->entries();
    auto it = std::find_if(entries.begin(), entries.end(), [&](const auto& e) { return e.first == label; });
    if (it == entries.end())
      return; // the "(not an option)" entry: keep the saved value
    copy = declared->is<std::string>() ? field{it->first} : field{it->second};
  }
  commit_script_slots(gs, [&](dynamic& slots) {
    auto* s = slots.findField<dynamic_ptr>(key_t{std::to_string(section.slot)});
    if (!s || !*s)
      return;
    if (edit.field_name.id == "class_name"_key.id) {
      (**s)[edit.field_name] = copy;
      return;
    }
    auto& params = (*s)->as<dynamic_ptr>("params"_key);
    if (!params)
      params = dynamic_ptr{std::make_shared<dynamic>()};
    (*params)[edit.field_name] = copy;
  });
}

// ── Camera effect slots (spec/34_post_processing/DESIGN.md section 5.6) ──────

void inspector_window::build_post_effect_slots(context& gs, const std::string& base_path, camera_component& cam,
                                               dynamic_ptr& section_children, int32_t& idx, dynamic_ptr& menu_items,
                                               int32_t& menu_idx) {
  // Another effect's parameter names do not carry over.
  auto clear_overrides = [](dynamic& entry) {
    entry["params"_key] = dynamic_ptr{std::make_shared<dynamic>()};
    entry["textures"_key] = dynamic_ptr{std::make_shared<dynamic>()};
  };
  const size_t list = asset_lists_.size();
  asset_lists_.push_back(asset_list{"CameraComponent"_key, "post_effects"_key, "effect"_key, "PostEffectAsset",
      [](component& c) { return static_cast<camera_component&>(c).clone_effects(); },
      [clear_overrides](dynamic& entry) {
        entry["weight"_key] = 1.0f;
        clear_overrides(entry);
      },
      clear_overrides});
  const int32_t count = cam.effect_count();
  for (int32_t i = 0; i < count; ++i) {
    const std::string slot_path = base_path + ".effect" + std::to_string(i);
    const post::slot_state state = cam.effect_state(i, nullptr);
    build_asset_list_row(gs, slot_path + ".asset", slot_path, list, i, count, "Effect " + std::to_string(i + 1),
                         state.effect, state.enabled, "Effect", section_children, idx);
    // Where on screen the effect shows (spec/52_visibility 3.7).
    auto region = build_combo_row(gs, slot_path + ".region", "Region", "All\nVisible\nHidden\nRemembered\nUnexplored",
        static_cast<int32_t>(state.region), section_children, idx);
    effect_region_widgets_[wish_id_of(region)] = asset_list_binding{list, i, "region"};

    auto solo = stamp_widget(gs, "MenuItem"_key, base_path + ".menu.effect" + std::to_string(i) + "_solo");
    (*solo)["label"_key] = "Solo Up To Effect " + std::to_string(i + 1);
    (*solo)["icon"_key] = wish_icon("visibility");
    (*solo)["order"_key] = menu_idx;
    solo_widgets_[wish_id_of(solo)] = i;
    (*menu_items)[static_cast<size_t>(menu_idx++)] = dynamic_ptr{solo};
  }
  build_asset_list_add(gs, base_path + ".effect_add", list, "Effect", section_children, idx);
}

// ── Asset lists (script slots, camera effects) ───────────────────────────────

void inspector_window::build_asset_list_row(context& gs, const std::string& field_path, const std::string& row_path,
    size_t list, int32_t index, int32_t count, const std::string& caption, const std::string& current, bool enabled,
    const std::string& kind, dynamic_ptr& section_children, int32_t& idx) {
  std::vector<wish::ui_element_ptr> actions;
  auto action_button = [&](const char* action, const char* icon, const std::string& tip, bool possible) {
    auto button = stamp_widget(gs, "Button"_key, row_path + "." + action);
    (*button)["label"_key] = std::string{};
    (*button)["icon"_key] = wish_icon(icon);
    (*button)["tooltip"_key] = tip;
    (*button)["enabled"_key] = possible;
    list_button_widgets_[wish_id_of(button)] = asset_list_binding{list, index, action};
    actions.push_back(button);
  };
  action_button("toggle", enabled ? "visibility" : "visibility_off", (enabled ? "Disable " : "Enable ") + kind, true);
  action_button("up", "arrow_up", "Move up", index > 0);
  action_button("down", "arrow_down", "Move down", index + 1 < count);
  action_button("remove", "delete", "Remove " + kind, true);
  auto drop = build_asset_slot(gs, field_path, caption, current, kind, section_children, idx,
                               current.empty() ? std::string{} : asset_lists_[list].drag_class, actions);
  list_drop_widgets_[wish_id_of(drop)] = asset_list_binding{list, index, {}};
}

void inspector_window::build_asset_list_add(context& gs, const std::string& field_path, size_t list,
    const std::string& kind, dynamic_ptr& section_children, int32_t& idx) {
  auto add = build_asset_slot(gs, field_path, "Add " + kind, std::string{}, kind, section_children, idx);
  list_drop_widgets_[wish_id_of(add)] = asset_list_binding{list, -1, {}};
}

void inspector_window::edit_asset_list(context& gs, const asset_list_binding& binding, const std::string& path) {
  if (!gs.editor_manager)
    return;
  const asset_list& list = asset_lists_[binding.list];
  auto selection = inspected_selection(gs);
  auto* obj = selection ? resolve_object(gs, *selection) : nullptr;
  component* comp = obj ? obj->find_component(list.component_class) : nullptr;
  if (!comp)
    return;

  dynamic_ptr entries = list.clone(*comp);
  auto key = [](int32_t i) { return key_t{std::to_string(i)}; };
  auto at = [&](int32_t i) {
    const auto* e = entries->findField<dynamic_ptr>(key(i));
    return e ? *e : dynamic_ptr{nullptr};
  };
  int32_t count = 0;
  while (at(count))
    ++count;

  const int32_t i = binding.index;
  if (i >= count)
    return;
  if (i < 0) {
    auto entry = std::make_shared<dynamic>();
    (*entry)[list.path_key] = path;
    (*entry)["enabled"_key] = true;
    list.init(*entry);
    (*entries)[key(count)] = dynamic_ptr{entry};
  } else if (binding.action.empty()) {
    dynamic_ptr entry = at(i);
    (*entry)[list.path_key] = path;
    list.replaced(*entry);
  } else if (binding.action == "region") {
    dynamic_ptr entry = at(i);
    (*entry)["region"_key] = std::clamp(std::atoi(path.c_str()), 0, 4);
  } else if (binding.action == "toggle") {
    dynamic_ptr entry = at(i);
    (*entry)["enabled"_key] = !entry->get_as<bool>("enabled"_key, true);
  } else if (binding.action == "remove") {
    for (int32_t j = i; j + 1 < count; ++j)
      (*entries)[key(j)] = at(j + 1);
    (*entries)[key(count - 1)] = dynamic_ptr{nullptr};
  } else {
    const int32_t j = binding.action == "up" ? i - 1 : i + 1;
    if (j < 0 || j >= count)
      return;
    dynamic_ptr moving = at(i);
    (*entries)[key(i)] = at(j);
    (*entries)[key(j)] = moving;
  }

  dynamic fields;
  fields[list.field_name] = entries;
  gs.editor_manager->execute(gs,
      std::make_unique<set_field_command>(*selection, list.field_name, std::move(fields), list.component_class));
}

// ── Selected asset settings (spec/09_editor/DESIGN.md "Asset settings") ──────

void inspector_window::build_effect_asset_section(
    context& gs, const std::string& path, dynamic_ptr& section_children, int32_t& idx) {
  const std::string base_path = internal_root_key_ + ".vbox.sections.effect";
  auto note = [&](const std::string& key, const std::string& text) {
    auto label = stamp_widget(gs, "Label"_key, base_path + "." + key);
    (*label)["text"_key] = text;
    (*label)["wrap"_key] = true;
    (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{label};
  };
  // Loaded off-thread: rebuild when done (a preset also needs its base).
  auto load = [&](const std::string& p) {
    return gs.asset_manager->load(p, "PostEffectAsset"_key,
        [em = gs.editor_manager, path](const asset_ptr&, bool) { em->notify_asset_loaded("PostEffectAsset", path); });
  };
  std::shared_ptr<const post::effect_definition> def;
  try {
    asset_ptr a = load(path);
    if (auto* fx = dynamic_cast<post_effect_asset*>(a.get()); fx && fx->state() == "loaded"_key) {
      if (fx->is_preset())
        load(fx->base_path());
      def = fx->resolved_definition(*gs.asset_manager);
    }
  } catch (const std::exception&) {
  }
  if (!def) {
    note("pending", "Loading or invalid effect.");
    return;
  }

  std::vector<std::pair<std::string, field>> fields;
  std::string signature = "PostEffectView_" + def->display_name;
  const post::slot_state no_overrides;
  for (size_t p = 0; p < def->params.size(); ++p) {
    const post::param_def& param = def->params[p];
    const std::array<float, 4> value = post::effective_param(*def, p, no_overrides);
    signature += "_" + param.name + std::to_string(param.components) + param.kind;
    field f{0.0f};
    if (param.components == 1 && param.kind == "Enum" && !param.options.empty()) {
      Enum::table table;
      for (size_t o = 0; o < param.options.size(); ++o)
        table.push_back({param.options[o], static_cast<int32_t>(o)});
      f = field{static_cast<int32_t>(std::lround(value[0])), attr<Enum>(table)};
    } else if (param.components == 1 && param.kind == "Bool") {
      f = field{value[0] > 0.5f};
    } else if (param.components == 1) {
      f = field{value[0]};
      if (param.has_range)
        f.addAttribute(attr<Range>(param.min, param.max));
    } else {
      f = field{std::vector<float>(value.begin(), value.begin() + param.components)};
      if (param.kind == "Color" && param.components >= 3)
        f.addAttribute(attr<ColorField>());
    }
    f.addAttribute(attr<DisplayName>(param.display_name));
    f.addAttribute(attr<Description>(param.description));
    fields.emplace_back(param.name, std::move(f));
  }

  auto header = stamp_widget(gs, "CollapsingHeader"_key, base_path);
  (*header)["label"_key] = def->display_name + " Parameters";
  (*header)["icon"_key] = genie_icon("shader");
  (*header)["open"_key] = true;
  auto children = dynamic_ptr{key_t{0U}, {}};
  int32_t ci = 0;
  auto oi = stamp_object_inspector(gs, base_path + ".fields");
  oi->set_target(gs, make_view(signature, fields));
  (*children)[static_cast<size_t>(ci++)] = dynamic_ptr{oi};
  asset_settings_ = asset_settings_section{path, "postfx", oi};
  share_property_table(*oi, "PostEffectAsset"_key);
  for (size_t t = 0; t < def->textures.size(); ++t) {
    const post::texture_def& tex = def->textures[t];
    auto slot = build_asset_slot(
        gs, base_path + ".texture" + std::to_string(t), tex.display_name.empty() ? tex.name : tex.display_name,
        tex.default_path, "texture", children, ci);
    if (!tex.description.empty())
      (*slot)["tooltip"_key] = tex.description;
    effect_texture_widgets_[wish_id_of(slot)] = tex.name;
  }
  property_rows_.reset();
  (*header)["children"_key] = children;
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{header};
}

void inspector_window::build_meta_settings_section(
    context& gs, const std::string& path, dynamic_ptr& section_children, int32_t& idx) {
  const asset_files files = find_asset_files(gs, path);
  auto meta = files.meta.empty() ? std::nullopt : read_json_file(files.meta);
  if (!meta)
    return;
  const std::string toolchain = meta->value("toolchain", std::string{});
  std::vector<std::pair<std::string, field>> fields;
  if (toolchain == "texture_atlas") {
    fields.emplace_back("filter",
        field{static_cast<int32_t>(
                  texture_filter_named(meta->value("filter", std::string{"linear"})).value_or(texture_filter::Linear)),
            attr<DisplayName>("Filter"),
            attr<Description>("How the images are sampled where the project, the layer and the component leave it to "
                              "the atlas."),
            attr<Enum>(Enum::table{{"Linear", static_cast<int32_t>(texture_filter::Linear)},
                {"Nearest", static_cast<int32_t>(texture_filter::Nearest)},
                {"PixelArt", static_cast<int32_t>(texture_filter::PixelArt)}})});
    fields.emplace_back("padding", field{int32_t{meta->value("padding", 1)}, attr<DisplayName>("Padding")});
    fields.emplace_back("mipmaps",
        field{int32_t{meta->value("mipmaps", 0)}, attr<DisplayName>("Mipmaps"),
            attr<Range>(0.0, double{kMaxMipLevels}),
            attr<Description>("Halved sizes used where the images are drawn smaller than they are, such as far "
                              "ground in perspective. Each one doubles the padding needed (3: 8 pixels).")});
    const int32_t square = meta->value("page_size", 4096);
    fields.emplace_back(
        "page_width", field{int32_t{meta->value("page_width", square)}, attr<DisplayName>("Max Page Width")});
    fields.emplace_back(
        "page_height", field{int32_t{meta->value("page_height", square)}, attr<DisplayName>("Max Page Height")});
  } else if (toolchain == "shader" && meta->contains("shader_params")) {
    for (const auto& p : (*meta)["shader_params"]) {
      const std::string name = p.value("name", std::string{});
      std::vector<float> value = p.value("default_value", std::vector<float>{});
      value.resize(static_cast<size_t>(std::max(1, p.value("component_count", 1))), 0.0f);
      field f = value.size() == 1 ? field{value[0]} : field{value};
      f.addAttribute(attr<DisplayName>(p.value("display_name", name)));
      f.addAttribute(attr<Description>(p.value("description", std::string{})));
      fields.emplace_back(name, std::move(f));
    }
  }
  if (fields.empty())
    return;
  std::string signature = "AssetSettingsView_" + toolchain;
  for (const auto& [name, f] : fields)
    signature += "_" + name + std::to_string(f.index());

  const std::string base_path = internal_root_key_ + ".vbox.sections.settings";
  auto header = stamp_widget(gs, "CollapsingHeader"_key, base_path);
  (*header)["label"_key] = std::string{"Settings"};
  (*header)["icon"_key] = wish_icon("file");
  (*header)["open"_key] = true;
  auto oi = stamp_object_inspector(gs, base_path + ".fields");
  oi->set_target(gs, make_view(signature, fields));
  auto children = dynamic_ptr{key_t{0U}, {}};
  (*children)[size_t{0}] = dynamic_ptr{oi};
  (*header)["children"_key] = children;
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{header};
  asset_settings_ = asset_settings_section{path, toolchain, oi};
}

void inspector_window::build_asset_preview_section(
    context& gs, const std::string& path, dynamic_ptr& section_children, int32_t& idx) {
  auto view = stamp_widget(gs, "AssetPreview"_key, internal_root_key_ + ".vbox.sections.preview.view");
  (*view)["asset"_key] = path;
  add_preview_section(view, gs, "shader", section_children, idx);
}

void inspector_window::add_preview_section(const wish::ui_element_ptr& view, context& gs, const char* icon,
    dynamic_ptr& section_children, int32_t& idx) {
  auto header = stamp_widget(gs, "CollapsingHeader"_key, internal_root_key_ + ".vbox.sections.preview");
  (*header)["label"_key] = std::string{"Preview"};
  (*header)["icon"_key] = genie_icon(icon);
  (*header)["open"_key] = !collapsed_sections_.count("AssetPreview"_key);
  section_headers_[wish_id_of(header)] = "AssetPreview"_key;
  auto children = dynamic_ptr{key_t{0U}, {}};
  (*children)[size_t{0}] = dynamic_ptr{view};
  (*header)["children"_key] = children;
  header->refresh_children_order();
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{header};
}

void inspector_window::build_file_preview_section(
    context& gs, const std::string& path, dynamic_ptr& section_children, int32_t& idx) {
  if (path.find('#') != std::string::npos)
    return; // part of a file
  const std::string view_path = internal_root_key_ + ".vbox.sections.preview.view";
  const auto note = [&](const std::string& text) {
    auto label = stamp_widget(gs, "Label"_key, view_path);
    (*label)["text"_key] = text;
    (*label)["wrap"_key] = true;
    return label;
  };
  const auto element = [&](key_t klass) {
    auto view = stamp_widget(gs, klass, view_path);
    (*view)["asset"_key] = path;
    return view;
  };
  std::error_code ec;
  const std::filesystem::path file = gs.resource_dir / path;
  wish::ui_element_ptr view;
  const char* icon = "scene";
  switch (file_preview_of(file)) {
    case file_preview::none:
      return;
    case file_preview::font:
      view = element("FontPreview"_key);
      icon = "font";
      break;
    case file_preview::audio:
      view = element("AudioPreview"_key);
      icon = "audio_source";
      break;
    case file_preview::video:
      view = element("VideoPreview"_key);
      icon = "video";
      break;
    case file_preview::world:
      view = element("WorldPreview"_key);
      break;
    case file_preview::strings:
      view = element("StringTableEditor"_key);
      icon = "font";
      break;
    case file_preview::input_map:
      if (const std::string json = input_map_json_file(gs, path); !json.empty())
        view = text_preview(gs, json, view_path);
      else
        view = note("This input map cannot be read. Bake it again.");
      icon = "script";
      break;
    case file_preview::text:
      view = std::filesystem::file_size(file, ec) > kMaxTextPreviewBytes
          ? note("This file is too large to show here.")
          : text_preview(gs, path, view_path);
      icon = "script";
      break;
    case file_preview::thumbnail: {
      const std::string thumbnail = path + ".thumbnail.png";
      if (std::filesystem::exists(gs.resource_dir / thumbnail, ec)) {
        view = stamp_widget(gs, "Image"_key, view_path);
        (*view)["src"_key] = thumbnail;
        const auto side = static_cast<int32_t>(ui_px(kThumbnailPreviewSize));
        (*view)["width"_key] = side;
        (*view)["height"_key] = side;
      } else {
        asset_window::request_thumbnail(gs, path);
        awaited_thumbnail_ = thumbnail;
        view = note("No thumbnail yet.");
      }
      if (path.ends_with(".prefab"))
        icon = "prefab";
      break;
    }
  }
  add_preview_section(view, gs, icon, section_children, idx);
}

std::string inspector_window::input_map_json_file(context& gs, const std::string& path) {
  // The TextEditor shows a sandbox file, so the decoded JSON is written to
  // one, under the editor's own folder (hidden from the Assets panel).
  const std::string out_path = std::string(kGenieIconDir) + "/decoded/" + path + ".json";
  const auto read = [](const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return std::string{std::istreambuf_iterator<char>(in), {}};
  };
  std::string json;
  try {
    const std::string bytes = read(gs.resource_dir / path);
    json = baked::input_maps_to_json(
        baked::decode_input_maps(reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()));
  } catch (const std::exception& e) {
    log_error(kLogEditor, "cannot preview " + path + ": " + e.what());
    return {};
  }
  const std::filesystem::path out_file = gs.resource_dir / out_path;
  // Unchanged content is left alone: a newer file time reloads the editor.
  if (read(out_file) != json) {
    std::error_code ec;
    std::filesystem::create_directories(out_file.parent_path(), ec);
    std::ofstream out(out_file, std::ios::binary);
    out << json;
    if (!out)
      return {};
  }
  return out_path;
}

wish::ui_element_ptr inspector_window::text_preview(
    context& gs, const std::string& path, const std::string& widget_path) {
  std::error_code ec;
  const auto time = std::filesystem::last_write_time(gs.resource_dir / path, ec);
  text_preview_state& shown = text_preview_;
  // The editor reads a file when its path changes; a file written meanwhile
  // needs a new one.
  if (!shown.editor || (shown.path == path && shown.time != time)) {
    shown.editor = stamp_widget(gs, "TextEditor"_key, widget_path);
    (*shown.editor)["read_only"_key] = true;
    (*shown.editor)["font_path"_key] = std::string{"res/fonts/mono.ttf"};
    (*shown.editor)["font_size"_key] = ui_px(kTextPreviewFontSize);
    (*shown.editor)["height"_key] = static_cast<int32_t>(ui_px(kTextPreviewHeight));
  } else {
    const key_t id = wish_id_of(shown.editor);
    ctx().put_object(id, shown.editor);
    dynamic_widget_ids_.push_back(id);
    gs.ui_objects[widget_path] = shown.editor;
    dynamic_widget_paths_.push_back(widget_path);
  }
  shown.path = path;
  shown.time = time;
  (*shown.editor)["file_path"_key] = path;
  (*shown.editor)["language"_key] = text_language(path);
  return shown.editor;
}

void inspector_window::bind_asset_preview_rows(context& gs, const std::string& path) {
  std::vector<asset_preview::parameter_row> rows;
  if (asset_settings_ && asset_settings_->path == path && asset_settings_->inspector) {
    // ObjectInspector -> table -> rows -> [name, value widget]; which field
    // a widget edits is what handle_changed() tells of an event from it.
    const std::function<void(const dynamic_ptr&)> visit = [&](const dynamic_ptr& element) {
      const auto* id = element->findField<key_t>("__wish_id"_key);
      const field* value = element->findField("value"_key);
      if (id && value) {
        dynamic payload;
        payload["value"_key] = *value;
        payload["text"_key] = std::string{};
        if (const auto edit = asset_settings_->inspector->handle_changed(*id, payload))
          if (const auto name = lookup_registered_key_name(edit->field_name.id))
            rows.push_back({*name, std::shared_ptr<dynamic>(element)});
      }
      if (const auto* children = element->findField<dynamic_ptr>("children"_key); children && *children)
        (*children)->forEach([&](key_t, const field& f) {
          if (f.is<dynamic_ptr>() && f.as<dynamic_ptr>())
            visit(f.as<dynamic_ptr>());
        });
    };
    visit(dynamic_ptr{asset_settings_->inspector});
  }
  asset_preview_of(gs).set_asset(path, std::move(rows));
}

void inspector_window::on_asset_setting_changed(context& gs, const wish::object_inspector::field_edit& edit) {
  const field* value = edit.new_value.findField(edit.field_name);
  if (!value || !asset_settings_ || !gs.editor_manager)
    return;
  const std::string name = lookup_registered_key_name(edit.field_name.id).value_or(std::string{});
  std::vector<float> v;
  if (value->is<std::vector<float>>())
    v = value->as<std::vector<float>>();
  else if (value->is<bool>())
    v = {value->as<bool>() ? 1.0f : 0.0f};
  else if (value->is<int32_t>())
    v = {static_cast<float>(value->as<int32_t>())};
  else if (value->is<float>())
    v = {value->as<float>()};
  if (v.empty())
    return;

  std::unique_ptr<editor_command> cmd;
  if (asset_settings_->toolchain == "postfx") {
    cmd = make_effect_param_command(gs, asset_settings_->path, name, v);
  } else if (asset_settings_->toolchain == "shader") {
    cmd = make_meta_setting_command(gs, asset_settings_->path, name, v, /*shader_param=*/true);
  } else {
    const int32_t i = static_cast<int32_t>(v[0]);
    nlohmann::ordered_json json = i;
    if (name == "filter")
      json = i == static_cast<int32_t>(texture_filter::Nearest) ? "nearest"
          : i == static_cast<int32_t>(texture_filter::PixelArt) ? "pixel_art"
                                                               : "linear";
    cmd = make_meta_setting_command(gs, asset_settings_->path, name, json);
  }
  if (cmd)
    gs.editor_manager->execute(gs, std::move(cmd), kInspectorMergeId);
}

// ── Selected atlas image (spec/27_sprite_sorting/DESIGN.md section 3.8) ─────

wish::ui_element_ptr inspector_window::build_sprite_points(context& gs, const std::string& base_path,
    const atlas_image_entry& entry, const nlohmann::ordered_json& meta, const std::string& image) {
  const std::string table_path = base_path + ".points";
  auto table = stamp_widget(gs, "Table"_key, table_path);
  (*table)["columns"_key] = int32_t{3};
  (*table)["headers"_key] = false;
  (*table)["flags"_key] = int32_t{64 | 1 | (3 << 13)}; // RowBg | Resizable | SizingStretchProp
  auto table_children = dynamic_ptr{key_t{0U}, {}};
  size_t tc = 0;
  // Name and value in object_inspector's proportions, then the remove button.
  for (auto [key, width] : {std::pair{"col_name", 0.4f}, std::pair{"col_value", 0.6f}, std::pair{"col_remove", 24.0f}}) {
    auto col = stamp_widget(gs, "TableColumn"_key, table_path + "." + key);
    (*col)["label"_key] = std::string{key};
    (*col)["flags"_key] = int32_t{width > 1.0f ? 16 : 8}; // WidthFixed : WidthStretch
    (*col)["init_width"_key] = width > 1.0f ? ui_px(width) : width;
    (*table_children)[tc++] = dynamic_ptr{col};
  }

  const vec2 size = entry.pixel_size;
  for (size_t i = 0; i < entry.points.size(); ++i) {
    const atlas_point& p = entry.points[i];
    // Only the image's own points can be renamed or removed.
    const bool own = sprite_meta::has_pivot(meta, image, p.name);
    const std::string row_path = base_path + ".point" + std::to_string(i);
    auto row = stamp_widget(gs, "TableRow"_key, row_path);
    auto cells = dynamic_ptr{key_t{0U}, {}};

    auto name = stamp_widget(gs, own && !read_only_ ? "InputText"_key : "Label"_key, row_path + ".name");
    if (own && !read_only_) {
      (*name)["label"_key] = std::string{"##name"};
      (*name)["value"_key] = p.name;
      (*name)["flags"_key] = int32_t{64}; // EnterReturnsTrue
      (*name)["width"_key] = -1.0f;
      (*name)["tooltip"_key] = std::string{"Named pivot of this image (press Enter to rename)"};
      sprite_name_widgets_[wish_id_of(name)] = p.name;
    } else {
      (*name)["text"_key] = own ? p.name : p.name + " (inherited)";
      if (!own)
        (*name)["tooltip"_key] =
            std::string{"Inherited from a base or animation entry; editing it overrides it for this image."};
    }
    (*cells)[size_t{0}] = dynamic_ptr{name};

    auto value = stamp_widget(gs, "DragFloatN"_key, row_path + ".value");
    (*value)["label"_key] = std::string{};
    (*value)["value"_key] = std::vector<float>{p.pos.x * size.x, p.pos.y * size.y};
    (*value)["width"_key] = -1.0f;
    (*value)["live"_key] = false; // one edit per gesture
    if (!read_only_)
      sprite_point_widgets_[wish_id_of(value)] = {p.name, own};
    (*cells)[size_t{1}] = dynamic_ptr{value};

    if (own && !read_only_) {
      auto remove = stamp_widget(gs, "Button"_key, row_path + ".remove");
      (*remove)["label"_key] = std::string{};
      (*remove)["icon"_key] = wish_icon("delete");
      (*remove)["tooltip"_key] = "Remove pivot \"" + p.name + "\"";
      sprite_buttons_[wish_id_of(remove)] = "remove:" + p.name;
      (*cells)[size_t{2}] = dynamic_ptr{remove};
    }
    (*row)["children"_key] = cells;
    (*table_children)[tc++] = dynamic_ptr{row};
  }
  (*table)["children"_key] = table_children;
  return table;
}

void inspector_window::set_sprite_point(context& gs, const std::string& point, vec2 px) {
  const std::string setting = point.empty() ? "pivot" : "pivot \"" + point + "\"";
  auto cmd = make_sprite_meta_command(gs, sprite_->path, setting,
      [&](nlohmann::ordered_json& meta, const std::string& image) {
        sprite_meta::set_pivot(meta, image, point, px);
        return true;
      });
  if (cmd)
    gs.editor_manager->execute(gs, std::move(cmd), kInspectorMergeId);
}

void inspector_window::build_atlas_coverage_section(
    context& gs, const std::string& path, dynamic_ptr& section_children, int32_t& idx) {
  const auto ref = split_atlas_reference(path);
  if (!ref)
    return;
  baked::atlas_data manifest;
  try {
    const auto bytes = baked::read_file(gs.resource_dir / ref->first);
    manifest = baked::decode_atlas(bytes.data(), bytes.size());
  } catch (const std::exception&) {
    return;
  }
  const std::string base_path = internal_root_key_ + ".vbox.sections.coverage";
  auto header = stamp_widget(gs, "CollapsingHeader"_key, base_path);
  (*header)["label"_key] = std::string{"Atlas coverage"};
  (*header)["icon"_key] = genie_icon("atlas");
  (*header)["open"_key] = !collapsed_sections_.count("AtlasCoverage"_key);
  section_headers_[wish_id_of(header)] = "AtlasCoverage"_key;

  auto summary = stamp_widget(gs, "Label"_key, base_path + ".summary");
  (*summary)["text"_key] = describe_coverage(measure_atlas(manifest, atlas_padding(gs, ref->first)));
  (*summary)["wrap"_key] = true;
  auto map = stamp_widget(gs, "AtlasCoverageMap"_key, base_path + ".map");
  (*map)["image"_key] = path;

  auto children = dynamic_ptr{key_t{0U}, {}};
  (*children)[size_t{0}] = dynamic_ptr{summary};
  (*children)[size_t{1}] = dynamic_ptr{map};
  (*header)["children"_key] = children;
  header->refresh_children_order();
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{header};
}

void inspector_window::build_tileset_section(
    context& gs, const std::string& path, dynamic_ptr& section_children, int32_t& idx) {
  const std::string base_path = internal_root_key_ + ".vbox.sections.tileset";
  auto header = stamp_widget(gs, "CollapsingHeader"_key, base_path);
  (*header)["label"_key] = std::string{"Tiles"};
  (*header)["icon"_key] = genie_icon("tileset");
  (*header)["open"_key] = !collapsed_sections_.count("TilesetTiles"_key);
  section_headers_[wish_id_of(header)] = "TilesetTiles"_key;
  auto editor = stamp_widget(gs, "TilesetEditor"_key, base_path + ".editor");
  (*editor)["tileset"_key] = path;
  auto children = dynamic_ptr{key_t{0U}, {}};
  (*children)[size_t{0}] = dynamic_ptr{editor};
  (*header)["children"_key] = children;
  header->refresh_children_order();
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{header};
}

void inspector_window::build_sprite_section(
    context& gs, const std::string& path, dynamic_ptr& section_children, int32_t& idx) {
  auto ref = split_atlas_reference(path);
  if (!ref || !gs.asset_manager)
    return;
  std::shared_ptr<atlas_asset> atlas;
  try {
    // Loaded off-thread the first time: rebuild when done.
    atlas = std::dynamic_pointer_cast<atlas_asset>(gs.asset_manager->load(ref->first, "AtlasAsset"_key,
        [em = gs.editor_manager, path](const asset_ptr&, bool) {
          if (em)
            em->notify_asset_loaded("AtlasImage", path);
        }));
  } catch (const std::exception&) {
    return;
  }
  const std::string base_path = internal_root_key_ + ".vbox.sections.sprite";
  auto header = stamp_widget(gs, "CollapsingHeader"_key, base_path);
  (*header)["label"_key] = std::string{"Sprite"};
  (*header)["icon"_key] = genie_icon("sprite");
  (*header)["open"_key] = !collapsed_sections_.count("AtlasImageSprite"_key);
  section_headers_[wish_id_of(header)] = "AtlasImageSprite"_key;
  auto children = dynamic_ptr{key_t{0U}, {}};
  int32_t ci = 0;
  auto add = [&](const wish::ui_element_ptr& w) { (*children)[static_cast<size_t>(ci++)] = dynamic_ptr{w}; };
  auto label = [&](const std::string& key, const std::string& text) {
    auto l = stamp_widget(gs, "Label"_key, base_path + "." + key);
    (*l)["text"_key] = text;
    (*l)["wrap"_key] = true;
    (*l)["text_color"_key] = std::string{"#8A909A"};
    add(l);
  };
  auto finish = [&] {
    (*header)["children"_key] = children;
    header->refresh_children_order();
    (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{header};
  };
  std::optional<atlas_image_entry> entry;
  if (atlas && atlas->state() == "loaded"_key)
    entry = atlas->find_image(ref->second);
  if (!entry && atlas && atlas->find_still(ref->second).set >= 0) {
    label("directions", "A direction set: the engine shows the image of the side a view sees. Open one of its images "
                        "to edit its pivots and shapes.");
    finish();
    return;
  }
  if (!entry) {
    label("loading", atlas && atlas->state() == "loaded"_key ? "The atlas has no such image." : "Loading...");
    finish();
    return;
  }
  const asset_files files = find_asset_files(gs, path);
  const auto meta = files.meta.empty() ? std::nullopt : read_json_file(files.meta);
  const std::string& image = ref->second;
  entry = current_sprite_entry(gs, path, *entry);

  // Points inherited from a base or animation entry are drawn hollow.
  std::string inherited;
  for (const auto& p : entry->points)
    if (!meta || !sprite_meta::has_pivot(*meta, image, p.name))
      inherited += p.name + "\n";
  auto preview = stamp_widget(gs, "SpritePivotEditor"_key, base_path + ".preview");
  (*preview)["image"_key] = path;
  (*preview)["inherited"_key] = inherited;
  add(preview);
  label("hint", meta ? "Drag the ground pivot (orange), named pivots (cyan), the collider (green) and the light occluder (yellow). "
                       "Shift: quarter pixels. Pivots may lie outside the image."
                     : "This atlas has no .meta source: its pivots cannot be edited.");

  // Previous / next frame of the image's animation.
  if (!entry->anim.empty()) {
    const auto& frames = atlas->animation_frames(entry->anim);
    const auto at = std::find(frames.begin(), frames.end(), image);
    if (frames.size() > 1 && at != frames.end()) {
      const size_t i = static_cast<size_t>(at - frames.begin());
      auto row = stamp_widget(gs, "HorizontalLayout"_key, base_path + ".frames");
      auto buttons = dynamic_ptr{key_t{0U}, {}};
      int32_t bi = 0;
      auto frame_button = [&](const char* key, const char* icon, const std::string& tip, size_t target) {
        auto b = stamp_widget(gs, "Button"_key, base_path + ".frames." + key);
        (*b)["label"_key] = std::string{};
        (*b)["icon"_key] = wish_icon(icon);
        (*b)["tooltip"_key] = tip;
        (*b)["order"_key] = bi;
        sprite_buttons_[wish_id_of(b)] = "select:" + ref->first + "#" + frames[target];
        (*buttons)[static_cast<size_t>(bi++)] = dynamic_ptr{b};
      };
      frame_button("prev", "arrow_back", "Previous frame", (i + frames.size() - 1) % frames.size());
      frame_button("next", "arrow_forward", "Next frame", (i + 1) % frames.size());
      auto text = stamp_widget(gs, "Label"_key, base_path + ".frames.text");
      (*text)["text"_key] = "Frame " + std::to_string(i + 1) + " of " + std::to_string(frames.size()) + " (" +
          entry->anim + ")";
      (*text)["order"_key] = bi;
      (*buttons)[static_cast<size_t>(bi++)] = dynamic_ptr{text};
      (*row)["children"_key] = buttons;
      row->refresh_children_order();
      add(row);
    }
  }
  if (!meta) {
    finish();
    return;
  }

  // The values, in image pixels.
  const vec2 size = entry->pixel_size;
  std::vector<std::pair<std::string, field>> fields;
  std::string signature = "SpriteView";
  {
    field f{std::vector<float>{entry->pivot.x * size.x, entry->pivot.y * size.y}};
    f.addAttribute(attr<DisplayName>("Ground Pivot (px)"));
    f.addAttribute(attr<Description>("Where the sprite touches the ground: the object's origin."));
    fields.emplace_back("ground", std::move(f));
  }
  sprite_section section{path, nullptr, size, entry->collider, entry->occluder};
  const int32_t shape = !entry->collider ? 0 : entry->collider->shape == atlas_collider::kind::Box ? 1 : 2;
  fields.emplace_back("collider", field{shape, attr<DisplayName>("Collider"),
      attr<Description>("The image's collider: used by a RigidbodyComponent with shape Sprite and by tiles with "
                        "collision Sprite."),
      attr<Enum>(Enum::table{{"None", 0}, {"Box", 1}, {"Circle", 2}})});
  signature += "_c" + std::to_string(shape);
  if (shape == 1) {
    const rect& b = entry->collider->box;
    fields.emplace_back("collider_box", field{std::vector<float>{b.min.x, b.min.y, b.max.x - b.min.x, b.max.y - b.min.y},
        attr<DisplayName>("Box (x, y, w, h px)")});
  } else if (shape == 2) {
    const auto& c = *entry->collider;
    fields.emplace_back("collider_circle", field{std::vector<float>{c.centre.x, c.centre.y, c.radius},
        attr<DisplayName>("Circle (x, y, radius px)")});
  }
  const int32_t occluder_shape = !entry->occluder ? 0 : entry->occluder->shape == atlas_collider::kind::Box ? 1 : 2;
  fields.emplace_back("occluder", field{occluder_shape, attr<DisplayName>("Light Occluder"),
      attr<Description>("The image's light occluder: the footprint on the ground that blocks light, used by an "
                        "Occluder Component with source Image. Drag its handles (yellow) in the preview."),
      attr<Enum>(Enum::table{{"None", 0}, {"Box", 1}, {"Circle", 2}})});
  signature += "_o" + std::to_string(occluder_shape);
  if (occluder_shape == 1) {
    const rect& b = entry->occluder->box;
    fields.emplace_back("occluder_box", field{std::vector<float>{b.min.x, b.min.y, b.max.x - b.min.x, b.max.y - b.min.y},
        attr<DisplayName>("Occluder Box (x, y, w, h px)")});
  } else if (occluder_shape == 2) {
    const auto& c = *entry->occluder;
    fields.emplace_back("occluder_circle", field{std::vector<float>{c.centre.x, c.centre.y, c.radius},
        attr<DisplayName>("Occluder Circle (x, y, radius px)")});
  }
  auto oi = stamp_object_inspector(gs, base_path + ".fields");
  oi->set_target(gs, make_view(signature, fields));
  add(oi);
  section.inspector = oi;

  if (!entry->points.empty())
    add(build_sprite_points(gs, base_path, *entry, *meta, image));
  auto add_button = stamp_widget(gs, "Button"_key, base_path + ".add_pivot");
  (*add_button)["label"_key] = std::string{"Add Pivot"};
  (*add_button)["icon"_key] = wish_icon("add");
  (*add_button)["tooltip"_key] =
      std::string{"Add a named pivot to this image (e.g. a fist, a muzzle); scripts receive its world "
                  "position each time an animation shows the frame (on_sprite_points)."};
  sprite_buttons_[wish_id_of(add_button)] = "add";
  add(add_button);
  auto trace_button = stamp_widget(gs, "Button"_key, base_path + ".trace_occluder");
  (*trace_button)["label"_key] = std::string{"Fit Occluder To Opaque Pixels"};
  (*trace_button)["tooltip"_key] =
      std::string{"Make the light occluder a box around this image's opaque pixels (alpha above 0.5)."};
  sprite_buttons_[wish_id_of(trace_button)] = "trace_occluder";
  add(trace_button);
  sprite_ = std::move(section);
  finish();
}

void inspector_window::on_sprite_value_changed(context& gs, const wish::object_inspector::field_edit& edit) {
  const field* value = edit.new_value.findField(edit.field_name);
  if (!value || !sprite_ || !gs.editor_manager)
    return;
  const std::string name = lookup_registered_key_name(edit.field_name.id).value_or(std::string{});
  std::vector<float> v;
  if (value->is<std::vector<float>>())
    v = value->as<std::vector<float>>();
  const vec2 size = sprite_->pixel_size;
  std::string setting;
  std::function<bool(nlohmann::ordered_json&, const std::string&)> mutate;
  if (name == "ground" && v.size() == 2) {
    set_sprite_point(gs, std::string{}, {v[0], v[1]});
    return;
  } else if (name == "collider" && (value->is<int32_t>() || value->is<std::string>())) {
    // The object inspector reports an Enum combo by its entry name.
    int32_t shape = 0;
    if (value->is<int32_t>())
      shape = value->as<int32_t>();
    else if (const std::string& text = value->as<std::string>(); text == "Box")
      shape = 1;
    else if (text == "Circle")
      shape = 2;
    std::optional<atlas_collider> c;
    if (shape == 1) {
      c = atlas_collider{};
      c->shape = atlas_collider::kind::Box;
      c->box = rect{{0, 0}, size};
    } else if (shape == 2) {
      c = atlas_collider{};
      c->shape = atlas_collider::kind::Circle;
      c->centre = {size.x * 0.5f, size.y * 0.5f};
      c->radius = std::max(1.0f, std::min(size.x, size.y) * 0.5f);
    }
    setting = "collider";
    mutate = [c](nlohmann::ordered_json& meta, const std::string& image) {
      sprite_meta::set_collider(meta, image, c);
      return true;
    };
  } else if (name == "collider_box" && v.size() == 4 && v[2] > 0 && v[3] > 0) {
    atlas_collider c;
    c.box = rect{{v[0], v[1]}, {v[0] + v[2], v[1] + v[3]}};
    setting = "collider";
    mutate = [c](nlohmann::ordered_json& meta, const std::string& image) {
      sprite_meta::set_collider(meta, image, c);
      return true;
    };
  } else if (name == "collider_circle" && v.size() == 3 && v[2] > 0) {
    atlas_collider c;
    c.shape = atlas_collider::kind::Circle;
    c.centre = {v[0], v[1]};
    c.radius = v[2];
    setting = "collider";
    mutate = [c](nlohmann::ordered_json& meta, const std::string& image) {
      sprite_meta::set_collider(meta, image, c);
      return true;
    };
  } else if (name == "occluder" && (value->is<int32_t>() || value->is<std::string>())) {
    int32_t shape = 0;
    if (value->is<int32_t>())
      shape = value->as<int32_t>();
    else if (const std::string& text = value->as<std::string>(); text == "Box")
      shape = 1;
    else if (text == "Circle")
      shape = 2;
    std::optional<atlas_occluder> o;
    if (shape == 1) {
      // Starts as the lower half of the image: a wall's foot.
      o = atlas_occluder{};
      o->shape = atlas_collider::kind::Box;
      o->box = rect{{0, size.y * 0.5f}, size};
    } else if (shape == 2) {
      o = atlas_occluder{};
      o->shape = atlas_collider::kind::Circle;
      o->centre = {size.x * 0.5f, size.y * 0.5f};
      o->radius = std::max(1.0f, std::min(size.x, size.y) * 0.5f);
    }
    setting = "occluder";
    mutate = [o](nlohmann::ordered_json& meta, const std::string& image) {
      sprite_meta::set_occluder(meta, image, o);
      return true;
    };
  } else if (name == "occluder_box" && v.size() == 4 && v[2] > 0 && v[3] > 0) {
    atlas_occluder o;
    o.box = rect{{v[0], v[1]}, {v[0] + v[2], v[1] + v[3]}};
    setting = "occluder";
    mutate = [o](nlohmann::ordered_json& meta, const std::string& image) {
      sprite_meta::set_occluder(meta, image, o);
      return true;
    };
  } else if (name == "occluder_circle" && v.size() == 3 && v[2] > 0) {
    atlas_occluder o;
    o.shape = atlas_collider::kind::Circle;
    o.centre = {v[0], v[1]};
    o.radius = v[2];
    setting = "occluder";
    mutate = [o](nlohmann::ordered_json& meta, const std::string& image) {
      sprite_meta::set_occluder(meta, image, o);
      return true;
    };
  } else {
    return;
  }
  if (auto cmd = make_sprite_meta_command(gs, sprite_->path, setting, mutate))
    gs.editor_manager->execute(gs, std::move(cmd), kInspectorMergeId);
}

void inspector_window::on_sprite_button(context& gs, const std::string& action) {
  if (!gs.editor_manager || !sprite_)
    return;
  if (action.rfind("select:", 0) == 0) {
    gs.editor_manager->select_asset("AtlasImage", action.substr(7));
    return;
  }
  std::unique_ptr<editor_command> cmd;
  if (action == "add") {
    const vec2 size = sprite_->pixel_size;
    std::optional<atlas_image_entry> entry;
    if (auto ref = split_atlas_reference(sprite_->path); ref && gs.asset_manager)
      if (auto atlas = std::dynamic_pointer_cast<atlas_asset>(gs.asset_manager->find(ref->first, "AtlasAsset"_key)))
        entry = atlas->find_image(ref->second);
    if (entry)
      entry = current_sprite_entry(gs, sprite_->path, *entry);
    cmd = make_sprite_meta_command(gs, sprite_->path, "pivots",
        [&](nlohmann::ordered_json& meta, const std::string& image) {
          const std::string name = sprite_meta::unused_pivot_name(meta, image, entry ? &*entry : nullptr);
          sprite_meta::set_pivot(meta, image, name, {size.x * 0.5f, size.y * 0.5f});
          return true;
        });
  } else if (action == "trace_occluder") {
    const std::vector<vec2> outline = trace_image_outline(gs, sprite_->path);
    if (outline.size() < 3) {
      log_warning("editor", "cannot fit \"" + sprite_->path + "\": the image has no opaque pixels or its atlas page cannot be read");
      return;
    }
    atlas_occluder traced;
    traced.shape = atlas_collider::kind::Box;
    traced.box = rect{outline[0], outline[0]};
    for (const vec2& p : outline) {
      traced.box.min = {std::min(traced.box.min.x, p.x), std::min(traced.box.min.y, p.y)};
      traced.box.max = {std::max(traced.box.max.x, p.x), std::max(traced.box.max.y, p.y)};
    }
    cmd = make_sprite_meta_command(gs, sprite_->path, "occluder",
        [&](nlohmann::ordered_json& meta, const std::string& image) {
          sprite_meta::set_occluder(meta, image, traced);
          return true;
        });
  } else if (action.rfind("remove:", 0) == 0) {
    const std::string point = action.substr(7);
    cmd = make_sprite_meta_command(gs, sprite_->path, "pivots",
        [&](nlohmann::ordered_json& meta, const std::string& image) {
          return sprite_meta::remove_pivot(meta, image, point);
        });
  }
  if (cmd)
    gs.editor_manager->execute(gs, std::move(cmd));
}

void inspector_window::on_sprite_point_renamed(context& gs, const std::string& from, const std::string& to) {
  if (!gs.editor_manager || !sprite_ || to == from)
    return;
  auto cmd = make_sprite_meta_command(gs, sprite_->path, "pivots",
      [&](nlohmann::ordered_json& meta, const std::string& image) {
        return sprite_meta::rename_pivot(meta, image, from, to);
      });
  if (!cmd) {
    log_warning("editor", "cannot rename pivot \"" + from + "\" to \"" + to + "\": the name is empty or taken");
    return;
  }
  gs.editor_manager->execute(gs, std::move(cmd));
}

// ── registration ──────────────────────────────────────────────────────────────

void register_inspector_window() {
  auto proto = dynamic_ptr{"InspectorWindow"_rkey, {}};
  // Runs (inside dispatch) before bison drops this window from the session's
  // object table -- on an explicit destroy and, crucially, on client
  // disconnect, where bison then clear()s the whole table: the nested
  // object_inspectors' entries in that same table must be erased here,
  // while it is intact, not from ~inspector_window() during the clear().
  proto->addMethod(
      "__destruct"_rkey, method{[](dynamic& self, const dynamic&) -> dynamic {
        if (wish::detail::current_context)
          static_cast<inspector_window&>(self).release_nested_inspectors(
              static_cast<context&>(*wish::detail::current_context));
        return dynamic{};
      }});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("InspectorWindow"));
  (*proto)[dynamic::CLASS].addAttribute(attr<Description>(
      "Unity-style property inspector: shows every component attached to the "
      "currently selected object and its fields (via reflection over the class "
      "registry, never hardcoded, delegated to wish::object_inspector), and lets "
      "the user add/remove components. See spec/09_editor/DESIGN.md."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      key_t{0U},
      dynamic::make_factory<inspector_window>("genie"_key, "InspectorWindow"_key));
}

} // namespace bdg::genie
