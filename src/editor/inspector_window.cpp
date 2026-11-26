// MIT License © 2026 Binary Dice Games
/// @file inspector_window.cpp
/// @brief Implementation of the InspectorWindow form.
#include "src/editor/inspector_window.hpp"

#include "src/assets/asset_manager.hpp"
#include "src/assets/atlas_asset.hpp"
#include "src/assets/material_asset.hpp"
#include "src/editor/editor_command.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/particle/particle_emitter_component.hpp"
#include "src/scene/animated_mesh_component.hpp"
#include "src/scene/component.hpp"
#include "src/scene/material_component.hpp"
#include "src/scene/object.hpp"
#include "src/server/genie_context.hpp"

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

template <typename Element>
key_t wish_id_of(const Element& element) {
  return element->template as<key_t>("__wish_id"_key);
}

/// @brief Look up a registered class's prototype directly (the same lookup
///        `dynamic::create_instance()` does internally, minus calling the
///        factory) -- used to enumerate a component class's fields, and to
///        resolve `DisplayName`s for section headers.
dynamic_ptr find_class_prototype(key_t ns, key_t klass) {
  auto lp = dynamic::getRegistry().rlock();
  auto ns_it = lp->find(ns);
  if (ns_it == lp->end())
    return {};
  auto cls_it = ns_it->second.find(klass);
  return cls_it != ns_it->second.end() ? cls_it->second : dynamic_ptr{};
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
        "header": { "type": "Label", "text": "No object selected." },
        "sections": { "type": "VerticalLayout" },
        "add_row": {
          "type": "HorizontalLayout",
          "spacing": 8.0,
          "children": {
            "add_combo": { "type": "Combo", "label": "" },
            "btn_add": { "type": "Button", "label": "Add Component", "width": 130 }
          }
        }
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
  tree.with("vbox.add_row.add_combo", [&](const auto& e) { add_combo_ptr_ = e; });
  tree.with("vbox.add_row.btn_add", [&](const auto& e) { btn_add_id_ = wish_id_of(e); });

  sess().ui_objects.merge(std::move(tree), internal_root_key_);

  auto& gs = static_cast<context&>(sess());
  if (gs.event_manager) {
    scene_changed_sub_ = gs.event_manager->subscribe("on_editor_scene_changed"_key, [this](const event&) {
      auto sess_lock = wish::context_wlock{*sync_ctx_};
      refresh_from_selection(static_cast<context&>(*sess_lock));
    });
    select_sub_ = gs.event_manager->subscribe("on_editor_select_object"_key, [this](const event&) {
      auto sess_lock = wish::context_wlock{*sync_ctx_};
      refresh_from_selection(static_cast<context&>(*sess_lock));
    });
  }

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
  auto widget = stamp_widget(gs, "Button"_key, field_path);
  (*widget)["label"_key] = display_name;
  (*widget)["drag_type"_key] = std::string{};
  (*widget)["drop_type"_key] = std::string{"GenieAsset"};
  material_image_widgets_[wish_id_of(widget)] = material_name;
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{widget};

  std::string current_ref = mat["image"_key].as<std::string>();
  auto value_label = stamp_widget(gs, "Label"_key, field_path + ".value");
  (*value_label)["text"_key] = "  Current: " + (current_ref.empty() ? "(none)" : current_ref);
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{value_label};
}

wish::ui_element_ptr inspector_window::build_object_section(context& gs, object& obj) {
  key_t obj_class = obj.as<key_t>(dynamic::CLASS);

  // Resolve the header's DisplayName from the object's own concrete class
  // (object_inspector's own set_target() does the full PARENT-chain field
  // walk internally, so this file no longer needs to).
  std::string header_label;
  if (auto proto = find_class_prototype("genie"_key, obj_class)) {
    if (const auto* dn = (*proto)[dynamic::CLASS].findAttribute<DisplayName>())
      header_label = dn->name();
  }
  if (header_label.empty()) {
    auto name = lookup_registered_key_name(obj_class.id);
    header_label = name ? *name : ("#" + std::to_string(obj_class.id));
  }

  std::string base_path = internal_root_key_ + ".vbox.sections.object";
  auto header = stamp_widget(gs, "VerticalLayout"_key, base_path);

  auto section_children = dynamic_ptr{key_t{0U}, {}};
  int32_t idx = 0;

  auto title = stamp_widget(gs, "Label"_key, base_path + ".title");
  (*title)["text"_key] = "Class: " + header_label;
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{title};

  auto oi = stamp_object_inspector(gs, base_path + ".fields");
  oi->set_target(gs, alias_ptr(&obj));
  sections_.push_back(inspector_section{std::nullopt, oi});
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{oi};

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

  // A plain VerticalLayout, not a TreeNode/CollapsingHeader -- see the class
  // doc comment's "No collapse/expand" section.
  auto header = stamp_widget(gs, "VerticalLayout"_key, base_path);

  auto section_children = dynamic_ptr{key_t{0U}, {}};
  int32_t idx = 0;

  auto title = stamp_widget(gs, "Label"_key, base_path + ".title");
  (*title)["text"_key] = header_label;
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{title};

  auto remove_btn = stamp_widget(gs, "Button"_key, base_path + ".remove");
  (*remove_btn)["label"_key] = "Remove Component";
  remove_buttons_[wish_id_of(remove_btn)] = component_class;
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{remove_btn};

  auto oi = stamp_object_inspector(gs, base_path + ".fields");
  oi->set_target(gs, alias_ptr(&comp));
  sections_.push_back(inspector_section{component_class, oi});
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{oi};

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

  // Drill one level into the resolved material_asset
  // (spec/09_editor/DESIGN.md's "Asset/material field editing" section):
  // MaterialComponent itself only has a plain string "material_name" field
  // above, with no dynamic_ptr for the generic drop-target machinery to hang
  // off of.
  if (component_class.id == "MaterialComponent"_key.id && gs.asset_manager) {
    if (auto* mat_comp = dynamic_cast<material_component*>(&comp)) {
      if (material_asset* mat = mat_comp->resolved_material(*gs.asset_manager)) {
        std::string material_name = mat_comp->get_as<std::string>("material_name"_key, "");
        build_material_section(gs, base_path, material_name, *mat, section_children, idx);
      }
    }
  }

  (*header)["children"_key] = section_children;
  return header;
}

