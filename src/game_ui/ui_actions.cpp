// MIT License © 2026 Binary Dice Games
/**
 * @file ui_actions.cpp
 * @brief UI action lists (spec/44_game_ui/DESIGN.md section 8.1).
 */
#include "src/game_ui/ui_actions.hpp"

#include "src/audio/audio_manager.hpp"
#include "src/events/event_manager.hpp"
#include "src/i18n/localization_manager.hpp"
#include "src/loading/scene_loader.hpp"
#include "src/logging/genie_log.hpp"
#include "src/persistence/save_manager.hpp"
#include "src/persistence/settings_store.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/scripting/script_attributes.hpp"
#include "src/scripting/script_bridge.hpp"

#include <algorithm>
#include <sstream>
#include <stdexcept>
#include <vector>

using namespace bdg::bison;

namespace bdg::genie {

using bison::key_t;

namespace {

/// The child of @p owner's @p collection named @p name (lowest
/// "sibling_order" among same-named siblings).
object* child_named(const dynamic& owner, key_t collection, const std::string& name) {
  object* best = nullptr;
  int32_t best_order = 0;
  key_t best_key{};
  if (auto* coll = owner.findField<dynamic_ptr>(collection); coll && *coll) {
    (*coll)->forEachChild<object>([&](key_t key, object& child) {
      if (child.get_as<std::string>("name"_key, std::string{}) != name)
        return;
      const int32_t order = child.get_as<int32_t>("sibling_order"_key, 0);
      if (!best || order < best_order || (order == best_order && key.id < best_key.id)) {
        best = &child;
        best_order = order;
        best_key = key;
      }
    });
  }
  return best;
}

std::vector<std::string> split_path(const std::string& path) {
  std::vector<std::string> out;
  std::stringstream ss(path);
  std::string part;
  while (std::getline(ss, part, '/'))
    if (!part.empty())
      out.push_back(part);
  return out;
}

object* parent_of(const object& obj) {
  auto ud = std::dynamic_pointer_cast<object_parent>(obj.getUserdata());
  return ud ? ud->parent : nullptr;
}

std::string path_of(const object& obj) {
  std::string path = obj.get_as<std::string>("name"_key, std::string{});
  for (const object* up = parent_of(obj); up; up = parent_of(*up))
    path = up->get_as<std::string>("name"_key, std::string{}) + "/" + path;
  return path;
}

/// @p value with the `$value`/`$index`/`$text` tokens replaced.
field substitute(const field& value, const ui_action_args& args) {
  if (!value.is<std::string>())
    return value;
  const std::string& s = value.as<std::string>();
  if (s == "$value")
    return args.value;
  if (s == "$index")
    return field{args.index};
  if (s == "$text")
    return field{args.text};
  return value;
}

/// The `"args"`/`"params"` collection of an action as a fresh dynamic, with
/// tokens substituted.
dynamic_ptr params_of(const dynamic& action, key_t name, const ui_action_args& args) {
  auto out = std::make_shared<dynamic>();
  if (auto* f = action.findField<dynamic_ptr>(name); f && *f) {
    (*f)->forEach([&](key_t k, const field& v) { (*out)[k] = substitute(v, args); });
  }
  return out;
}

/// A string or key field as text (enum fields are keys in code, strings in
/// scene files); empty when unset.
std::string str(const dynamic& action, key_t name) {
  const field* f = action.findField(name);
  if (!f)
    return {};
  if (f->is<key_t>()) {
    auto s = lookup_registered_key_name(f->as<key_t>().id);
    return s ? std::string{*s} : std::string{};
  }
  return f->is<std::string>() ? f->as<std::string>() : std::string{};
}

/// Throws when a required service or field is missing.
template <typename T>
T& need(const std::shared_ptr<T>& p, const char* what) {
  if (!p)
    throw std::runtime_error(std::string{"no "} + what + " in this session");
  return *p;
}

void run_one(const dynamic& action, scene& sc, object& widget, const ui_action_args& args,
             const ui_action_services& svc) {
  const std::string kind = str(action, "kind"_key);
  auto target = [&]() -> object& {
    const std::string path = str(action, "target"_key);
    object* obj = resolve_ui_path(sc, widget, path);
    if (!obj)
      throw std::runtime_error("no object at '" + path + "'");
    return *obj;
  };
  const field value = substitute(action.findField("value"_key) ? *action.findField("value"_key) : field{}, args);

  if (kind == "SetActive") {
    object& obj = target();
    std::string active = str(action, "active"_key);
    if (active.empty())
      active = "Toggle";
    const bool now = active == "Toggle" ? !obj.get_as<bool>("visible"_key, true) : active == "True";
    obj["visible"_key] = now;
  } else if (kind == "SetField") {
    object& obj = target();
    const std::string comp_name = str(action, "component"_key);
    dynamic* holder = &obj;
    if (!comp_name.empty()) {
      holder = obj.find_component(key_t{comp_name});
      if (!holder)
        throw std::runtime_error("'" + path_of(obj) + "' has no " + comp_name);
    }
    const std::string field_name = str(action, "field"_key);
    const key_t fk{field_name};
    if (field_name.empty() || !holder->findField(fk) || !script_bridge::field_readable(*holder, fk))
      throw std::runtime_error("no script-visible field '" + field_name + "'");
    assign_converted((*holder)[fk], value);
  } else if (kind == "Call") {
    object& obj = target();
    const std::string method_name = str(action, "method"_key);
    const std::string comp_name = str(action, "component"_key);
    if (comp_name.empty()) {
      if (!svc.send_message)
        throw std::runtime_error("scripts are not available");
      svc.send_message(obj.id().id, method_name, params_of(action, "args"_key, args));
    } else {
      component* comp = obj.find_component(key_t{comp_name});
      if (!comp)
        throw std::runtime_error("'" + path_of(obj) + "' has no " + comp_name);
      const key_t mk{method_name};
      if (!script_bridge::method_callable(*comp, mk))
        throw std::runtime_error(comp_name + " has no script-callable method '" + method_name + "'");
      comp->call(mk, *params_of(action, "args"_key, args));
    }
  } else if (kind == "SendEvent") {
    const std::string channel = str(action, "channel"_key);
    if (channel.empty())
      throw std::runtime_error("SendEvent needs a channel");
    register_key_name(hash(channel.c_str()), channel);
    need(svc.events, "event manager").send(key_t{channel}, widget.id(), params_of(action, "params"_key, args));
  } else if (kind == "PlaySound") {
    need(svc.audio, "audio manager").play_ui_sound(str(action, "sound"_key), action.get_as<float>("volume"_key, 1.0f));
  } else if (kind == "LoadScene") {
    scene_load_request request;
    request.path = str(action, "scene"_key);
    request.name = sc.get_as<std::string>("name"_key, std::string{});
    request.loading_scene = str(action, "loading_scene"_key);
    request.activate = true;
    need(svc.loader, "scene loader").load_async(request);
  } else if (kind == "SetLanguage") {
    need(svc.localization, "localization manager").set_language(str(action, "language"_key));
  } else if (kind == "SetSetting") {
    need(svc.settings, "settings store").set(str(action, "key"_key), value);
  } else if (kind == "Save") {
    save_request request;
    request.slot = str(action, "slot"_key);
    request.scene = true;
    need(svc.saves, "save manager").save(request);
  } else if (kind == "Load") {
    load_request request;
    request.slot = str(action, "slot"_key);
    need(svc.saves, "save manager").load(request);
  } else if (kind == "OpenPanel") {
    if (!svc.open_panel || !svc.open_panel(sc, target()))
      throw std::runtime_error("the target is not a panel on a canvas");
  } else if (kind == "ClosePanel") {
    // No target: the panel the widget is in.
    object* panel = nullptr;
    if (str(action, "target"_key).empty()) {
      for (object* o = &widget; o && !panel; o = parent_of(*o))
        if (o->find_component("UiPanelComponent"_key))
          panel = o;
    } else {
      panel = &target();
    }
    if (!panel || !svc.close_panel || !svc.close_panel(sc, *panel))
      throw std::runtime_error("no open panel to close");
  } else if (kind == "Back") {
    if (svc.back)
      svc.back(sc);
  } else if (kind == "Quit") {
    if (!svc.quit)
      throw std::runtime_error("this application cannot quit");
    svc.quit();
  } else {
    throw std::runtime_error("unknown action kind '" + kind + "'");
  }
}

} // namespace

object* resolve_ui_path(scene& sc, object& from, const std::string& path) {
  const auto parts = split_path(path);
  object* current = &from;
  std::size_t i = 0;
  if (!path.empty() && path[0] == '/') {
    if (parts.size() < 2)
      return nullptr;
    layer* found = nullptr;
    sc.for_each_layer_ordered([&](key_t k, layer& lyr) {
      if (!found && k.id == key_t{parts[0]}.id)
        found = &lyr;
    });
    // A renamed layer keeps its key: match its name too.
    sc.for_each_layer_ordered([&](key_t k, layer& lyr) {
      if (!found && layer_display_name(lyr, k) == parts[0])
        found = &lyr;
    });
    if (!found)
      return nullptr;
    current = child_named(*found, "objects"_key, parts[1]);
    i = 2;
  }
  for (; current && i < parts.size(); ++i) {
    if (parts[i] == ".")
      continue;
    current = parts[i] == ".." ? parent_of(*current) : child_named(*current, "children"_key, parts[i]);
  }
  return current;
}

std::optional<std::string> make_ui_path(scene& sc, object& from, object& to) {
  auto name_of = [](const object& o) { return o.get_as<std::string>("name"_key, std::string{}); };
  std::vector<object*> up; // to, its parent, ... its root
  for (object* o = &to; o; o = parent_of(*o))
    up.push_back(o);

  std::string path;
  std::string ups;
  std::size_t common = up.size();
  for (object* o = &from; o && common == up.size(); o = parent_of(*o)) {
    const auto it = std::find(up.begin(), up.end(), o);
    if (it != up.end())
      common = static_cast<std::size_t>(it - up.begin());
    else
      ups += ups.empty() ? ".." : "/..";
  }
  if (common < up.size()) {
    path = ups;
    for (std::size_t i = common; i-- > 0;)
      path += (path.empty() ? "" : "/") + name_of(*up[i]);
    if (path.empty())
      path = ".";
  } else {
    sc.for_each_layer_ordered([&](key_t key, layer& lyr) {
      const std::string name = layer_display_name(lyr, key);
      if (path.empty() && !name.empty() && child_named(lyr, "objects"_key, name_of(*up.back())) == up.back())
        path = "/" + name;
    });
    if (path.empty())
      return std::nullopt;
    for (std::size_t i = up.size(); i-- > 0;)
      path += "/" + name_of(*up[i]);
  }
  if (resolve_ui_path(sc, from, path) != &to)
    return std::nullopt;
  return path;
}

bool assign_converted(field& dst, const field& src) {
  auto fail = [&]() -> bool { throw std::runtime_error("value does not fit the field's type"); };
  try {
    if (dst.is<std::monostate>()) {
      static_cast<field_base&>(dst) = static_cast<const field_base&>(src);
      return true;
    }
    if (dst.is<bool>()) {
      bool v = false;
      if (src.is<std::string>()) {
        const auto& s = src.as<std::string>();
        if (s != "true" && s != "false")
          return fail();
        v = s == "true";
      } else {
        v = src.get_as<bool>();
      }
      if (dst.as<bool>() == v)
        return false;
      dst = v;
      return true;
    }
    if (dst.is<int32_t>()) {
      const int32_t v = src.get_as<int32_t>();
      if (dst.as<int32_t>() == v)
        return false;
      dst = v;
      return true;
    }
    if (dst.is<float>()) {
      const float v = src.get_as<float>();
      if (dst.as<float>() == v)
        return false;
      dst = v;
      return true;
    }
    if (dst.is<std::string>()) {
      const std::string v = src.get_as<std::string>();
      if (dst.as<std::string>() == v)
        return false;
      dst = v;
      return true;
    }
    if (dst.is<key_t>()) {
      key_t v{};
      if (src.is<key_t>()) {
        v = src.as<key_t>();
      } else if (src.is<std::string>()) {
        const auto& s = src.as<std::string>();
        register_key_name(hash(s.c_str()), s);
        v = key_t{s};
      } else {
        return fail();
      }
      if (dst.as<key_t>().id == v.id)
        return false;
      dst = v;
      return true;
    }
  } catch (const std::invalid_argument&) {
    return fail();
  } catch (const std::out_of_range&) {
    return fail();
  }
  return fail();
}

int run_ui_actions(const dynamic& list, scene& sc, object& widget, const ui_action_args& args,
                   const ui_action_services& services, std::unordered_set<const void*>& warned) {
  int failures = 0;
  const std::size_t n = list.size();
  for (std::size_t i = 0; i < n; ++i) {
    const field& entry = list[i];
    if (!entry.is<dynamic_ptr>() || !entry.as<dynamic_ptr>())
      continue;
    const dynamic& action = *entry.as<dynamic_ptr>();
    try {
      run_one(action, sc, widget, args, services);
    } catch (const std::exception& e) {
      ++failures;
      if (warned.insert(&action).second)
        log_warning(kLogScene, "UI action " + std::to_string(i) + " (" +
                                   str(action, "kind"_key) + ") of '" +
                                   path_of(widget) + "' failed: " + e.what());
    }
  }
  return failures;
}

// ── Registration ────────────────────────────────────────────────────────────

void register_ui_actions() {
  auto proto = dynamic_ptr{"UiAction"_rkey, {}};
  auto text = [&](const char* name, const char* label, const char* help) {
    proto->addField(key_t{name}, field{std::string{}, attr<DisplayName>(label), attr<Description>(help)});
  };
  proto->addField("kind"_rkey,
      field{"SetActive"_rkey, attr<DisplayName>("Kind"),
          attr<Description>("What the action does (spec/44_game_ui section 8.1)."),
          attr<Enum>(Enum::table{{"SetActive", 0}, {"SetField", 1}, {"Call", 2}, {"SendEvent", 3},
              {"PlaySound", 4}, {"LoadScene", 5}, {"SetLanguage", 6}, {"SetSetting", 7}, {"Save", 8},
              {"Load", 9}, {"Quit", 10}, {"OpenPanel", 11}, {"ClosePanel", 12}, {"Back", 13}})});
  for (const char* name : {"target", "component", "field", "value", "method", "channel", "sound", "scene",
           "loading_scene", "language", "key", "slot"})
    register_key_name(hash(name), name);
  text("target", "Target",
       "Object path: relative to the widget (\"../Options\") or \"/<layer>/<object>/...\" (ClosePanel: empty = "
       "the widget's own panel).");
  text("component", "Component", "SetField/Call: component class (empty for Call: the object's scripts).");
  text("field", "Field", "SetField: field name.");
  text("value", "Value", "SetField/SetSetting: literal, or $value, $index, $text (the widget's new value).");
  text("method", "Method", "Call: method name.");
  text("channel", "Channel", "SendEvent: event channel.");
  text("sound", "Sound", "PlaySound: sound asset.");
  text("scene", "Scene", "LoadScene: scene file.");
  text("loading_scene", "Loading Scene", "LoadScene: scene shown while loading.");
  text("language", "Language", "SetLanguage: language code.");
  text("key", "Key", "SetSetting: settings key (e.g. audio.music_volume).");
  text("slot", "Slot", "Save/Load: save slot.");
  proto->addField("active"_rkey,
      field{"Toggle"_rkey, attr<DisplayName>("Active"), attr<Description>("SetActive: show, hide or toggle."),
          attr<Enum>(Enum::table{{"True", 0}, {"False", 1}, {"Toggle", 2}})});
  proto->addField("volume"_rkey, field{1.0f, attr<DisplayName>("Volume"), attr<Description>("PlaySound volume.")});
  proto->addField("args"_rkey,
      field{dynamic_ptr{}, attr<DisplayName>("Args"), attr<Description>("Call: named arguments.")});
  proto->addField("params"_rkey,
      field{dynamic_ptr{}, attr<DisplayName>("Params"), attr<Description>("SendEvent: event parameters.")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("UI Action"));
  dynamic::addClass("genie"_key, std::move(proto));
}

} // namespace bdg::genie
