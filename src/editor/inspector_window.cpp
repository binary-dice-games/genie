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

#include "src/bison/bison_print.hpp"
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
///        factory) -- used to enumerate a component class's fields, since
///        a live instance's own field map only contains explicitly-written
///        keys until first read (see `refresh_from_selection()`'s comment).
dynamic_ptr find_class_prototype(key_t ns, key_t klass) {
  auto lp = dynamic::getRegistry().rlock();
  auto ns_it = lp->find(ns);
  if (ns_it == lp->end())
    return {};
  auto cls_it = ns_it->second.find(klass);
  return cls_it != ns_it->second.end() ? cls_it->second : dynamic_ptr{};
}

/// @brief Short type label shown next to each field's display name.
const char* field_type_name(const field& f) {
  if (f.is<bool>())
    return "bool";
  if (f.is<int32_t>())
    return "int";
  if (f.is<float>())
    return "float";
  if (f.is<std::string>())
    return "string";
  if (f.is<key_t>())
    return "key";
  if (f.is<hash_t>())
    return "hash";
  if (f.is<dynamic_ptr>())
    return "object reference";
  return "array";
}

/// @brief Renders a shader parameter's `std::vector<float>` value as a
///        comma-separated string for editing in a plain `InputText` widget
///        -- `wish` has no dedicated multi-component-vector widget, and a
///        parameter is at most 4 floats (DESIGN.md material/shader system
///        section), so a single text field round-trips it without needing
///        N separate numeric widgets per parameter.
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
///        edit -- matches this file's existing "malformed input is a no-op
///        for the affected part, not an error" convention.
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

// pos_x/pos_y placed below hierarchy_window's own window (900,40,320x480)
// so the two don't default to overlapping (see render_window()'s
// ImGuiCond_FirstUseEver comment in hierarchy_window.cpp).
constexpr const char* kInspectorLayout = R"({
  "type": "Window",
  "title": "Inspector",
  "width": 340, "height": 300,
  "pos_x": 900, "pos_y": 540,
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

