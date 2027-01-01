// MIT License © 2026 Binary Dice Games
/// @file object_templates.cpp
/// @brief Loads object creation templates from JSON and instantiates them as
///        undoable editor commands.
#include "src/editor/object_templates.hpp"
#include "src/assets/asset_ref.hpp"
#include "src/extensions/extension_host.hpp"
#include "src/server/scene_manager.hpp"

#include "src/editor/editor_icons.hpp"
#include "src/editor/editor_manager.hpp"
#include "src/editor/layer_commands.hpp"
#include "src/editor/scene_path.hpp"
#include "src/game_ui/ui_widget_recipes.hpp"
#include "src/editor/prefab_commands.hpp"
#include "src/logging/genie_log.hpp"
#include "src/rmi/shared/ids.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/scene/sketch_layer.hpp"
#include "src/server/genie_context.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <iterator>

namespace bdg::genie {

using namespace bdg::bison;

namespace {

// Built-in templates. Edit `<project>/editor/object_templates.json` (same
// format) to replace them without rebuilding.
const char* const kBuiltinJson = R"JSON({
  "templates": [
    { "name": "Empty", "category": "General" },
    { "name": "Sprite", "category": "2D", "icon": "sprite",
      "components": [
        { "class": "PoseComponent" },
        { "class": "SpriteComponent", "fields": { "width": 100, "height": 100 } } ] },
    { "name": "Text", "category": "2D", "icon": "text",
      "components": [
        { "class": "PoseComponent" },
        { "class": "TextComponent",
          "fields": { "width": 200, "height": 60, "font_size": 24, "text": "Text" } } ] },
    { "name": "Tilemap", "category": "2D", "icon": "tilemap",
      "components": [
        { "class": "PoseComponent" },
        { "class": "TilemapComponent" } ] },
    { "name": "Point Light", "category": "Lighting", "icon": "light",
      "components": [
        { "class": "PoseComponent" },
        { "class": "LightComponent",
          "fields": { "light_type": "Point", "intensity": 1.0, "range": 300 } } ] },
    { "name": "Spot Light", "category": "Lighting", "icon": "light",
      "components": [
        { "class": "PoseComponent" },
        { "class": "LightComponent",
          "fields": { "light_type": "Point", "intensity": 1.0, "range": 300, "inner_range": 30,
                      "outer_angle": 90, "inner_angle": 45, "cast_shadows": false } } ] },
    { "name": "Directional Light", "category": "Lighting", "icon": "light",
      "components": [
        { "class": "PoseComponent" },
        { "class": "LightComponent", "fields": { "light_type": "Directional", "intensity": 1.0 } } ] },
    { "name": "Light Occluder", "category": "Lighting", "icon": "block",
      "components": [
        { "class": "PoseComponent" },
        { "class": "OccluderComponent",
          "fields": { "source": "Footprint", "footprint_width": 64, "footprint_depth": 16 } } ] },
    { "name": "Cull Volume", "category": "Rendering", "icon": "cull_volume",
      "components": [
        { "class": "PoseComponent" },
        { "class": "CullVolumeComponent" } ] },
    { "name": "Viewer", "category": "Gameplay", "icon": "camera",
      "components": [
        { "class": "PoseComponent" },
        { "class": "VisionComponent" } ] },
    { "name": "Sound Emitter", "category": "Audio", "icon": "audio_source",
      "components": [
        { "class": "PoseComponent" },
        { "class": "AudioSourceComponent" } ] },
    { "name": "Audio Listener", "category": "Audio", "icon": "listener",
      "components": [
        { "class": "PoseComponent" },
        { "class": "AudioListenerComponent" } ] },
    { "name": "Rigidbody", "category": "Physics", "icon": "rigidbody",
      "components": [
        { "class": "PoseComponent" },
        { "class": "SpriteComponent", "fields": { "width": 100, "height": 100 } },
        { "class": "RigidbodyComponent" } ] },
    { "name": "Trigger Volume", "category": "Physics", "icon": "trigger",
      "components": [
        { "class": "PoseComponent" },
        { "class": "TriggerComponent" } ] },
    { "name": "Patrol", "category": "Gameplay", "icon": "path",
      "components": [
        { "class": "PoseComponent" },
        { "class": "PathFollowerComponent" } ] },
    { "name": "Particle Emitter", "category": "Effects", "icon": "particles",
      "components": [
        { "class": "PoseComponent" },
        { "class": "ParticleEmitterComponent", "fields": { "curve_time": "Life" } } ] },
    { "name": "Camera", "category": "Camera", "icon": "camera",
      "components": [
        { "class": "PoseComponent" },
        { "class": "CameraComponent" } ] }
  ]
})JSON";

