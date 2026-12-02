// MIT License © 2026 Binary Dice Games
/// @file inspector_window.cpp
/// @brief Implementation of the InspectorWindow form.
#include "src/editor/inspector_window.hpp"
#include "src/assets/post_effect_asset.hpp"
#include "src/assets/post_effect_library.hpp"
#include "src/scene/camera_component.hpp"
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
#include "src/server/genie_context.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/assets/asset_ref.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/assets/material_asset.hpp"
#include "src/editor/editor_command.hpp"
#include "src/editor/editor_icons.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/particle/particle_emitter_component.hpp"
#include "src/scene/animated_mesh_component.hpp"
#include "src/scene/component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/material_component.hpp"
#include "src/scene/object.hpp"
#include "src/server/genie_context.hpp"
#include "src/toolchains/asset_meta.hpp"

#include "src/bison/bison_common.hpp"
#include "src/rmi/shared/ids.hpp"

#include <ui/ui_importer.hpp>

#include <algorithm>
#include <stdexcept>
#include <unordered_set>
#include <utility>

namespace bdg::genie {

using namespace bdg::bison;
namespace wish = bdg::wish;

namespace {

/// "MaterialAsset" -> "Material Asset" (a drag class as display text).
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
///        -- `shader_params`/`shader_textures` are per-instance, not
///        declared on `MaterialAsset`'s own prototype, so `object_inspector`
///        can never discover them via reflection; they stay fully
///        hand-built here, unchanged from before.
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
            "name": { "type": "InputText", "label": "##name", "width": -1, "flags": 64, "order": 1 },
            "menu": {
              "type": "MenuButton", "label": "", "tooltip": "Object", "order": 2,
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
  if (material_ && material_->inspector) {
    material_->inspector->release(gs);
    material_->inspector.reset();
  }
}

inspector_window::~inspector_window() {
  if (!sync_ctx_)
    return;
  auto do_unsubscribe = [&](const context& gs) {
    if (gs.event_manager) {
      gs.event_manager->unsubscribe(scene_changed_sub_);
      gs.event_manager->unsubscribe(select_sub_);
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
    scene_changed_sub_ = gs.event_manager->subscribe("on_editor_scene_changed"_key, [this](const event&) {
      // An edit made in this window's own widgets already shows its result.
      if (std::exchange(suppress_refresh_, false))
        return;
      auto sess_lock = wish::context_wlock{*sync_ctx_};
      dispatch_scope scope{*sess_lock};
      refresh_from_selection(static_cast<context&>(*sess_lock));
    });
    select_sub_ = gs.event_manager->subscribe("on_editor_select_object"_key, [this](const event&) {
      auto sess_lock = wish::context_wlock{*sync_ctx_};
      dispatch_scope scope{*sess_lock};
      refresh_from_selection(static_cast<context&>(*sess_lock));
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
    key_t component_class, animated_mesh_component& comp, dynamic_ptr& section_children, int32_t& idx) {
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
  auto widget = stamp_widget(gs, "Combo"_key, field_path);
  (*widget)["label"_key] = display_name;
  (*widget)["items"_key] = items;
  (*widget)["value"_key] = selected_index;
  animation_combo_widgets_[wish_id_of(widget)] = field_binding{component_class, "animation"_key};
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{widget};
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
  (*widget)["domain_max"_key] = pc->domain_max();
  (*widget)["value_min"_key] = pc->value_min();
  (*widget)["value_max"_key] = pc->value_max();
  (*widget)["target_component_class"_key] = component_class;
  (*widget)["target_field"_key] = field_key;
  (*widget)["label"_key] = display_name;
  // Commits directly via set_field_command in render_curve_editor()
  // (genie_ui_renderer.cpp), not through on_event() -- mirrors the
  // transform gizmo's identical direct-commit choice.
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{widget};
}

void inspector_window::build_material_image_row(context& gs, const std::string& base_path, int32_t& field_idx,
    const std::string& material_name, material_asset& mat, dynamic_ptr& section_children, int32_t& idx) {
  auto proto = find_class_prototype("genie"_key, "MaterialAsset"_key);
  const field* proto_field = proto ? proto->findField("image"_key) : nullptr;

  std::string display_name = "Image";
  if (proto_field) {
    if (const auto* dn = proto_field->findAttribute<DisplayName>())
      display_name = dn->name();
  }

  std::string field_path = base_path + ".field" + std::to_string(field_idx++);
  std::string current_ref = mat["image"_key].as<std::string>();
  auto slot = build_asset_slot(gs, field_path, display_name, current_ref, "image", section_children, idx, "AtlasImage");
  material_image_widgets_[wish_id_of(slot)] = material_name;
}

wish::ui_element_ptr inspector_window::build_asset_slot(context& gs, const std::string& field_path,
    const std::string& caption, const std::string& current, const std::string& kind, dynamic_ptr& section_children,
    int32_t& idx, const std::string& open_class) {
  // A caption above a framed, full-width target (Unity's object field): it
  // shows the assigned asset, or a drop hint, and is never drawn as a button.
  // One two-column row (caption | target), laid out like object_inspector's
  // property rows so the caption and the value share a line.
  auto table = stamp_widget(gs, "Table"_key, field_path + ".row");
  // A third, narrow column holds the "open in Inspector" button once an
  // asset is assigned.
  const bool has_open = !open_class.empty() && !current.empty();
  (*table)["columns"_key] = int32_t{has_open ? 3 : 2};
  (*table)["headers"_key] = false;
  (*table)["flags"_key] = int32_t{64 | 1 | (3 << 13)}; // RowBg | Resizable | SizingStretchProp
  auto col_caption = stamp_widget(gs, "TableColumn"_key, field_path + ".row.col_caption");
  (*col_caption)["label"_key] = std::string{"Field"};
  (*col_caption)["flags"_key] = int32_t{8};
  (*col_caption)["init_width"_key] = 0.4f;
  auto col_value = stamp_widget(gs, "TableColumn"_key, field_path + ".row.col_value");
  (*col_value)["label"_key] = std::string{"Value"};
  (*col_value)["flags"_key] = int32_t{8};
  (*col_value)["init_width"_key] = has_open ? 0.5f : 0.6f;

  auto caption_label = stamp_widget(gs, "Label"_key, field_path + ".caption");
  (*caption_label)["text"_key] = caption;

  // A plain Selectable (its own label, no children) so nothing overlaps; the
  // text is the assigned asset or a drop hint.
  auto slot = stamp_widget(gs, "Selectable"_key, field_path);
  (*slot)["label"_key] = current.empty() ? "None - drop " + kind + " here" : current;
  (*slot)["selected"_key] = false;
  (*slot)["drag_type"_key] = std::string{};
  (*slot)["drop_type"_key] = std::string{"GenieAsset"};
  (*slot)["tooltip"_key] = "Drag a " + kind + " from the Assets panel and drop it here to assign it.";

  auto row = stamp_widget(gs, "TableRow"_key, field_path + ".row.r0");
  auto row_children = dynamic_ptr{key_t{0U}, {}};
  (*row_children)[size_t{0}] = dynamic_ptr{caption_label};
  (*row_children)[size_t{1}] = dynamic_ptr{slot};
  if (has_open) {
    auto open_btn = stamp_widget(gs, "Button"_key, field_path + ".open");
    (*open_btn)["label"_key] = std::string{};
    (*open_btn)["icon"_key] = wish_icon("edit");
    (*open_btn)["tooltip"_key] = "Open " + current + " in the Inspector";
    asset_open_buttons_[wish_id_of(open_btn)] = {open_class, current};
    (*row_children)[size_t{2}] = dynamic_ptr{open_btn};
  }
  (*row)["children"_key] = row_children;

  auto table_children = dynamic_ptr{key_t{0U}, {}};
  size_t tc = 0;
  (*table_children)[tc++] = dynamic_ptr{col_caption};
  (*table_children)[tc++] = dynamic_ptr{col_value};
  if (has_open) {
    auto col_open = stamp_widget(gs, "TableColumn"_key, field_path + ".row.col_open");
    (*col_open)["label"_key] = std::string{"Open"};
    (*col_open)["flags"_key] = int32_t{8};
    (*col_open)["init_width"_key] = 0.1f;
    (*table_children)[tc++] = dynamic_ptr{col_open};
  }
  (*table_children)[tc++] = dynamic_ptr{row};
  (*table)["children"_key] = table_children;
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{table};
  return slot;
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
  oi->set_field_decorator(prefab_field_decorator(obj, key_t{0U}));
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
  if (auto sel = gs.editor_manager ? gs.editor_manager->current_selection() : std::nullopt)
    owner_obj = resolve_object(gs, *sel);
  if (owner_obj && owner_obj->find_component(component_class) == &comp) {
    oi->set_field_decorator(prefab_field_decorator(*owner_obj, component_class));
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

  // Hand-built rows for fields object_inspector can't produce generically
  // (see each builder's own doc comment for why).
  int32_t field_idx = 0;
  if (component_class.id == "AnimatedMeshComponent"_key.id) {
    if (auto* anim_comp = dynamic_cast<animated_mesh_component*>(&comp))
      build_animation_combo_row(gs, base_path, field_idx, component_class, *anim_comp, section_children, idx);
  } else if (component_class.id == "ParticleEmitterComponent"_key.id) {
    if (auto* particle_comp = dynamic_cast<particle_emitter_component*>(&comp)) {
      build_particle_curve_row(
          gs, base_path, field_idx, "frame_curve"_key, component_class, *particle_comp, section_children, idx);
      build_particle_curve_row(
          gs, base_path, field_idx, "tint_curve"_key, component_class, *particle_comp, section_children, idx);
    }
  }

  // A drop slot per asset-reference field (AssetRef): the plain text row is
  // Hidden, assets are assigned by dragging a tile from the Assets panel.
  {
    int32_t slot_idx = 0;
    // Walk the class prototype: an instance only gains a field once set.
    auto class_proto = find_class_prototype("genie"_key, component_class);
    if (class_proto)
      class_proto->forEach([&](key_t field_key, const field& f) {
      const auto* ref = f.findAttribute<AssetRef>();
      if (!ref || !f.is<std::string>())
        return;
      std::string caption = "#" + std::to_string(field_key.id);
      if (const auto* dn = f.findAttribute<DisplayName>())
        caption = dn->name();
      std::string kind = ref->drag_class();
      if (kind.size() > 5 && kind.compare(kind.size() - 5, 5, "Asset") == 0)
        kind.resize(kind.size() - 5);
      auto slot = build_asset_slot(gs, base_path + ".ref" + std::to_string(slot_idx++), caption,
          comp.get_as<std::string>(field_key, std::string{}), kind, section_children, idx, ref->drag_class());
      asset_ref_widgets_[wish_id_of(slot)] =
          asset_ref_binding{component_class, field_key, ref->drag_class(), ref->setter()};
    });
  }

  (*header)["children"_key] = section_children;
  return header;
}

void inspector_window::build_material_section(context& gs, const std::string& base_path,
    const std::string& material_name, material_asset& mat, dynamic_ptr& section_children, int32_t& idx) {
  // The referenced material as a nested section (Unity shows a material
  // inline under its renderer the same way).
  auto mat_header = stamp_widget(gs, "CollapsingHeader"_key, base_path + ".material");
  (*mat_header)["label"_key] = "Material: " + material_name;
  (*mat_header)["icon"_key] = genie_icon("material");
  (*mat_header)["open"_key] = !collapsed_sections_.count("MaterialAsset"_key);
  section_headers_[wish_id_of(mat_header)] = "MaterialAsset"_key;
  auto mat_children = dynamic_ptr{key_t{0U}, {}};
  int32_t mat_idx = 0;
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{mat_header};
  (*mat_header)["children"_key] = mat_children;
  // Everything below goes inside the material section.
  auto& outer_children = section_children;
  (void)outer_children;
  dynamic_ptr& section_children_ref = mat_children;
  int32_t& idx_ref = mat_idx;

  auto oi = stamp_object_inspector(gs, base_path + ".matfields");
  oi->set_target(gs, alias_ptr(&mat));
  material_ = material_section{"MaterialAsset"_key, material_name, oi};
  (*section_children_ref)[static_cast<size_t>(idx_ref++)] = dynamic_ptr{oi};

  int32_t field_idx = 0;
  build_material_image_row(gs, base_path, field_idx, material_name, mat, section_children_ref, idx_ref);

  // "shader_params": one InputText per Custom-usage shader_param_desc slot
  // the currently assigned shader declares (material_asset::
  // rebuild_shader_bindings()), edited as a comma-separated float list --
  // per-instance, not declared on MaterialAsset's own prototype, so
  // object_inspector can never discover these via reflection.
  if (auto* params_obj = mat.findField<dynamic_ptr>("shader_params"_key); params_obj && *params_obj) {
    (*params_obj)->forEach([&](key_t field_key, const field& f) {
      if (!f.is<std::vector<float>>())
        return;
      std::string display_name;
      if (const auto* dn = f.findAttribute<DisplayName>())
        display_name = dn->name();
      else
        display_name = "#" + std::to_string(field_key.id);

      std::string field_path = base_path + ".matparam" + std::to_string(field_idx++);
      auto widget = stamp_widget(gs, "InputText"_key, field_path);
      (*widget)["label"_key] = display_name + " (param)";
      (*widget)["value"_key] = floats_to_text(f.get_as<std::vector<float>>());
      shader_param_widgets_[wish_id_of(widget)] =
          nested_asset_field_binding{material_name, "shader_params"_key, field_key};
      (*section_children_ref)[static_cast<size_t>(idx_ref++)] = dynamic_ptr{widget};
    });
  }

  // "shader_textures": one drop-target Button per additional
  // shader_texture_desc slot the currently assigned shader declares,
  // appended after this material's own fixed albedo/normal/depth textures.
  if (auto* textures_obj = mat.findField<dynamic_ptr>("shader_textures"_key); textures_obj && *textures_obj) {
    (*textures_obj)->forEach([&](key_t field_key, const field& f) {
      if (!f.is<dynamic_ptr>())
        return;
      std::string display_name;
      if (const auto* dn = f.findAttribute<DisplayName>())
        display_name = dn->name();
      else
        display_name = "#" + std::to_string(field_key.id);

      std::string field_path = base_path + ".mattex" + std::to_string(field_idx++);
      auto current = f.get_as<dynamic_ptr>();
      std::string current_label = current ? current->get_as<std::string>("path"_key, "(unnamed)") : "";
      auto slot = build_asset_slot(
          gs, field_path, display_name + " (texture)", current_label, "texture", section_children_ref, idx_ref);
      shader_texture_drop_widgets_[wish_id_of(slot)] =
          nested_asset_field_binding{material_name, "shader_textures"_key, field_key};
    });
  }
}

void inspector_window::build_asset_info_section(context& gs, const std::string& asset_class,
    const std::string& path, dynamic_ptr& section_children, int32_t& idx) {
  // Every asset type opens here when picked. Only materials have parameters
  // that are edited through the editor today; the others show where the asset
  // lives and how it is built, so the source can be changed and rebuilt.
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
  if (asset_class == "PrefabAsset") {
    auto open = stamp_widget(gs, "Button"_key, base_path + ".open_prefab");
    (*open)["label"_key] = std::string{"Open Prefab"};
    (*open)["tooltip"_key] = std::string{"Edit the prefab in isolation"};
    prefab_buttons_[wish_id_of(open)] = "open:" + path;
    (*children)[static_cast<size_t>(ci++)] = dynamic_ptr{open};
  }
  if (gs.asset_manager && !gs.asset_manager->source_dir().empty()) {
    // The .meta describing the baked file: "<dir>/<name up to the first '.'>.meta".
    std::string file = path.substr(0, path.find('#'));
    auto slash = file.rfind('/');
    std::string dir = slash == std::string::npos ? std::string{} : file.substr(0, slash + 1);
    std::string name = file.substr(slash == std::string::npos ? 0 : slash + 1);
    std::string error;
    auto meta = toolchains::parse_asset_meta(
        gs.asset_manager->source_dir() / (dir + name.substr(0, name.find('.')) + ".meta"), error);
    if (meta) {
      add_line("Toolchain: " + meta->toolchain);
      for (const auto& src : meta->sources)
        add_line("Source (" + src.role + "): " + src.relative_path);
    } else {
      add_line("No source asset (baked or generated file).");
    }
  }
  (*header)["children"_key] = children;
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{header};
  build_agent_info_section(gs, path, section_children, idx);
}

void inspector_window::build_agent_info_section(
    context& gs, const std::string& path, dynamic_ptr& section_children, int32_t& idx) {
  // Agent metadata of the asset (spec/31): description, tags, notes, license,
  // written to its `.info` sidecar. Only assets with a `.meta` can hold it.
  if (!gs.asset_manager || gs.asset_manager->source_dir().empty())
    return;
  const std::string file = path.substr(0, path.find('#'));
  auto info_file = metadata::resolve_info_path(gs.asset_manager->source_dir(), file);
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
  auto children = dynamic_ptr{key_t{0U}, {}};
  int32_t ci = 0;
  auto field = [&](const char* name, const char* caption, const std::string& value, int max_length) {
    auto row = stamp_widget(gs, "InputText"_key, base_path + "." + name);
    (*row)["label"_key] = std::string{caption};
    (*row)["value"_key] = value;
    (*row)["flags"_key] = int32_t{64}; // EnterReturnsTrue
    (*row)["max_length"_key] = max_length;
    (*row)["hint"_key] = std::string{"press Enter to apply"};
    info_fields_[wish_id_of(row)] = name;
    (*children)[static_cast<size_t>(ci++)] = dynamic_ptr{row};
  };
  field("description", "Description", info.description, 2000);
  field("tags", "Tags", metadata::join_tags(info.tags), 1600);
  field("notes", "Notes", info.notes, 2000);
  field("license", "License", info.license, 200);
  (*header)["children"_key] = children;
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{header};
}

void inspector_window::on_asset_info_changed(context& gs, const std::string& field, const std::string& value) {
  if (!gs.asset_manager || gs.asset_manager->source_dir().empty() || info_asset_path_.empty() || !gs.editor_manager)
    return;
  auto info_file = metadata::resolve_info_path(gs.asset_manager->source_dir(), info_asset_path_);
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
        gs, std::make_unique<set_asset_info_command>(*info_file, text, info_asset_path_), 0);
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
  auto sel = gs.editor_manager ? gs.editor_manager->current_selection() : std::nullopt;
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

void inspector_window::on_prefab_button(context& gs, const std::string& action) {
  if (action.rfind("open:", 0) == 0) {
    try {
      open_prefab_scene(gs, action.substr(5));
    } catch (const std::exception& e) {
      log_error(kLogEditor, std::string("cannot open prefab: ") + e.what());
    }
    return;
  }
  auto sel = gs.editor_manager ? gs.editor_manager->current_selection() : std::nullopt;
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

void inspector_window::refresh_from_selection(context& gs) {
  std::optional<object_ref> selection;
  if (gs.editor_manager)
    selection = gs.editor_manager->current_selection();

  // Only a single selected object is shown and edited.
  const size_t selected_count = gs.editor_manager ? gs.editor_manager->selected_objects().size() : 0;
  if (selected_count > 1)
    selection.reset();

  object* obj = selection ? resolve_object(gs, *selection) : nullptr;

  // An asset picked in the Assets panel (a material) replaces the object
  // selection; its parameters are shown below.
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
    if (obj)
      focus_name_field(gs);
  }

  // Release every object_inspector instance's own built children before
  // erasing the instances themselves (see the class doc comment's "Widget
  // rebuild" section -- object_inspector::release() is not automatic).
  for (auto& sec : sections_)
    if (sec.inspector)
      sec.inspector->release(gs);
  sections_.clear();
  if (material_ && material_->inspector)
    material_->inspector->release(gs);
  material_.reset();
  for (auto& sec : script_sections_)
    if (sec.inspector)
      sec.inspector->release(gs);
  script_sections_.clear();
  for (auto& sec : post_sections_)
    if (sec.inspector)
      sec.inspector->release(gs);
  post_sections_.clear();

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
  material_image_widgets_.clear();
  asset_ref_widgets_.clear();
  script_drop_widgets_.clear();
  script_remove_widgets_.clear();
  post_drop_widgets_.clear();
  post_menu_widgets_.clear();
  post_add_combos_.clear();
  asset_open_buttons_.clear();
  prefab_buttons_.clear();
  info_fields_.clear();
  prefab_component_items_.clear();
  shader_param_widgets_.clear();
  shader_texture_drop_widgets_.clear();
  remove_buttons_.clear();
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
    oi->set_target(gs, alias_ptr(selected_scene));
    sections_.push_back(inspector_section{std::nullopt, oi});
    (*section_children)[size_t{0}] = dynamic_ptr{oi};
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
  if (asset_selection && asset_selection->first != "MaterialAsset") {
    build_asset_info_section(gs, asset_selection->first, asset_selection->second, sections_children, section_idx);
  } else if (asset_selection) {
    // The asset's parameters, like a component's: editing them rewrites the
    // source file and reruns its toolchain (set_asset_field_command).
    asset_ptr asset;
    try {
      asset = gs.asset_manager->load(
          asset_selection->second, "MaterialAsset"_key,
          [em = gs.editor_manager, picked = *asset_selection](const asset_ptr&, bool) {
            // Loaded off-thread: have the Inspector rebuild with the finished
            // asset (a no-op if the user picked something else meanwhile).
            em->notify_asset_loaded(picked.first, picked.second);
          });
    } catch (const std::runtime_error&) {
    }
    auto* mat = dynamic_cast<material_asset*>(asset.get());
    if (mat && mat->state() == "loaded"_key) {
      build_material_section(
          gs, internal_root_key_ + ".vbox.sections.asset", asset_selection->second, *mat, sections_children,
          section_idx);
    } else {
      (*header_ptr_)["text"_key] = "Material Asset  |  " + asset_selection->second +
          (mat && mat->state() == "failed"_key ? "  (failed to load)" : "  (loading...)");
    }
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
  auto selection = gs.editor_manager->current_selection();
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
  auto cmd = std::make_unique<set_field_command>(*selection, edit.field_name, edit.new_value, component_class);
  gs.editor_manager->execute(gs, std::move(cmd), kInspectorMergeId);
}

void inspector_window::on_field_dropped(
    context& gs, const wish::object_inspector::field_drop& drop, std::optional<key_t> component_class) {
  if (!gs.editor_manager || !gs.asset_manager)
    return;
  auto selection = gs.editor_manager->current_selection();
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

void inspector_window::on_material_field_changed(
    context& gs, const std::string& material_name, const wish::object_inspector::field_edit& edit) {
  if (!gs.editor_manager)
    return;
  // Only material_asset::set_shader_name() invalidates the resolved-shader
  // cache and rebuilds "shader_params"/"shader_textures" for the newly
  // assigned shader -- route "shader_name" through its own dedicated
  // command instead of a raw field write.
  if (edit.field_name.id == "shader_name"_key.id) {
    auto cmd = std::make_unique<set_material_shader_command>(
        material_name, edit.new_value.as<std::string>("shader_name"_key));
    gs.editor_manager->execute(gs, std::move(cmd));
    return;
  }
  auto cmd = std::make_unique<set_asset_field_command>(
      "MaterialAsset"_key, material_name, edit.field_name, edit.new_value, std::nullopt);
  gs.editor_manager->execute(gs, std::move(cmd), kInspectorMergeId);
}

void inspector_window::on_material_field_dropped(
    context& gs, const std::string& material_name, const wish::object_inspector::field_drop& drop) {
  if (!gs.editor_manager || !gs.asset_manager)
    return;
  auto sep = drop.payload.find('|');
  if (sep == std::string::npos || sep == 0)
    return;
  key_t dropped_class{drop.payload.substr(0, sep)};
  std::string path = drop.payload.substr(sep + 1);
  if (path.empty())
    return;

  auto loaded = gs.asset_manager->load(path, dropped_class);
  if (!loaded)
    return;

  dynamic new_value;
  new_value[drop.field_name] = std::static_pointer_cast<dynamic>(loaded);
  auto cmd = std::make_unique<set_asset_field_command>(
      "MaterialAsset"_key, material_name, drop.field_name, std::move(new_value), std::nullopt);
  gs.editor_manager->execute(gs, std::move(cmd));
}

void inspector_window::on_asset_ref_dropped(context& gs, key_t widget_id, const dynamic& payload) {
  auto it = asset_ref_widgets_.find(widget_id);
  if (it == asset_ref_widgets_.end() || !gs.editor_manager || !gs.asset_manager)
    return;
  const asset_ref_binding binding = it->second;
  auto selection = gs.editor_manager->current_selection();
  auto* obj = selection ? resolve_object(gs, *selection) : nullptr;
  component* comp = obj ? obj->find_component(binding.component_class) : nullptr;
  if (!comp)
    return;

  // "<asset class>|<path>" drag payload; only a tile of the slot's kind fits.
  std::string raw = payload.as<std::string>("payload"_key);
  auto sep = raw.find('|');
  if (sep == std::string::npos || raw.substr(0, sep) != binding.drag_class)
    return;
  std::string path = raw.substr(sep + 1);
  if (path.empty())
    return;
  // A file asset must be loadable now (an atlas image names "<atlas>#<name>"
  // and is resolved by the component itself).
  if (binding.drag_class != "AtlasImage") {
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

void inspector_window::on_material_image_dropped(context& gs, key_t widget_id, const dynamic& payload) {
  auto it = material_image_widgets_.find(widget_id);
  if (it == material_image_widgets_.end() || !gs.editor_manager)
    return;

  // Same "<class>|<path>" drag_payload convention every other drop target
  // in this file uses, but the class here is "AtlasImage" (asset_window.
  // cpp's drag_class for one atlas image tile) and <path> is already the
  // full "<atlas path>#<image name>" reference material_asset::"image"
  // stores directly -- unlike on_field_dropped()/on_material_field_dropped(),
  // this never calls asset_manager->load(): there is no dynamic_ptr to
  // eagerly resolve, the reference is a lazily-resolved name just like
  // material_name/shader_name (material_asset::resolved_atlas()'s own doc
  // comment explains why it uses load() itself instead of expecting a
  // prior eager load here).
  std::string raw = payload.as<std::string>("payload"_key);
  auto sep = raw.find('|');
  if (sep == std::string::npos || sep == 0)
    return;
  std::string path = raw.substr(sep + 1);
  if (path.empty())
    return;

  auto cmd = std::make_unique<set_material_image_command>(it->second, path);
  gs.editor_manager->execute(gs, std::move(cmd));
}

void inspector_window::on_shader_param_changed(context& gs, key_t widget_id, const dynamic& payload) {
  auto it = shader_param_widgets_.find(widget_id);
  if (it == shader_param_widgets_.end() || !gs.editor_manager || !gs.asset_manager)
    return;
  auto asset = gs.asset_manager->find(it->second.asset_name, "MaterialAsset"_key);
  if (!asset)
    return;
  auto* nested = asset->findField<dynamic_ptr>(it->second.nested_field);
  if (!nested || !*nested)
    return;
  const auto& current = (**nested)[it->second.field_name];
  if (!current.is<std::vector<float>>())
    return;

  dynamic new_value;
  new_value[it->second.field_name] =
      text_to_floats(payload.as<std::string>("value"_key), current.get_as<std::vector<float>>().size());
  auto cmd = std::make_unique<set_asset_field_command>(
      "MaterialAsset"_key, it->second.asset_name, it->second.field_name, std::move(new_value), it->second.nested_field);
  gs.editor_manager->execute(gs, std::move(cmd));
}

void inspector_window::on_shader_texture_dropped(context& gs, key_t widget_id, const dynamic& payload) {
  auto it = shader_texture_drop_widgets_.find(widget_id);
  if (it == shader_texture_drop_widgets_.end() || !gs.editor_manager || !gs.asset_manager)
    return;

  std::string raw = payload.as<std::string>("payload"_key);
  auto sep = raw.find('|');
  if (sep == std::string::npos || sep == 0)
    return;
  key_t dropped_class{raw.substr(0, sep)};
  std::string path = raw.substr(sep + 1);
  if (path.empty())
    return;

  auto loaded = gs.asset_manager->load(path, dropped_class);
  if (!loaded)
    return;

  dynamic new_value;
  new_value[it->second.field_name] = std::static_pointer_cast<dynamic>(loaded);
  auto cmd = std::make_unique<set_asset_field_command>(
      "MaterialAsset"_key, it->second.asset_name, it->second.field_name, std::move(new_value), it->second.nested_field);
  gs.editor_manager->execute(gs, std::move(cmd));
}

void inspector_window::on_animation_combo_changed(context& gs, key_t widget_id, const dynamic& payload) {
  auto it = animation_combo_widgets_.find(widget_id);
  if (it == animation_combo_widgets_.end() || !gs.editor_manager)
    return;
  auto selection = gs.editor_manager->current_selection();
  if (!selection)
    return;

  // Combo's "changed" payload is {value: index, text: string} -- "text" is
  // the selected animation name directly, no index->name lookup needed on
  // this side (see animation_combo_widgets_'s doc comment).
  dynamic new_value;
  new_value[it->second.field_name] = payload.as<std::string>("text"_key);
  auto cmd = std::make_unique<set_field_command>(
      *selection, it->second.field_name, std::move(new_value), it->second.component_class);
  gs.editor_manager->execute(gs, std::move(cmd));
}

void inspector_window::on_remove_component_clicked(context& gs, key_t widget_id) {
  auto it = remove_buttons_.find(widget_id);
  if (it == remove_buttons_.end() || !gs.editor_manager)
    return;
  auto selection = gs.editor_manager->current_selection();
  if (!selection)
    return;
  auto cmd = std::make_unique<remove_component_command>(*selection, it->second);
  gs.editor_manager->execute(gs, std::move(cmd));
}

void inspector_window::on_add_component_clicked(context& gs, key_t widget_id) {
  auto it = add_menu_items_.find(widget_id);
  if (it == add_menu_items_.end() || !gs.editor_manager)
    return;
  auto selection = gs.editor_manager->current_selection();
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
  auto selection = gs.editor_manager->current_selection();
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
  auto selection = gs.editor_manager->current_selection();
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
      }
      return;
    }
    if (event_name == "changed"_key && info_fields_.count(widget_id)) {
      suppress_refresh_ = true;
      on_asset_info_changed(gs, info_fields_.at(widget_id), payload.get_as<std::string>("value"_key, std::string{}));
    } else if (widget_id == name_id_ && event_name == "changed"_key) {
      suppress_refresh_ = true;
      on_name_changed(gs, payload);
    } else if (event_name == "clicked"_key && (widget_id == duplicate_id_ || widget_id == delete_id_)) {
      on_object_menu(gs, widget_id);
    } else if (event_name == "clicked"_key && add_menu_items_.count(widget_id)) {
      on_add_component_clicked(gs, widget_id);
    } else if (event_name == "row_selected"_key || event_name == "row_activated"_key) {
      for (auto& sec : sections_)
        if (sec.inspector)
          sec.inspector->handle_row_event(widget_id, event_name, payload);
      if (material_ && material_->inspector)
        material_->inspector->handle_row_event(widget_id, event_name, payload);
    } else if (event_name == "changed"_key) {
      bool handled = false;
      for (auto& sec : script_sections_) {
        if (!sec.inspector)
          continue;
        if (auto edit = sec.inspector->handle_changed(widget_id, payload)) {
          on_script_param_changed(gs, sec.slot, *edit);
          handled = true;
          break;
        }
      }
      for (auto& sec : post_sections_) {
        if (handled || !sec.inspector)
          continue;
        if (auto edit = sec.inspector->handle_changed(widget_id, payload)) {
          on_post_param_changed(gs, sec, *edit);
          handled = true;
        }
      }
      if (!handled) {
        if (auto it = post_add_combos_.find(widget_id); it != post_add_combos_.end()) {
          const int32_t item = payload.get_as<int32_t>("value"_key, 0);
          if (item > 0 && static_cast<size_t>(item) < it->second.size()) {
            const std::string path = it->second[static_cast<size_t>(item)];
            commit_post_effects(gs, [&](camera_component& cam) { cam.add_effect(path); });
          }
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
      if (!handled && material_ && material_->inspector) {
        if (auto edit = material_->inspector->handle_changed(widget_id, payload)) {
          on_material_field_changed(gs, material_->asset_name, *edit);
          handled = true;
        }
      }
      if (!handled && animation_combo_widgets_.count(widget_id))
        on_animation_combo_changed(gs, widget_id, payload);
      else if (!handled && shader_param_widgets_.count(widget_id))
        on_shader_param_changed(gs, widget_id, payload);
    } else if (event_name == "dropped"_key) {
      bool handled = false;
      for (auto& sec : sections_) {
        if (!sec.inspector)
          continue;
        if (auto drop = sec.inspector->handle_dropped(widget_id, payload)) {
          on_field_dropped(gs, *drop, sec.component_class);
          handled = true;
          break;
        }
      }
      if (!handled && material_ && material_->inspector) {
        if (auto drop = material_->inspector->handle_dropped(widget_id, payload)) {
          on_material_field_dropped(gs, material_->asset_name, *drop);
          handled = true;
        }
      }
      if (!handled && post_drop_widgets_.count(widget_id)) {
        const int32_t index = post_drop_widgets_.at(widget_id);
        const std::string raw = payload.as<std::string>("payload"_key);
        const auto sep = raw.find('|');
        if (sep != std::string::npos && raw.substr(0, sep) == "PostEffectAsset" && sep + 1 < raw.size()) {
          const std::string path = raw.substr(sep + 1);
          commit_post_effects(gs, [&](camera_component& cam) {
            if (index < 0) {
              cam.add_effect(path);
            } else if (auto e = cam.effect_slot(index)) {
              (*e)["effect"_key] = path;
              (*e)["params"_key] = dynamic_ptr{std::make_shared<dynamic>()}; // another effect's names
              (*e)["textures"_key] = dynamic_ptr{std::make_shared<dynamic>()};
            }
          });
        }
        handled = true;
      }
      if (!handled && script_drop_widgets_.count(widget_id))
        on_script_dropped(gs, widget_id, payload);
      else if (!handled && asset_ref_widgets_.count(widget_id))
        on_asset_ref_dropped(gs, widget_id, payload);
      else if (!handled && material_image_widgets_.count(widget_id))
        on_material_image_dropped(gs, widget_id, payload);
      else if (!handled && shader_texture_drop_widgets_.count(widget_id))
        on_shader_texture_dropped(gs, widget_id, payload);
    } else if (event_name == "clicked"_key && prefab_buttons_.count(widget_id)) {
      on_prefab_button(gs, prefab_buttons_.at(widget_id));
    } else if (event_name == "clicked"_key && prefab_component_items_.count(widget_id)) {
      const auto& [klass, action] = prefab_component_items_.at(widget_id);
      run_prefab_override_action(gs, action, klass, std::nullopt);
    } else if (event_name == "clicked"_key && prefab_field_menu_clicked(gs, widget_id)) {
      // handled: a field row's Revert / Apply to Prefab
    } else if (event_name == "clicked"_key && asset_open_buttons_.count(widget_id)) {
      const auto target = asset_open_buttons_.at(widget_id);
      if (gs.editor_manager)
        gs.editor_manager->select_asset(target.first, target.second);
    } else if (event_name == "clicked"_key && remove_buttons_.count(widget_id)) {
      on_remove_component_clicked(gs, widget_id);
    } else if (event_name == "clicked"_key && post_menu_widgets_.count(widget_id) &&
               post_menu_widgets_.at(widget_id).second == "solo") {
      // Debug view: run only slots 0..N; again to turn it off (DESIGN 5.6).
      const int32_t slot = post_menu_widgets_.at(widget_id).first;
      if (gs.editor_manager)
        gs.editor_manager->set_post_solo_slot(gs.editor_manager->post_solo_slot() == slot ? -1 : slot);
    } else if (event_name == "clicked"_key && post_menu_widgets_.count(widget_id)) {
      const auto [slot, action] = post_menu_widgets_.at(widget_id);
      commit_post_effects(gs, [slot = slot, action = action](camera_component& cam) {
        if (action == "remove")
          cam.remove_effect(slot);
        else if (action == "up")
          cam.move_effect(slot, slot - 1);
        else if (action == "down")
          cam.move_effect(slot, slot + 1);
        else if (action == "solo") {
          // handled below: not an edit
        } else if (action == "clear") {
          if (auto e = cam.effect_slot(slot)) {
            (*e)["params"_key] = dynamic_ptr{std::make_shared<dynamic>()};
            (*e)["textures"_key] = dynamic_ptr{std::make_shared<dynamic>()};
          }
        }
      });
    } else if (event_name == "clicked"_key && script_remove_widgets_.count(widget_id)) {
      int32_t index = script_remove_widgets_.at(widget_id);
      commit_script_slots(gs, [index](dynamic& slots) {
        int32_t n = 0;
        while (slots.findField<dynamic_ptr>(key_t{std::to_string(n)}) && *slots.findField<dynamic_ptr>(key_t{std::to_string(n)}))
          ++n;
        for (int32_t i = index; i + 1 < n; ++i)
          slots[key_t{std::to_string(i)}] = *slots.findField<dynamic_ptr>(key_t{std::to_string(i + 1)});
        if (n > 0)
          slots[key_t{std::to_string(n - 1)}] = dynamic_ptr{nullptr};
      });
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

// ── Script slots (spec/23_scripting/DESIGN.md section 11) ────────────────────

void inspector_window::build_script_slots(context& gs, const std::string& base_path, script_component& comp,
                                          dynamic_ptr& section_children, int32_t& idx, dynamic_ptr& menu_items,
                                          int32_t& menu_idx) {
  for (int32_t i = 0; i < comp.slot_count(); ++i) {
    auto slot = comp.slot(i);
    std::string slot_path = base_path + ".slot" + std::to_string(i);
    std::string script = slot->get_as<std::string>("script"_key);
    std::string class_name = slot->get_as<std::string>("class_name"_key);

    auto drop = build_asset_slot(gs, slot_path + ".script", "Script " + std::to_string(i + 1), script, "Script",
                                 section_children, idx, script.empty() ? std::string{} : "ScriptAsset");
    script_drop_widgets_[wish_id_of(drop)] = i;

    auto remove = stamp_widget(gs, "MenuItem"_key, base_path + ".menu.remove_script" + std::to_string(i));
    (*remove)["label"_key] = "Remove Script " + std::to_string(i + 1);
    (*remove)["icon"_key] = wish_icon("delete");
    (*remove)["order"_key] = menu_idx;
    script_remove_widgets_[wish_id_of(remove)] = i;
    (*menu_items)[static_cast<size_t>(menu_idx++)] = dynamic_ptr{remove};

    // Parameter view: enabled + class_name + the script's declared params
    // (defaults from its schema, overlaid with the slot's saved values).
    auto view = std::make_shared<dynamic>();
    (*view)["enabled"_key] = field{slot->get_as<bool>("enabled"_key, true), attr<DisplayName>("Enabled"),
                                   attr<Description>("Run this script (on_enable/on_disable when toggled).")};
    (*view)["class_name"_key] =
        field{class_name, attr<DisplayName>("Class"),
              attr<Description>("Behaviour subclass to run; empty = the script's only Behaviour subclass.")};
    std::string error;
    dynamic_ptr schema;
    if (!script.empty() && gs.script_manager && gs.script_manager->runtime())
      schema = gs.script_manager->runtime()->param_schema(script, class_name, &error);
    const auto* saved = slot->findField<dynamic_ptr>("params"_key);
    if (schema) {
      schema->forEach([&](key_t k, const field& f) {
        if (k.id == "__kind"_key.id || k.id == dynamic::CLASS || k.id == dynamic::NAMESPACE)
          return;
        field value = f;
        if (saved && *saved) {
          if (const field* v = (*saved)->findField(k); v && v->index() == f.index())
            static_cast<field_base&>(value) = static_cast<const field_base&>(*v);
        }
        (*view)[k] = std::move(value);
      });
    }
    auto oi = stamp_object_inspector(gs, slot_path + ".params");
    oi->set_target(gs, dynamic_ptr{view});
    script_sections_.push_back(script_slot_section{i, oi});
    (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{oi};

    // Compile errors and faults, inline (DESIGN 8.4).
    std::string problem = error;
    if (problem.empty() && gs.script_manager && gs.script_manager->runtime() && gs.editor_manager) {
      auto selection = gs.editor_manager->current_selection();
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
  // A drop target that adds a new slot.
  auto add = build_asset_slot(gs, base_path + ".slot_add", "Add Script", std::string{}, "Script", section_children,
                              idx);
  script_drop_widgets_[wish_id_of(add)] = -1;
}

void inspector_window::commit_script_slots(context& gs, const std::function<void(dynamic& slots)>& mutate) {
  if (!gs.editor_manager)
    return;
  auto selection = gs.editor_manager->current_selection();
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

void inspector_window::on_script_dropped(context& gs, key_t widget_id, const dynamic& payload) {
  int32_t index = script_drop_widgets_.at(widget_id);
  std::string raw = payload.as<std::string>("payload"_key);
  auto sep = raw.find('|');
  if (sep == std::string::npos || raw.substr(0, sep) != "ScriptAsset")
    return;
  std::string path = raw.substr(sep + 1);
  if (path.empty())
    return;
  commit_script_slots(gs, [&](dynamic& slots) {
    key_t k{std::to_string(index)};
    if (index < 0) {
      int32_t n = 0;
      while (slots.findField<dynamic_ptr>(key_t{std::to_string(n)}) && *slots.findField<dynamic_ptr>(key_t{std::to_string(n)}))
        ++n;
      auto entry = std::make_shared<dynamic>();
      (*entry)["script"_key] = path;
      (*entry)["class_name"_key] = std::string{};
      (*entry)["enabled"_key] = true;
      (*entry)["params"_key] = dynamic_ptr{std::make_shared<dynamic>()};
      slots[key_t{std::to_string(n)}] = dynamic_ptr{entry};
    } else if (auto* s = slots.findField<dynamic_ptr>(k); s && *s) {
      (**s)["script"_key] = path;
    }
  });
}

void inspector_window::on_script_param_changed(context& gs, int32_t slot,
                                               const wish::object_inspector::field_edit& edit) {
  const field* value = edit.new_value.findField(edit.field_name);
  if (!value)
    return;
  field copy = *value;
  commit_script_slots(gs, [&](dynamic& slots) {
    auto* s = slots.findField<dynamic_ptr>(key_t{std::to_string(slot)});
    if (!s || !*s)
      return;
    if (edit.field_name.id == "enabled"_key.id || edit.field_name.id == "class_name"_key.id) {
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
  const int32_t count = cam.effect_count();
  for (int32_t i = 0; i < count; ++i) {
    const std::string slot_path = base_path + ".effect" + std::to_string(i);
    post::slot_state state = cam.effect_state(i, nullptr);
    std::shared_ptr<const post::effect_definition> def;
    if (gs.asset_manager && !state.effect.empty()) {
      try {
        asset_ptr a = gs.asset_manager->load(state.effect, "PostEffectAsset"_key);
        if (auto* fx = dynamic_cast<post_effect_asset*>(a.get()))
          def = fx->resolved_definition(*gs.asset_manager);
      } catch (const std::exception&) {
        // an invalid path: shown as unresolved
      }
    }
    if (def)
      state = cam.effect_state(i, def.get());
    std::string caption = "Effect " + std::to_string(i + 1);
    if (def)
      caption += std::string(" (") + (def->stage == post::effect_stage::Scene ? "Scene" : "Final") + ")";
    auto drop = build_asset_slot(gs, slot_path + ".asset", caption, state.effect, "Effect", section_children, idx,
                                 state.effect.empty() ? std::string{} : "PostEffectAsset");
    post_drop_widgets_[wish_id_of(drop)] = i;

    for (auto [action, label, icon] : {std::tuple<const char*, const char*, const char*>{"up", "Move Up", "arrow_up"},
             {"down", "Move Down", "arrow_down"}, {"clear", "Clear Overrides", "undo"},
             {"remove", "Remove", "delete"}, {"solo", "Solo Up To", "visibility"}}) {
      if ((std::string(action) == "up" && i == 0) || (std::string(action) == "down" && i + 1 == count))
        continue;
      auto item = stamp_widget(gs, "MenuItem"_key, base_path + ".menu.effect" + std::to_string(i) + "_" + action);
      (*item)["label"_key] = std::string{label} + " Effect " + std::to_string(i + 1);
      (*item)["icon"_key] = wish_icon(icon);
      (*item)["order"_key] = menu_idx;
      post_menu_widgets_[wish_id_of(item)] = {i, action};
      (*menu_items)[static_cast<size_t>(menu_idx++)] = dynamic_ptr{item};
    }

    // enabled, weight, then each parameter at its effective value; an
    // overridden one is marked with "*". object_inspector reflects a
    // registered class's prototype, so the view is an instance of a class
    // registered per effect declaration and override set.
    std::string class_name = "PostEffectSlotView";
    if (def) {
      class_name += "_" + def->display_name;
      for (const post::param_def& param : def->params)
        class_name += "_" + param.name + std::to_string(param.components) + param.kind;
    }
    for (const auto& [pname, values] : state.param_overrides)
      class_name += "*" + pname; // overridden markers are part of the display names
    register_key_name(hash(class_name.c_str()), class_name);
    const key_t view_class{class_name};
    dynamic_ptr view = dynamic::create_instance("genie"_key, view_class);
    if (!view || view->as<key_t>(dynamic::CLASS).id != view_class.id) {
      auto proto = dynamic_ptr{view_class, {}};
      proto->addField("enabled"_rkey, field{true, attr<DisplayName>("Enabled")});
      proto->addField("weight"_rkey, field{1.0f, attr<DisplayName>("Weight"),
                                           attr<Description>("Blend with the effect's input (0 = off, 1 = full)."),
                                           attr<Range>(0.0, 1.0)});
      if (def) {
        for (const post::param_def& param : def->params) {
          const bool overridden = state.param_overrides.count(param.name) != 0;
          const std::string name = param.display_name + (overridden ? " *" : "");
          register_key_name(hash(param.name.c_str()), param.name);
          const key_t k{param.name};
          if (param.components == 1 && param.kind == "Enum" && !param.options.empty()) {
            Enum::table table;
            for (size_t o = 0; o < param.options.size(); ++o)
              table.push_back({param.options[o], static_cast<int32_t>(o)});
            proto->addField(k, field{int32_t{0}, attr<DisplayName>(name), attr<Description>(param.description),
                                     attr<Enum>(table)});
          } else if (param.components == 1 && param.kind == "Bool") {
            proto->addField(k, field{false, attr<DisplayName>(name), attr<Description>(param.description)});
          } else if (param.components == 1) {
            field f{0.0f, attr<DisplayName>(name), attr<Description>(param.description)};
            if (param.has_range)
              f.addAttribute(attr<Range>(param.min, param.max));
            proto->addField(k, std::move(f));
          } else {
            field f{std::vector<float>(static_cast<size_t>(param.components), 0.0f), attr<DisplayName>(name),
                    attr<Description>(param.description)};
            if (param.kind == "Color" && param.components >= 3)
              f.addAttribute(attr<ColorField>());
            proto->addField(k, std::move(f));
          }
        }
      }
      dynamic::addClass("genie"_key, std::move(proto), key_t{0U});
      view = dynamic::create_instance("genie"_key, view_class);
    }
    (*view)["enabled"_key] = state.enabled;
    (*view)["weight"_key] = state.weight;
    if (def) {
      for (size_t p = 0; p < def->params.size(); ++p) {
        const post::param_def& param = def->params[p];
        const std::array<float, 4> value = post::effective_param(*def, p, state);
        const key_t k{param.name};
        if (param.components == 1 && param.kind == "Enum" && !param.options.empty())
          (*view)[k] = static_cast<int32_t>(std::lround(value[0]));
        else if (param.components == 1 && param.kind == "Bool")
          (*view)[k] = value[0] > 0.5f;
        else if (param.components == 1)
          (*view)[k] = value[0];
        else
          (*view)[k] = std::vector<float>(value.begin(), value.begin() + param.components);
      }
    }
    auto oi = stamp_object_inspector(gs, slot_path + ".params");
    oi->set_target(gs, view);
    post_sections_.push_back(post_slot_section{i, oi, def});
    (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{oi};
    if (!def && !state.effect.empty()) {
      auto label = stamp_widget(gs, "Label"_key, slot_path + ".pending");
      (*label)["text"_key] = std::string{"Loading or invalid effect: skipped while rendering."};
      (*label)["wrap"_key] = true;
      (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{label};
    }
  }

  // Add: drop a project .postfx.json, or pick from the library.
  auto add = build_asset_slot(gs, base_path + ".effect_add", "Add Effect", std::string{}, "Effect", section_children,
                              idx);
  post_drop_widgets_[wish_id_of(add)] = -1;
  std::vector<std::string> paths{std::string{}};
  std::string items = "Add from library...";
  for (const post_effect_entry& e : list_post_effects(gs.resource_dir)) {
    paths.push_back(e.path);
    items += "\n" + e.category + ": " + e.display_name;
  }
  auto combo = stamp_widget(gs, "Combo"_key, base_path + ".effect_library");
  (*combo)["label"_key] = std::string{"Library"};
  (*combo)["items"_key] = items;
  (*combo)["value"_key] = int32_t{0};
  post_add_combos_[wish_id_of(combo)] = std::move(paths);
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{combo};
}

void inspector_window::commit_post_effects(context& gs, const std::function<void(camera_component& scratch)>& mutate) {
  if (!gs.editor_manager)
    return;
  auto selection = gs.editor_manager->current_selection();
  auto* obj = selection ? resolve_object(gs, *selection) : nullptr;
  auto* cam = obj ? dynamic_cast<camera_component*>(obj->find_component("CameraComponent"_key)) : nullptr;
  if (!cam)
    return;
  auto scratch = dynamic::instantiate<camera_component>("genie"_key, "CameraComponent"_key);
  (*scratch)["post_effects"_key] = cam->clone_effects();
  mutate(*scratch);
  dynamic fields;
  fields["post_effects"_key] = (*scratch)["post_effects"_key].as<dynamic_ptr>();
  gs.editor_manager->execute(
      gs, std::make_unique<set_field_command>(*selection, "post_effects"_key, std::move(fields), "CameraComponent"_key));
}

void inspector_window::on_post_param_changed(context& gs, const post_slot_section& section,
                                             const wish::object_inspector::field_edit& edit) {
  const field* value = edit.new_value.findField(edit.field_name);
  if (!value)
    return;
  field copy = *value;
  const int32_t slot = section.slot;
  std::string param_name;
  if (section.definition) {
    for (const post::param_def& p : section.definition->params)
      if (key_t{p.name}.id == edit.field_name.id)
        param_name = p.name;
  }
  commit_post_effects(gs, [&](camera_component& cam) {
    if (edit.field_name.id == "enabled"_key.id) {
      cam.set_effect_enabled(slot, copy.get_as<bool>());
    } else if (edit.field_name.id == "weight"_key.id) {
      cam.set_effect_weight(slot, copy.get_as<float>());
    } else if (!param_name.empty()) {
      std::vector<float> v;
      if (copy.is<std::vector<float>>())
        v = copy.as<std::vector<float>>();
      else if (copy.is<bool>())
        v = {copy.as<bool>() ? 1.0f : 0.0f};
      else
        v = {copy.get_as<float>()};
      cam.set_effect_param(slot, param_name, std::move(v));
    }
  });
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