inspector_window::~inspector_window() {
  if (!sync_ctx_)
    return;
  auto do_unsubscribe = [&](const context& gs) {
    if (gs.event_manager) {
      gs.event_manager->unsubscribe(scene_changed_sub_);
      gs.event_manager->unsubscribe(select_sub_);
    }
  };
  // Same dispatch/non-dispatch branching as ~hierarchy_window() -- a
  // destructor is not always "outside dispatch" (bison::rmi::server's
  // disconnect-cleanup path destroys session objects while the session's
  // wlock is already held and detail::current_context is already set).
  if (wish::detail::current_context) {
    do_unsubscribe(static_cast<const context&>(*wish::detail::current_context));
  } else {
    auto sess = wish::context_rlock{*sync_ctx_};
    do_unsubscribe(static_cast<const context&>(*sess));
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
  wish::ui_element_ptr elem{dynamic::instantiate("wish"_key, klass)};
  auto& c = ctx();
  key_t id = rmi::shared::generate_id();
  c.put_object(id, elem);
  elem["__wish_id"_key] = id;
  dynamic_widget_ids_.push_back(id);
  gs.ui_objects[path] = elem;
  dynamic_widget_paths_.push_back(path);
  return elem;
}

void inspector_window::build_field_widget(context& gs, const std::string& base_path, int32_t& field_idx,
    key_t field_key, const field& proto_field, dynamic& target, std::optional<key_t> component_class,
    dynamic_ptr& section_children, int32_t& idx) {
  std::string display_name;
  if (const auto* dn = proto_field.findAttribute<DisplayName>())
    display_name = dn->name();
  else
    display_name = "#" + std::to_string(field_key.id);

  std::string description;
  if (const auto* desc = proto_field.findAttribute<Description>())
    description = desc->text();

  std::string widget_label = display_name + " (" + field_type_name(proto_field) + ")";
  std::string field_path = base_path + ".field" + std::to_string(field_idx++);

  // animated_mesh_component::"animation" (DESIGN.md §19.4): a dropdown of
  // the animations actually available in the referenced atlas image,
  // instead of the plain InputText the generic is<std::string>() branch
  // below would otherwise give it -- free-typing an animation name would
  // silently do nothing (animation_manager treats an unresolvable selection
  // as "no frames", DESIGN.md §19.3) with no feedback as to why.
  bool is_animation_field =
      component_class && component_class->id == "AnimatedMeshComponent"_key.id && field_key.id == "animation"_key.id;

  wish::ui_element_ptr widget;
  bool editable = true;
  if (is_animation_field) {
    std::vector<std::string> names;
    if (auto* anim_comp = dynamic_cast<animated_mesh_component*>(&target); anim_comp && gs.asset_manager) {
      if (atlas_asset* atlas = anim_comp->resolved_atlas(*gs.asset_manager))
        names = atlas->animation_names(anim_comp->base_name());
    }
    std::string current = target[field_key].as<std::string>();
    std::string items;
    int32_t selected_index = 0;
    for (size_t i = 0; i < names.size(); ++i) {
      items += names[i];
      items += '\n';
      if (names[i] == current)
        selected_index = static_cast<int32_t>(i);
    }
    widget = stamp_widget(gs, "Combo"_key, field_path);
    (*widget)["label"_key] = widget_label;
    (*widget)["items"_key] = items;
    (*widget)["value"_key] = selected_index;
    editable = false; // Routed through animation_combo_widgets_/on_animation_combo_changed() below instead.
    animation_combo_widgets_[wish_id_of(widget)] = field_binding{component_class, field_key};
  } else if (proto_field.is<bool>()) {
    widget = stamp_widget(gs, "Checkbox"_key, field_path);
    (*widget)["label"_key] = widget_label;
    (*widget)["value"_key] = target[field_key].as<bool>();
  } else if (proto_field.is<int32_t>()) {
    widget = stamp_widget(gs, "InputInt"_key, field_path);
    (*widget)["label"_key] = widget_label;
    (*widget)["value"_key] = target[field_key].as<int32_t>();
  } else if (proto_field.is<float>()) {
    widget = stamp_widget(gs, "InputFloat"_key, field_path);
    (*widget)["label"_key] = widget_label;
    (*widget)["value"_key] = target[field_key].as<float>();
  } else if (proto_field.is<std::string>()) {
    widget = stamp_widget(gs, "InputText"_key, field_path);
    (*widget)["label"_key] = widget_label;
    (*widget)["value"_key] = target[field_key].as<std::string>();
  } else if (proto_field.is<dynamic_ptr>()) {
    // Asset-reference field: a drop target (see CLAUDE.md's Asset Window /
    // src/editor/DESIGN.md), not an editable widget in the field_widgets_
    // sense -- a drop resolves through on_asset_dropped()/asset_manager::
    // load() instead of a "changed" event, so this branch registers into
    // drop_targets_ directly and leaves editable false (skips the
    // field_widgets_ registration below). The button's own "label" stays
    // exactly "<DisplayName> (<type>)", matching every other field
    // widget's contract -- the currently-referenced asset's name is a
    // separate secondary Label, the same shape as the field's optional
    // Description line below.
    editable = false;
    widget = stamp_widget(gs, "Button"_key, field_path);
    (*widget)["label"_key] = widget_label;
    (*widget)["drop_type"_key] = std::string{"GenieAsset"};
    drop_targets_[wish_id_of(widget)] = field_binding{component_class, field_key};
  } else if (const auto* pc = proto_field.findAttribute<ParticleCurve>()) {
    // A ParticleCurve-tagged std::vector<float> field (milestone (g),
    // src/particle/DESIGN.md) -- checked before the generic
    // is<std::vector<float>>() branch below, the same ordering reason
    // is_animation_field is checked before is<std::string>() above: the
    // attribute must intercept before the field's raw C++ type falls
    // through to its default widget.
    widget = stamp_widget(gs, "CurveEditor"_key, field_path);
    (*widget)["keyframes"_key] = target[field_key].get_as<std::vector<float>>();
    (*widget)["value_components"_key] = pc->value_components();
    (*widget)["stride"_key] = 1 + pc->value_components();
    (*widget)["interpolation"_key] = pc->mode() == curve_interpolation::step ? "Step"_key : "Linear"_key;
    (*widget)["domain_max"_key] = pc->domain_max();
    (*widget)["value_min"_key] = pc->value_min();
    (*widget)["value_max"_key] = pc->value_max();
    (*widget)["target_component_class"_key] = component_class ? *component_class : key_t{0U};
    (*widget)["target_field"_key] = field_key;
    (*widget)["label"_key] = widget_label;
    // Commits directly via set_field_command in render_curve_editor()
    // (genie_ui_renderer.cpp), not through field_widgets_/on_field_changed()
    // -- mirrors the transform gizmo's identical direct-commit choice.
    editable = false;
  } else if (proto_field.is<std::vector<float>>()) {
    // A single-vector field (`vec2`/`color3`/`color4`, e.g. pose_component::
    // "position"/"scale" -- src/math/DESIGN.md) is stored as a flat
    // `std::vector<float>` the same as a shader parameter (see
    // build_material_fields()'s own "shader_params" handling below), so it
    // gets the same comma-separated-text-field editor -- wish has no
    // dedicated multi-component-vector widget.
    widget = stamp_widget(gs, "InputText"_key, field_path);
    (*widget)["label"_key] = widget_label;
    (*widget)["value"_key] = floats_to_text(target[field_key].get_as<std::vector<float>>());
  } else {
    editable = false;
    std::string value_text;
    if (proto_field.is<key_t>())
      value_text = "#" + std::to_string(target[field_key].as<key_t>().id);
    else if (proto_field.is<hash_t>())
      value_text = "#" + std::to_string(target[field_key].as<hash_t>());
    else
      value_text = "(unsupported)";
    widget = stamp_widget(gs, "Label"_key, field_path);
    (*widget)["text"_key] = widget_label + ": " + value_text;
  }

  if (editable)
    field_widgets_[wish_id_of(widget)] = field_binding{component_class, field_key};
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{widget};

  if (proto_field.is<dynamic_ptr>()) {
    auto current = target[field_key].as<dynamic_ptr>();
    // asset::"name" is a key_t (a hash of the resolved lookup path, see
    // src/assets/asset.hpp) -- not convertible to std::string, and get_as()
    // throws on an incompatible stored type rather than falling back to
    // the default. asset_manager::load() also stores the original human-
    // readable path string in "path", which is what this label wants.
    std::string current_label = current ? current->get_as<std::string>("path"_key, "(unnamed)") : "(none)";
    auto value_label = stamp_widget(gs, "Label"_key, field_path + ".value");
    (*value_label)["text"_key] = "  Current: " + current_label;
    (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{value_label};
  }

  if (!description.empty()) {
    auto desc_label = stamp_widget(gs, "Label"_key, field_path + ".desc");
    (*desc_label)["text"_key] = "  " + description;
    (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{desc_label};
  }
}

wish::ui_element_ptr inspector_window::build_object_section(context& gs, object& obj) {
  key_t obj_class = obj.as<key_t>(dynamic::CLASS);

  // Walk the instance's own class up through PARENT to the root, collecting
  // each level's prototype -- base_to_derived order after the reverse
  // below. See build_field_widget()'s caller-side comment on why this
  // walk exists (proto->forEach() alone only sees one class node's own
  // directly-registered fields).
  std::vector<dynamic_ptr> chain;
  {
    key_t cur = obj_class;
    while (cur.id != 0U) {
      auto proto = find_class_prototype("genie"_key, cur);
      if (!proto)
        break;
      chain.push_back(proto);
      cur = proto->as<key_t>(dynamic::PARENT);
    }
  }
  std::reverse(chain.begin(), chain.end());

  std::string header_label;
  if (!chain.empty()) {
    if (const auto* dn = (*chain.back())[dynamic::CLASS].findAttribute<DisplayName>())
      header_label = dn->name();
  }
  if (header_label.empty()) {
    auto names = build_display_dict();
    auto it = names.find(obj_class.id);
    header_label = it != names.end() ? it->second : ("#" + std::to_string(obj_class.id));
  }

  std::string base_path = internal_root_key_ + ".vbox.sections.object";
  auto header = stamp_widget(gs, "VerticalLayout"_key, base_path);

  auto section_children = dynamic_ptr{key_t{0U}, {}};
  int32_t idx = 0;

  auto title = stamp_widget(gs, "Label"_key, base_path + ".title");
  (*title)["text"_key] = "Class: " + header_label;
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{title};

  // "components"/"children" are structural -- already represented by the
  // per-component sections built below (refresh_from_selection()) and by
  // the Hierarchy window's own tree, not raw editable fields here.
  static const std::unordered_set<key_t, key_t, key_t> kStructuralFields{"components"_key, "children"_key};

  // Merge every chain level's own fields by key, base-to-derived (a
  // derived level's field description wins on a collision, matching
  // bison's own override semantics), preserving first-seen order.
  std::vector<key_t> field_order;
  std::unordered_map<key_t, const field*, key_t, key_t> field_by_key;
  for (auto& proto : chain) {
    proto->forEach([&](key_t field_key, const field& f) {
      if (field_key == dynamic::CLASS || field_key == dynamic::PARENT || field_key == dynamic::NAMESPACE)
        return;
      if (kStructuralFields.count(field_key))
        return;
      if (!field_by_key.count(field_key))
        field_order.push_back(field_key);
      field_by_key[field_key] = &f;
    });
  }

  int32_t field_idx = 0;
  for (key_t field_key : field_order)
    build_field_widget(
        gs, base_path, field_idx, field_key, *field_by_key[field_key], obj, std::nullopt, section_children, idx);

  (*header)["children"_key] = section_children;
  return header;
}

wish::ui_element_ptr inspector_window::build_component_section(
    context& gs, key_t component_class, component& comp, const std::unordered_map<hash_t, std::string>& names) {
  auto proto = find_class_prototype("genie"_key, component_class);

  std::string header_label;
  if (proto) {
    if (const auto* dn = (*proto)[dynamic::CLASS].findAttribute<DisplayName>())
      header_label = dn->name();
  }
  if (header_label.empty()) {
    auto it = names.find(component_class.id);
    header_label = it != names.end() ? it->second : ("#" + std::to_string(component_class.id));
  }

  std::string base_path =
      internal_root_key_ + ".vbox.sections.c" + std::to_string(component_class.id);

  // A plain VerticalLayout, not a TreeNode/CollapsingHeader: both were
  // tried and both produce a self-sustaining open/close oscillation under
  // this render pipeline (ImGui::TreeNodeEx()/CollapsingHeader() reporting
  // a spurious state flip on nearly every render of a freshly-rebuilt
  // element, confirmed via direct instrumentation -- not something fixable
  // from genie's side without changing wish's own renderer, which is out
  // of scope here). Every component's fields are always shown; no
  // collapse/expand for component sections in this iteration -- see
  // src/editor/DESIGN.md.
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

  if (proto) {
    int32_t field_idx = 0;
    proto->forEach([&](key_t field_key, const field& proto_field) {
      if (field_key == dynamic::CLASS || field_key == dynamic::PARENT || field_key == dynamic::NAMESPACE)
        return;
      build_field_widget(gs, base_path, field_idx, field_key, proto_field, comp, component_class, section_children, idx);
    });
  }

  // Drill one level into the resolved material_asset (DESIGN.md material/
  // shader system section; closes src/editor/DESIGN.md's previously-open
  // "Inspector never drills into a referenced asset" gap): MaterialComponent
  // itself only has a plain string "material_name" field above, with no
  // dynamic_ptr for the generic drop-target machinery to hang off of.
  if (component_class.id == "MaterialComponent"_key.id && gs.asset_manager) {
    if (auto* mat_comp = dynamic_cast<material_component*>(&comp)) {
      if (material_asset* mat = mat_comp->resolved_material(*gs.asset_manager)) {
        std::string material_name = mat_comp->get_as<std::string>("material_name"_key, "");
        build_material_fields(gs, base_path, material_name, *mat, section_children, idx);
      }
    }
  }

  (*header)["children"_key] = section_children;
  return header;
}

void inspector_window::build_material_fields(context& gs, const std::string& base_path,
    const std::string& material_name, material_asset& mat, dynamic_ptr& section_children, int32_t& idx) {
  auto proto = find_class_prototype("genie"_key, "MaterialAsset"_key);
  if (!proto)
    return;

  auto separator = stamp_widget(gs, "Label"_key, base_path + ".matsep");
  (*separator)["text"_key] = "-- Material: " + material_name + " --";
  (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{separator};

  int32_t field_idx = 0;

  proto->forEach([&](key_t field_key, const field& proto_field) {
    if (field_key == dynamic::CLASS || field_key == dynamic::PARENT || field_key == dynamic::NAMESPACE)
      return;

    std::string display_name;
    if (const auto* dn = proto_field.findAttribute<DisplayName>())
      display_name = dn->name();
    else
      display_name = "#" + std::to_string(field_key.id);

    std::string description;
    if (const auto* desc = proto_field.findAttribute<Description>())
      description = desc->text();

    std::string widget_label = "  " + display_name + " (" + field_type_name(proto_field) + ")";
    std::string field_path = base_path + ".matfield" + std::to_string(field_idx++);
    bool is_shader_name = field_key.id == "shader_name"_key.id;
    bool is_image_field = field_key.id == "image"_key.id;

    wish::ui_element_ptr widget;
    bool editable = true;
    if (proto_field.is<bool>()) {
      widget = stamp_widget(gs, "Checkbox"_key, field_path);
      (*widget)["label"_key] = widget_label;
      (*widget)["value"_key] = mat[field_key].as<bool>();
    } else if (proto_field.is<int32_t>()) {
      widget = stamp_widget(gs, "InputInt"_key, field_path);
      (*widget)["label"_key] = widget_label;
      (*widget)["value"_key] = mat[field_key].as<int32_t>();
    } else if (proto_field.is<float>()) {
      widget = stamp_widget(gs, "InputFloat"_key, field_path);
      (*widget)["label"_key] = widget_label;
      (*widget)["value"_key] = mat[field_key].as<float>();
    } else if (is_image_field) {
      // A "<atlas path>#<image name>" reference should be drag-assigned
      // from the Asset window's atlas-image tiles (drag_class
      // "AtlasImage"), not hand-typed -- a drop-target Button, same shape
      // as the dynamic_ptr branch below, not the plain InputText the
      // generic is<std::string>() branch would otherwise give it. Routed
      // through set_material_image_command (on_material_image_dropped()),
      // not set_asset_field_command: only material_asset::set_image()
      // invalidates the resolved-atlas cache.
      editable = false;
      widget = stamp_widget(gs, "Button"_key, field_path);
      (*widget)["label"_key] = widget_label;
      (*widget)["drop_type"_key] = std::string{"GenieAsset"};
      material_image_widgets_[wish_id_of(widget)] = material_name;
    } else if (proto_field.is<std::string>()) {
      widget = stamp_widget(gs, "InputText"_key, field_path);
      (*widget)["label"_key] = widget_label;
      (*widget)["value"_key] = mat[field_key].as<std::string>();
    } else if (proto_field.is<dynamic_ptr>()) {
      // Same drop-target shape as build_component_section()'s own
      // is<dynamic_ptr>() branch -- see its comment.
      editable = false;
      widget = stamp_widget(gs, "Button"_key, field_path);
      (*widget)["label"_key] = widget_label;
      (*widget)["drop_type"_key] = std::string{"GenieAsset"};
      asset_drop_targets_[wish_id_of(widget)] =
          asset_field_binding{"MaterialAsset"_key, material_name, std::nullopt, field_key};
    } else if (proto_field.is<std::vector<float>>()) {
      // A single-vector field (material_asset::"color", a color4) -- same
      // comma-separated-text-field editor as build_field_widget()'s own
      // std::vector<float> branch; see its comment.
      widget = stamp_widget(gs, "InputText"_key, field_path);
      (*widget)["label"_key] = widget_label;
      (*widget)["value"_key] = floats_to_text(mat[field_key].get_as<std::vector<float>>());
    } else {
      editable = false;
      widget = stamp_widget(gs, "Label"_key, field_path);
      (*widget)["text"_key] = widget_label + ": (unsupported)";
    }

    if (editable) {
      if (is_shader_name)
        material_shader_widgets_[wish_id_of(widget)] = material_name;
      else
        asset_field_widgets_[wish_id_of(widget)] =
            asset_field_binding{"MaterialAsset"_key, material_name, std::nullopt, field_key};
    }
    (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{widget};

    if (proto_field.is<dynamic_ptr>()) {
      auto current = mat[field_key].as<dynamic_ptr>();
      std::string current_label = current ? current->get_as<std::string>("path"_key, "(unnamed)") : "(none)";
      auto value_label = stamp_widget(gs, "Label"_key, field_path + ".value");
      (*value_label)["text"_key] = "    Current: " + current_label;
      (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{value_label};
    } else if (is_image_field) {
      std::string current_ref = mat[field_key].as<std::string>();
      auto value_label = stamp_widget(gs, "Label"_key, field_path + ".value");
      (*value_label)["text"_key] = "    Current: " + (current_ref.empty() ? "(none)" : current_ref);
      (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{value_label};
    }

    if (!description.empty()) {
      auto desc_label = stamp_widget(gs, "Label"_key, field_path + ".desc");
      (*desc_label)["text"_key] = "    " + description;
      (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{desc_label};
    }
  });

  // "shader_params": one InputText per Custom-usage shader_param_desc slot
  // the currently assigned shader declares (material_asset::
  // rebuild_shader_bindings()), edited as a comma-separated float list
  // (floats_to_text()/text_to_floats()) since wish has no dedicated
  // multi-component-vector widget.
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
      (*widget)["label"_key] = "  " + display_name + " (param)";
      (*widget)["value"_key] = floats_to_text(f.get_as<std::vector<float>>());
      asset_field_widgets_[wish_id_of(widget)] =
          asset_field_binding{"MaterialAsset"_key, material_name, "shader_params"_key, field_key};
      (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{widget};
    });
  }

  // "shader_textures": one drop-target Button per additional
  // shader_texture_desc slot the currently assigned shader declares,
  // appended after this material's own fixed albedo/normal/depth textures
  // (see shader_texture_desc's doc comment).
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
      std::string widget_label = "  " + display_name + " (texture)";
      auto widget = stamp_widget(gs, "Button"_key, field_path);
      (*widget)["label"_key] = widget_label;
      (*widget)["drop_type"_key] = std::string{"GenieAsset"};
      asset_drop_targets_[wish_id_of(widget)] =
          asset_field_binding{"MaterialAsset"_key, material_name, "shader_textures"_key, field_key};
      (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{widget};

      auto current = f.get_as<dynamic_ptr>();
      std::string current_label = current ? current->get_as<std::string>("path"_key, "(unnamed)") : "(none)";
      auto value_label = stamp_widget(gs, "Label"_key, field_path + ".value");
      (*value_label)["text"_key] = "    Current: " + current_label;
      (*section_children)[static_cast<size_t>(idx++)] = dynamic_ptr{value_label};
    });
  }
}

void inspector_window::refresh_from_selection(context& gs) {
  std::optional<object_ref> selection;
  if (gs.editor_manager)
    selection = gs.editor_manager->current_selection();

  object* obj = selection ? resolve_object(gs, *selection) : nullptr;

  (*header_ptr_)["text"_key] =
      obj ? ("Selected: " + obj->get_as<std::string>("name"_key, std::string{})) : std::string{"No object selected."};

  // Erase the previous rebuild's dynamic widgets before creating fresh ones
  // -- see dynamic_widget_ids_/dynamic_widget_paths_'s doc comments.
  auto& c = ctx();
  for (key_t old_id : dynamic_widget_ids_)
    c.objects.erase(old_id.id);
  dynamic_widget_ids_.clear();
  for (const auto& old_path : dynamic_widget_paths_)
    gs.ui_objects.erase(old_path);
  dynamic_widget_paths_.clear();
  field_widgets_.clear();
  drop_targets_.clear();
  asset_field_widgets_.clear();
  asset_drop_targets_.clear();
  material_shader_widgets_.clear();
  material_image_widgets_.clear();
  animation_combo_widgets_.clear();
  remove_buttons_.clear();

  auto* sections_children_p = sections_ptr_->findField<dynamic_ptr>("children"_key);
  if (!sections_children_p)
    return;
  auto& sections_children = *sections_children_p;
  sections_children->clear();

  auto names = build_display_dict();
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
        auto header = build_component_section(gs, class_key, comp, names);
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
          auto it = names.find(klass_key.id);
          label = it != names.end() ? it->second : ("#" + std::to_string(klass_key.id));
        }
        choices.emplace_back(std::move(label), klass_key);
      }
    }
    std::sort(choices.begin(), choices.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (auto& [label, klass_key] : choices) {
      items += label;
      items += '\n';
      add_component_choices_.push_back(klass_key);
    }
  }
  (*add_combo_ptr_)["items"_key] = items;
  (*add_combo_ptr_)["value"_key] = int32_t{0};
}

// ── Event routing ─────────────────────────────────────────────────────────────

void inspector_window::on_field_changed(context& gs, key_t widget_id, const dynamic& payload) {
  auto it = field_widgets_.find(widget_id);
  if (it == field_widgets_.end() || !gs.editor_manager)
    return;
  auto selection = gs.editor_manager->current_selection();
  if (!selection)
    return;
  auto* obj = resolve_object(gs, *selection);
  if (!obj)
    return;
  dynamic* target = obj;
  if (it->second.component_class) {
    auto* comp = obj->find_component(*it->second.component_class);
    if (!comp)
      return;
    target = comp;
  }

  const auto& current = (*target)[it->second.field_name];
  dynamic new_value;
  if (current.is<bool>())
    new_value[it->second.field_name] = payload.as<bool>("value"_key);
  else if (current.is<int32_t>())
    new_value[it->second.field_name] = payload.as<int32_t>("value"_key);
  else if (current.is<float>())
    new_value[it->second.field_name] = payload.as<float>("value"_key);
  else if (current.is<std::string>())
    new_value[it->second.field_name] = payload.as<std::string>("value"_key);
  else if (current.is<std::vector<float>>())
    new_value[it->second.field_name] =
        text_to_floats(payload.as<std::string>("value"_key), current.get_as<std::vector<float>>().size());
  else
    return;

  auto cmd = std::make_unique<set_field_command>(
      *selection, it->second.field_name, std::move(new_value), it->second.component_class);
  gs.editor_manager->execute(gs, std::move(cmd));
}

void inspector_window::on_asset_dropped(context& gs, key_t widget_id, const dynamic& payload) {
  auto it = drop_targets_.find(widget_id);
  if (it == drop_targets_.end() || !gs.editor_manager || !gs.asset_manager)
    return;
  auto selection = gs.editor_manager->current_selection();
  if (!selection)
    return;
  auto* obj = resolve_object(gs, *selection);
  if (!obj)
    return;
  if (it->second.component_class && !obj->find_component(*it->second.component_class))
    return;

  // AssetWindow's drag_payload convention (src/editor/DESIGN.md): "<asset
  // class>|<sandboxed path>", with an empty class for a browsable-but-not-
  // yet-assignable file type (no dynamic_ptr field to point at) -- a no-op
  // here rather than an error, matching the rest of this file's "malformed
  // input silently does nothing" handling (e.g. on_field_changed()'s own
  // unrecognized-type return).
  std::string raw = payload.as<std::string>("payload"_key);
  auto sep = raw.find('|');
  if (sep == std::string::npos || sep == 0)
    return;
  key_t asset_class{raw.substr(0, sep)};
  std::string path = raw.substr(sep + 1);
  if (path.empty())
    return;

  auto loaded = gs.asset_manager->load(path, asset_class);
  if (!loaded)
    return;

  dynamic new_value;
  new_value[it->second.field_name] = std::static_pointer_cast<dynamic>(loaded);
  auto cmd = std::make_unique<set_field_command>(
      *selection, it->second.field_name, std::move(new_value), it->second.component_class);
  gs.editor_manager->execute(gs, std::move(cmd));
}

dynamic* inspector_window::resolve_asset_field_target(context& gs, const asset_field_binding& binding) {
  if (!gs.asset_manager)
    return nullptr;
  asset_ptr a = gs.asset_manager->find(binding.asset_name, binding.asset_class);
  if (!a)
    return nullptr;
  dynamic* target = a.get();
  if (binding.nested_field) {
    auto* nested = target->findField<dynamic_ptr>(*binding.nested_field);
    if (!nested || !*nested)
      return nullptr;
    target = nested->get();
  }
  return target;
}

void inspector_window::on_asset_field_changed(context& gs, key_t widget_id, const dynamic& payload) {
  auto it = asset_field_widgets_.find(widget_id);
  if (it == asset_field_widgets_.end() || !gs.editor_manager)
    return;
  dynamic* target_dyn = resolve_asset_field_target(gs, it->second);
  if (!target_dyn)
    return;

  const auto& current = (*target_dyn)[it->second.field_name];
  dynamic new_value;
  if (current.is<bool>())
    new_value[it->second.field_name] = payload.as<bool>("value"_key);
  else if (current.is<int32_t>())
    new_value[it->second.field_name] = payload.as<int32_t>("value"_key);
  else if (current.is<float>())
    new_value[it->second.field_name] = payload.as<float>("value"_key);
  else if (current.is<std::string>())
    new_value[it->second.field_name] = payload.as<std::string>("value"_key);
  else if (current.is<std::vector<float>>())
    new_value[it->second.field_name] =
        text_to_floats(payload.as<std::string>("value"_key), current.get_as<std::vector<float>>().size());
  else
    return;

  auto cmd = std::make_unique<set_asset_field_command>(it->second.asset_class, it->second.asset_name,
      it->second.field_name, std::move(new_value), it->second.nested_field);
  gs.editor_manager->execute(gs, std::move(cmd));
}

void inspector_window::on_asset_field_dropped(context& gs, key_t widget_id, const dynamic& payload) {
  auto it = asset_drop_targets_.find(widget_id);
  if (it == asset_drop_targets_.end() || !gs.editor_manager || !gs.asset_manager)
    return;

  // Same drag_payload convention/malformed-input handling as
  // on_asset_dropped() -- see its comment.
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
  auto cmd = std::make_unique<set_asset_field_command>(it->second.asset_class, it->second.asset_name,
      it->second.field_name, std::move(new_value), it->second.nested_field);
  gs.editor_manager->execute(gs, std::move(cmd));
}

void inspector_window::on_material_shader_changed(context& gs, key_t widget_id, const dynamic& payload) {
  auto it = material_shader_widgets_.find(widget_id);
  if (it == material_shader_widgets_.end() || !gs.editor_manager)
    return;
  auto cmd = std::make_unique<set_material_shader_command>(it->second, payload.as<std::string>("value"_key));
  gs.editor_manager->execute(gs, std::move(cmd));
}

void inspector_window::on_material_image_dropped(context& gs, key_t widget_id, const dynamic& payload) {
  auto it = material_image_widgets_.find(widget_id);
  if (it == material_image_widgets_.end() || !gs.editor_manager)
    return;

  // Same "<class>|<path>" drag_payload convention every other drop target
  // in this file uses (see on_asset_dropped()'s comment), but the class
  // here is "AtlasImage" (asset_window.cpp's drag_class for one atlas
  // image tile) and <path> is already the full "<atlas path>#<image name>"
  // reference material_asset::"image" stores directly -- unlike
  // on_asset_dropped()/on_asset_field_dropped(), this never calls
  // asset_manager->load(): there is no dynamic_ptr to eagerly resolve, the
  // reference is a lazily-resolved name just like material_name/shader_name
  // (material_asset::resolved_atlas()'s own doc comment explains why it
  // uses load() itself instead of expecting a prior eager load here).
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
    if (event_name == "changed"_key && field_widgets_.count(widget_id)) {
      on_field_changed(gs, widget_id, payload);
    } else if (event_name == "changed"_key && material_shader_widgets_.count(widget_id)) {
      on_material_shader_changed(gs, widget_id, payload);
    } else if (event_name == "changed"_key && asset_field_widgets_.count(widget_id)) {
      on_asset_field_changed(gs, widget_id, payload);
    } else if (event_name == "changed"_key && animation_combo_widgets_.count(widget_id)) {
      on_animation_combo_changed(gs, widget_id, payload);
    } else if (event_name == "dropped"_key && drop_targets_.count(widget_id)) {
      on_asset_dropped(gs, widget_id, payload);
    } else if (event_name == "dropped"_key && asset_drop_targets_.count(widget_id)) {
      on_asset_field_dropped(gs, widget_id, payload);
    } else if (event_name == "dropped"_key && material_image_widgets_.count(widget_id)) {
      on_material_image_dropped(gs, widget_id, payload);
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
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("InspectorWindow"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Unity-style property inspector: shows every component attached to the "
                        "currently selected object and its fields (via reflection over the class "
                        "registry, never hardcoded), and lets the user add/remove components. "
                        "See src/editor/DESIGN.md."));
  dynamic::addClass(
      "genie"_key,
      std::move(proto),
      key_t{0U},
      dynamic::make_factory<inspector_window>("genie"_key, "InspectorWindow"_key));
}

} // namespace bdg::genie