/// @brief The icon of built-in UI widget @p name: "Scroll View (Horizontal)"
///        is `ui_scroll_view_horizontal`. Text and Image reuse the 2D icons.
std::string ui_widget_icon(const std::string& name) {
  if (name == "Text")
    return genie_icon("text");
  if (name == "Image")
    return genie_icon("sprite");
  std::string stem = "ui";
  bool word_start = true;
  for (const char ch : name) {
    const auto c = static_cast<unsigned char>(ch);
    if (!std::isalnum(c)) {
      word_start = true;
      continue;
    }
    if (word_start)
      stem += '_';
    word_start = false;
    stem += static_cast<char>(std::tolower(c));
  }
  return genie_icon(stem);
}

std::vector<float> parse_hex_color(const std::string& s) {
  if ((s.size() != 7 && s.size() != 9) || s[0] != '#')
    return {};
  std::vector<float> out;
  for (size_t i = 1; i + 1 < s.size() + 1; i += 2) {
    unsigned v = 0;
    if (std::sscanf(s.substr(i, 2).c_str(), "%2x", &v) != 1)
      return {};
    out.push_back(static_cast<float>(v) / 255.0f);
  }
  if (out.size() == 3)
    out.push_back(1.0f);
  return out;
}

/// @brief Convert the parsed JSON value @p src to @p proto's type and store it
///        as `out[key]` (the single-entry wrapper `set_field_command` takes).
/// @return false (with @p why set) if the value does not fit the field.
bool convert_value(const field& proto, const field& src, key_t key, dynamic& out, std::string& why) {
  try {
    if (proto.is<bool>()) {
      out[key] = src.get_as<bool>();
    } else if (proto.is<int32_t>()) {
      if (src.is<std::string>()) {
        const auto& s = src.as<std::string>();
        if (const auto* e = proto.findAttribute<Enum>())
          out[key] = e->parse(s);
        else if (const auto* ef = proto.findAttribute<EnumFlags>())
          out[key] = ef->parse(s);
        else
          out[key] = src.get_as<int32_t>();
      } else {
        out[key] = src.get_as<int32_t>();
      }
    } else if (proto.is<float>()) {
      out[key] = src.get_as<float>();
    } else if (proto.is<std::string>()) {
      out[key] = src.get_as<std::string>();
    } else if (proto.is<key_t>()) {
      out[key] = key_t{src.as<std::string>()};
    } else if (proto.is<std::vector<float>>()) {
      if (src.is<std::string>()) {
        auto c = parse_hex_color(src.as<std::string>());
        if (c.empty()) {
          why = "bad color string";
          return false;
        }
        out[key] = std::move(c);
      } else if (src.is<std::vector<float>>()) {
        out[key] = src.as<std::vector<float>>();
      } else if (src.is<std::vector<int32_t>>()) {
        std::vector<float> v;
        for (int32_t i : src.as<std::vector<int32_t>>())
          v.push_back(static_cast<float>(i));
        out[key] = std::move(v);
      } else {
        why = "expected an array of numbers";
        return false;
      }
    } else {
      why = "unsupported field type";
      return false;
    }
  } catch (const std::exception& e) {
    why = e.what();
    return false;
  }
  return true;
}

/// @brief The prototype field @p name of component class @p klass, looking up
///        the class's parent chain.
const field* find_proto_field(key_t klass, key_t name) {
  for (int depth = 0; depth < 32 && klass.id != 0; ++depth) {
    auto proto = find_class_prototype("genie"_key, klass);
    if (!proto)
      return nullptr;
    if (const field* f = proto->findField(name))
      return f;
    key_t parent = proto->as<key_t>(dynamic::PARENT);
    if (parent == klass)
      return nullptr;
    klass = parent;
  }
  return nullptr;
}