void inspector_window::build_material_section(context& gs, const std::string& base_path,
    const std::string& material_name, material_asset& mat, dynamic_ptr& section_children, int32_t& idx) {
  auto separator = stamp_widget(gs, "Label"_key, base_path + ".matsep");
  (*separator)["text"_key] = "-- Material: " + material_name + " --";
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{separator};

  auto oi = stamp_object_inspector(gs, base_path + ".matfields");
  oi->set_target(gs, alias_ptr(&mat));
  material_ = material_section{"MaterialAsset"_key, material_name, oi};
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{oi};

  int32_t field_idx = 0;
  build_material_image_row(gs, base_path, field_idx, material_name, mat, section_children, idx);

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
      (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{widget};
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
      auto widget = stamp_widget(gs, "Button"_key, field_path);
      (*widget)["label"_key] = display_name + " (texture)";
      (*widget)["drag_type"_key] = std::string{};
      (*widget)["drop_type"_key] = std::string{"GenieAsset"};
      shader_texture_drop_widgets_[wish_id_of(widget)] =
          nested_asset_field_binding{material_name, "shader_textures"_key, field_key};
      (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{widget};

      auto current = f.get_as<dynamic_ptr>();
      std::string current_label = current ? current->get_as<std::string>("path"_key, "(unnamed)") : "(none)";
      auto value_label = stamp_widget(gs, "Label"_key, field_path + ".value");
      (*value_label)["text"_key] = "    Current: " + current_label;
      (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{value_label};
    });
  }
}

void inspector_window::focus_name_field(context& gs) {
  (void)gs;
  // Replaced by the header name field's focus_request in the Inspector
  // restyle (spec/21_editor_ux/PLAN.md step 9).
}