/// @brief The nearest object at or above @p obj with a UiCanvasComponent.
object* canvas_at_or_above(object* obj) {
  for (; obj;) {
    if (obj->find_component("UiCanvasComponent"_key))
      return obj;
    auto ud = std::dynamic_pointer_cast<object_parent>(obj->getUserdata());
    obj = ud ? ud->parent : nullptr;
  }
  return nullptr;
}

/// @brief The first canvas among @p lyr's top-level objects.
object* first_canvas(layer& lyr) {
  object* found = nullptr;
  int32_t best = 0;
  if (auto* objects = lyr.findField<dynamic_ptr>("objects"_key); objects && *objects)
    (*objects)->forEachChild<object>([&](key_t, object& o) {
      const int32_t order = o.get_as<int32_t>("sibling_order"_key, 0);
      if (o.find_component("UiCanvasComponent"_key) && (!found || order < best)) {
        found = &o;
        best = order;
      }
    });
  return found;
}

bool is_screen_layer(layer& lyr) {
  return lyr.get_as<bool>("screen_space"_key, false);
}

/// @brief Creates a built-in UI widget (or a canvas) where it belongs; see
///        instantiate_object_template().
std::optional<object_ref> instantiate_ui_widget(context& gs, const object_template& tmpl, key_t scene_name,
    key_t parent_layer, std::optional<object_ref> parent_object) {
  auto* em = gs.editor_manager.get();
  auto sc = gs.scene_manager ? gs.scene_manager->find(scene_name) : nullptr;
  if (!em || !sc)
    return std::nullopt;
  const bool is_canvas = tmpl.ui_widget == "Canvas";
  std::shared_ptr<object> root = is_canvas ? build_ui_canvas() : build_ui_widget(tmpl.ui_widget);
  if (!root)
    return std::nullopt;

  // Where it goes: a selected canvas (or an object inside one) ...
  key_t target_layer{0U};
  std::optional<object_ref> target_parent;
  if (!is_canvas && parent_object)
    if (object* sel = resolve_object(gs, *parent_object); sel && canvas_at_or_above(sel)) {
      target_layer = parent_layer;
      target_parent = parent_object;
    }
  // ... else the first canvas of a screen-space layer, the given one first.
  if (!is_canvas && !target_parent) {
    auto try_layer = [&](key_t k, layer& lyr) {
      if (target_parent || !is_screen_layer(lyr))
        return;
      if (object* canvas = first_canvas(lyr)) {
        target_layer = k;
        target_parent = object_ref{scene_name, canvas->id()};
      }
    };
    if (layer* given = resolve_layer(gs, scene_name, parent_layer))
      try_layer(parent_layer, *given);
    sc->for_each_layer_ordered(try_layer);
  }

  const bool own_group = em->begin_group("Create " + tmpl.name);
  auto finish = [&](std::optional<object_ref> r) {
    if (own_group)
      em->end_group();
    return r;
  };
  if (!target_parent) {
    // No canvas yet: the given screen-space layer, or a new "UI" layer.
    layer* given = resolve_layer(gs, scene_name, parent_layer);
    if (given && is_screen_layer(*given) && !is_sketch_layer(gs, scene_name, parent_layer)) {
      target_layer = parent_layer;
    } else {
      auto create = std::make_unique<create_layer_command>(scene_name, "UI");
      auto* raw = create.get();
      if (!em->execute(gs, std::move(create)))
        return finish(std::nullopt);
      target_layer = raw->layer_key();
      dynamic flag;
      flag["screen_space"_key] = true;
      em->execute(gs, std::make_unique<set_layer_field_command>(scene_name, target_layer, "screen_space"_key, flag));
    }
    if (!is_canvas) {
      auto canvas = build_ui_canvas();
      const object_ref canvas_ref{scene_name, canvas->id()};
      if (!em->execute(gs, std::make_unique<insert_object_command>(scene_name, target_layer, std::nullopt,
                               dynamic_ptr{std::static_pointer_cast<dynamic>(canvas)})))
        return finish(std::nullopt);
      target_parent = canvas_ref;
    }
  }

  const object_ref ref{scene_name, root->id()};
  if (!em->execute(gs, std::make_unique<insert_object_command>(scene_name, target_layer, target_parent,
                           dynamic_ptr{std::static_pointer_cast<dynamic>(root)})))
    return finish(std::nullopt);
  return finish(ref);
}

std::optional<object_template> template_from_item(const dynamic_ptr& item) {
  auto* name = item->findField<std::string>("name"_key);
  if (!name || name->empty())
    return std::nullopt;
  object_template t;
  t.name = *name;
  if (auto* c = item->findField<std::string>("category"_key))
    t.category = *c;
  if (t.category.empty())
    t.category = "General";
  if (auto* ic = item->findField<std::string>("icon"_key))
    t.icon = *ic;
  t.object_class = "Object"_key;
  if (auto* oc = item->findField<std::string>("object_class"_key))
    t.object_class = key_t{*oc};
  if (auto* pf = item->findField<std::string>("prefab"_key))
    t.prefab = *pf;
  t.spec = item;
  return t;
}

/// @brief Sets field @p fkey of the @p klass component of @p ref to @p value.
void set_template_field(context& gs, const object_ref& ref, key_t klass, key_t fkey, const field& value,
    const std::string& what) {
  const field* proto = find_proto_field(klass, fkey);
  std::string why = "no such field";
  dynamic wrapper;
  if (!proto || !convert_value(*proto, value, fkey, wrapper, why)) {
    log_warning(kLogEditor, what + " field (" + why + ")");
    return;
  }
  auto* em = gs.editor_manager.get();
  // An asset reference goes through its setter, which drops the cached asset.
  const auto* asset = proto->findAttribute<AssetRef>();
  if (!asset || asset->setter().empty() || !proto->is<std::string>()) {
    em->execute(gs, std::make_unique<set_field_command>(ref, fkey, std::move(wrapper), klass));
    return;
  }
  dynamic redo, undo;
  redo["name"_key] = wrapper[fkey].as<std::string>();
  undo["name"_key] = proto->as<std::string>();
  const key_t setter{asset->setter()};
  em->execute(gs, std::make_unique<call_method_command>(ref, setter, std::move(redo), setter, std::move(undo), klass));
}

/// @brief Runs the `"calls"` entry @p call on the @p klass component of @p ref.
void run_template_call(
    context& gs, const object_ref& ref, key_t klass, const dynamic_ptr& call, const std::string& what) {
  auto* method = call->findField<std::string>("method"_key);
  auto* undo_method = call->findField<std::string>("undo"_key);
  if (!method || !undo_method) {
    log_warning(kLogEditor, what + " call: it needs \"method\" and \"undo\"");
    return;
  }
  const auto params = [&](key_t name) {
    dynamic out;
    if (auto* p = call->findField<dynamic_ptr>(name); p && *p)
      (*p)->forEach([&](key_t k, const field& f) { static_cast<field_base&>(out[k]) = static_cast<const field_base&>(f); });
    return out;
  };
  try {
    gs.editor_manager->execute(gs, std::make_unique<call_method_command>(ref, key_t{*method}, params("params"_key),
                                       key_t{*undo_method}, params("undo_params"_key), klass));
  } catch (const std::exception& e) {
    log_warning(kLogEditor, what + " call " + *method + " (" + e.what() + ")");
  }
}

} // namespace

std::optional<object_template> parse_object_template(const std::string& json_text) {
  try {
    if (dynamic_ptr root = extensions::from_json(json_text))
      return template_from_item(root);
  } catch (const std::exception& e) {
    log_warning(kLogEditor, std::string("object template: invalid JSON: ") + e.what());
  }
  return std::nullopt;
}

const std::string& builtin_object_templates_json() {
  static const std::string json = kBuiltinJson;
  return json;
}