void inspector_window::refresh_from_selection(context& gs) {
  std::optional<object_ref> selection;
  if (gs.editor_manager)
    selection = gs.editor_manager->current_selection();

  object* obj = selection ? resolve_object(gs, *selection) : nullptr;

  (*header_ptr_)["text"_key] =
      obj ? ("Selected: " + obj->get_as<std::string>("name"_key, std::string{})) : std::string{"No object selected."};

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
  shader_param_widgets_.clear();
  shader_texture_drop_widgets_.clear();
  remove_buttons_.clear();

  auto* sections_children_p = sections_ptr_->findField<dynamic_ptr>("children"_key);
  if (!sections_children_p)
    return;
  auto& sections_children = *sections_children_p;
  sections_children->clear();

  std::unordered_set<key_t, key_t, key_t> attached_classes;
  int32_t section_idx = 0;
  if (obj) {
    // Object's own class + fields section, shown first, above the
    // per-component sections -- see build_object_section()'s doc comment.
    auto object_header = build_object_section(gs, *obj);
    (*sections_children)[static_cast<size_t>(section_idx)] = dynamic_ptr{object_header};
    ++section_idx;

    auto* comps = obj->findField<dynamic_ptr>("components"_key);
    if (comps && *comps) {
      (*comps)->forEachChild<component>([&](key_t class_key, component& comp) {
        attached_classes.insert(class_key);
        auto header = build_component_section(gs, class_key, comp);
        (*sections_children)[static_cast<size_t>(section_idx)] = dynamic_ptr{header};
        ++section_idx;
      });
    }
  }
  sections_ptr_->refresh_children_order();

  // Add-component list: every registered "genie" component class not
  // already attached, discovered by reflecting over the class registry --
  // never hardcoded.
  add_component_choices_.clear();
  std::string items;
  if (obj) {
    std::vector<std::pair<std::string, key_t>> choices;
    auto lp = dynamic::getRegistry().rlock();
    auto ns_it = lp->find("genie"_key);
    if (ns_it != lp->end()) {
      for (auto& [klass_key, proto] : ns_it->second) {
        if (!proto || attached_classes.count(klass_key))
          continue;
        if (proto->as<key_t>(dynamic::PARENT) != "Component"_key)
          continue;
        std::string label;
        if (const auto* dn = (*proto)[dynamic::CLASS].findAttribute<DisplayName>())
          label = dn->name();
        if (label.empty()) {
          auto name = lookup_registered_key_name(klass_key.id);
          label = name ? *name : ("#" + std::to_string(klass_key.id));
        }
        choices.emplace_back(std::move(label), klass_key);
      }
    }
    std::sort(choices.begin(), choices.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (auto& [label, klass_key] : choices) {
      if (!items.empty())
        items += '\n'; // separated, not terminated: no empty last option
      items += label;
      add_component_choices_.push_back(klass_key);
    }
  }
  (*add_combo_ptr_)["items"_key] = items;
  (*add_combo_ptr_)["value"_key] = int32_t{0};
}

// ── Event routing ─────────────────────────────────────────────────────────────

void inspector_window::on_field_changed(
    context& gs, const wish::object_inspector::field_edit& edit, std::optional<key_t> component_class) {
  if (!gs.editor_manager)
    return;
  auto selection = gs.editor_manager->current_selection();
  if (!selection)
    return;
  auto cmd = std::make_unique<set_field_command>(*selection, edit.field_name, edit.new_value, component_class);
  gs.editor_manager->execute(gs, std::move(cmd));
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
  gs.editor_manager->execute(gs, std::move(cmd));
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

void inspector_window::on_add_component_clicked(context& gs) {
  if (!gs.editor_manager)
    return;
  auto selection = gs.editor_manager->current_selection();
  if (!selection)
    return;
  int32_t idx = add_combo_ptr_->get_as<int32_t>("value"_key, 0);
  if (idx < 0 || static_cast<size_t>(idx) >= add_component_choices_.size())
    return;
  auto cmd = std::make_unique<add_component_command>(*selection, add_component_choices_[static_cast<size_t>(idx)]);
  gs.editor_manager->execute(gs, std::move(cmd));
}

void inspector_window::on_event(key_t widget_id, key_t event_name, const dynamic& payload) {
  event_manager_ptr em;
  {
    auto sess = wish::context_wlock{*sync_ctx_};
    auto& gs = static_cast<context&>(*sess);
    em = gs.event_manager;

    if (widget_id == window_id_ && event_name == "closed"_key) {
      remove_internal_objects();
      return;
    }

    if (event_name == "row_selected"_key || event_name == "row_activated"_key) {
      for (auto& sec : sections_)
        if (sec.inspector)
          sec.inspector->handle_row_event(widget_id, event_name, payload);
      if (material_ && material_->inspector)
        material_->inspector->handle_row_event(widget_id, event_name, payload);
    } else if (event_name == "changed"_key) {
      bool handled = false;
      for (auto& sec : sections_) {
        if (!sec.inspector)
          continue;
        if (auto edit = sec.inspector->handle_changed(widget_id, payload)) {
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
      if (!handled && material_image_widgets_.count(widget_id))
        on_material_image_dropped(gs, widget_id, payload);
      else if (!handled && shader_texture_drop_widgets_.count(widget_id))
        on_shader_texture_dropped(gs, widget_id, payload);
    } else if (event_name == "clicked"_key && remove_buttons_.count(widget_id)) {
      on_remove_component_clicked(gs, widget_id);
    } else if (widget_id == btn_add_id_ && event_name == "clicked"_key) {
      on_add_component_clicked(gs);
    }
  }
  // Lock released above -- safe to dispatch now (mirrors
  // hierarchy_window::on_event()'s own comment on why dispatching from
  // inside a render function would deadlock instead).
  if (em)
    em->dispatch({"on_editor_scene_changed"_key, "on_editor_select_object"_key});
}

// ── registration ──────────────────────────────────────────────────────────────

void register_inspector_window() {
  auto proto = dynamic_ptr{"InspectorWindow"_key, {}};
  // Runs (inside dispatch) before bison drops this window from the session's
  // object table -- on an explicit destroy and, crucially, on client
  // disconnect, where bison then clear()s the whole table: the nested
  // object_inspectors' entries in that same table must be erased here,
  // while it is intact, not from ~inspector_window() during the clear().
  proto->addMethod(
      "__destruct"_key, method{[](dynamic& self, const dynamic&) -> dynamic {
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