std::vector<object_template> parse_object_templates(const std::string& json_text) {
  std::vector<object_template> out;
  dynamic_ptr root;
  try {
    root = extensions::from_json(json_text);
  } catch (const std::exception& e) {
    log_warning(kLogEditor, std::string("object templates: invalid JSON: ") + e.what());
    return out;
  }
  if (!root)
    return out;
  auto* list_f = root->findField<dynamic_ptr>("templates"_key);
  if (!list_f || !*list_f)
    return out;
  const dynamic_ptr& list = *list_f;
  for (size_t i = 0; i < list->size(); ++i) {
    const field& item_f = (*list)[i];
    if (!item_f.is<dynamic_ptr>() || !item_f.as<dynamic_ptr>())
      continue;
    if (auto t = template_from_item(item_f.as<dynamic_ptr>()))
      out.push_back(std::move(*t));
  }
  return out;
}

std::vector<object_template> load_object_templates(const std::filesystem::path& project_dir) {
  std::error_code ec;
  const auto file = project_dir / "editor" / "object_templates.json";
  if (!project_dir.empty() && std::filesystem::exists(file, ec)) {
    std::ifstream in(file);
    std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    auto loaded = parse_object_templates(text);
    if (!loaded.empty())
      return loaded;
    log_warning(kLogEditor, "object templates: " + file.string() + " has no usable templates; using built-ins");
  }
  return parse_object_templates(builtin_object_templates_json());
}

std::vector<std::pair<std::string, std::vector<create_choice>>> object_create_choices(
    const std::filesystem::path& project_dir, const std::filesystem::path& resource_dir) {
  std::vector<std::pair<std::string, std::vector<create_choice>>> out;
  auto add = [&](const std::string& category, create_choice c) {
    for (auto& [name, list] : out)
      if (name == category) {
        list.push_back(std::move(c));
        return;
      }
    out.emplace_back(category, std::vector<create_choice>{std::move(c)});
  };
  for (auto& t : load_object_templates(project_dir)) {
    create_choice c;
    c.label = t.name;
    c.icon = genie_icon(t.icon.empty() ? "object" : t.icon);
    std::string category = t.category;
    c.tmpl = std::move(t);
    add(category, std::move(c));
  }
  for (auto& [category, list] : classes_by_category("genie"_key, "Object"_key, /*include_base=*/false))
    for (auto& cls : list) {
      create_choice c;
      c.label = cls.label;
      c.icon = cls.icon;
      c.tmpl.name = "New " + cls.label;
      c.tmpl.category = category;
      c.tmpl.object_class = cls.klass;
      add(category, std::move(c));
    }
  // The built-in game UI widgets (spec/44_game_ui/DESIGN.md section 6.14).
  {
    std::vector<std::string> names{"Canvas"};
    for (const auto& n : ui_widget_recipe_names())
      names.push_back(n);
    for (const auto& n : names) {
      create_choice c;
      c.label = n;
      c.icon = ui_widget_icon(n);
      c.tmpl.name = n;
      c.tmpl.category = "UI";
      c.tmpl.ui_widget = n;
      add("UI", std::move(c));
    }
  }
  // Every prefab in the project (spec/24_prefabs), skipping the session's
  // own genie/ scratch directory.
  std::error_code ec;
  if (!resource_dir.empty() && std::filesystem::is_directory(resource_dir, ec)) {
    std::vector<std::filesystem::path> prefabs;
    for (auto it = std::filesystem::recursive_directory_iterator(resource_dir, ec);
         !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
      const auto rel = it->path().lexically_relative(resource_dir);
      if (it->is_directory(ec) && rel == std::filesystem::path{"genie"}) {
        it.disable_recursion_pending();
        continue;
      }
      if (it->is_regular_file(ec) && it->path().extension() == ".prefab")
        prefabs.push_back(rel);
    }
    std::sort(prefabs.begin(), prefabs.end());
    for (const auto& rel : prefabs) {
      create_choice c;
      c.label = rel.stem().string();
      c.icon = genie_icon("prefab");
      c.tmpl.name = c.label;
      c.tmpl.category = "Prefabs";
      c.tmpl.prefab = rel.generic_string();
      add("Prefabs", std::move(c));
    }
  }
  return out;
}

std::optional<object_ref> instantiate_object_template(context& gs, const object_template& tmpl, key_t scene_name,
    key_t parent_layer, std::optional<object_ref> parent_object) {
  auto* em = gs.editor_manager.get();
  if (!em)
    return std::nullopt;

  if (!tmpl.ui_widget.empty())
    return instantiate_ui_widget(gs, tmpl, scene_name, parent_layer, parent_object);

  if (!tmpl.prefab.empty()) {
    auto cmd = std::make_unique<instantiate_prefab_command>(
        tmpl.prefab, scene_name, parent_layer, parent_object, std::string{}, std::nullopt);
    auto* raw = cmd.get();
    if (!em->execute(gs, std::move(cmd)) || raw->created_id().id == 0U)
      return std::nullopt;
    return object_ref{scene_name, raw->created_id()};
  }

  const bool own_group = em->begin_group("Create " + tmpl.name);

  auto create = std::make_unique<create_object_command>(
      scene_name, parent_layer, parent_object, rmi::shared::generate_id(), tmpl.name, tmpl.object_class);
  auto* created = create.get();
  if (!em->execute(gs, std::move(create))) { // a locked layer refused it
    if (own_group)
      em->end_group();
    return std::nullopt;
  }
  object_ref ref{scene_name, created->created_id()};

  if (tmpl.spec) {
    auto* comps_f = tmpl.spec->findField<dynamic_ptr>("components"_key);
    if (comps_f && *comps_f) {
      const dynamic_ptr& comps = *comps_f;
      for (size_t i = 0; i < comps->size(); ++i) {
        const field& cf = (*comps)[i];
        if (!cf.is<dynamic_ptr>() || !cf.as<dynamic_ptr>())
          continue;
        const dynamic_ptr& comp = cf.as<dynamic_ptr>();
        auto* cls = comp->findField<std::string>("class"_key);
        if (!cls)
          continue;
        const key_t klass{*cls};
        if (!find_class_prototype("genie"_key, klass)) {
          log_warning(kLogEditor, "object template '" + tmpl.name + "': unknown component class " + *cls);
          continue;
        }
        em->execute(gs, std::make_unique<add_component_command>(ref, klass));
        const std::string what = "object template '" + tmpl.name + "': skipped " + *cls;
        if (auto* fields_f = comp->findField<dynamic_ptr>("fields"_key); fields_f && *fields_f)
          (*fields_f)->forEach(
              [&](key_t fkey, const field& value) { set_template_field(gs, ref, klass, fkey, value, what); });
        auto* calls_f = comp->findField<dynamic_ptr>("calls"_key);
        if (!calls_f || !*calls_f)
          continue;
        const dynamic_ptr& calls = *calls_f;
        for (size_t c = 0; c < calls->size(); ++c) {
          const field& call = (*calls)[c];
          if (call.is<dynamic_ptr>() && call.as<dynamic_ptr>())
            run_template_call(gs, ref, klass, call.as<dynamic_ptr>(), what);
        }
      }
    }
  }

  if (own_group)
    em->end_group();
  return ref;
}

std::optional<object_ref> create_under_selection(context& gs, key_t scene_name, const object_template& tmpl) {
  auto* em = gs.editor_manager.get();
  if (!em || !gs.scene_manager || !scene_name.id)
    return std::nullopt;
  auto sc = gs.scene_manager->find(scene_name);
  if (!sc)
    return std::nullopt;
  auto usable = [&](key_t key) {
    layer* l = key.id ? resolve_layer(gs, scene_name, key) : nullptr;
    return l && !dynamic_cast<sketch_layer*>(l);
  };
  key_t layer_key{};
  std::optional<object_ref> parent;
  if (auto selected = em->current_selection(); selected && selected->scene_name.id == scene_name.id)
    if (auto loc = locate_object(gs, *selected); loc && usable(loc->layer_key)) {
      layer_key = loc->layer_key;
      parent = *selected;
    }
  if (!layer_key.id)
    if (auto active = em->active_layer(gs, scene_name); active && usable(*active))
      layer_key = *active;
  if (!layer_key.id)
    sc->for_each_layer_ordered([&](key_t k, layer& l) {
      if (!layer_key.id && !dynamic_cast<sketch_layer*>(&l))
        layer_key = k;
    });
  if (!layer_key.id)
    return std::nullopt;
  auto created = instantiate_object_template(gs, tmpl, scene_name, layer_key, parent);
  if (created)
    em->select(*created);
  return created;
}

} // namespace bdg::genie
