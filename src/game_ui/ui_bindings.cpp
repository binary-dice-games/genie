// MIT License © 2026 Binary Dice Games
/**
 * @file ui_bindings.cpp
 * @brief UI value bindings (spec/44_game_ui/DESIGN.md section 8.2).
 */
#include "src/game_ui/ui_bindings.hpp"

#include "src/game_ui/ui_actions.hpp"
#include "src/logging/genie_log.hpp"
#include "src/persistence/settings_store.hpp"
#include "src/scene/component.hpp"
#include "src/scene/object.hpp"
#include "src/scene/scene.hpp"
#include "src/scripting/script_bridge.hpp"

#include <stdexcept>

using namespace bdg::bison;

namespace bdg::genie {

using bison::key_t;

namespace {

constexpr std::string_view kSuffix = "_binding";

std::string trim(std::string s) {
  const auto first = s.find_first_not_of(" \t");
  const auto last = s.find_last_not_of(" \t");
  return first == std::string::npos ? std::string{} : s.substr(first, last - first + 1);
}

bool same(const field& a, const field& b) {
  return static_cast<const field_base&>(a) == static_cast<const field_base&>(b);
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

/// A source's current value and, for object sources, its field.
struct source_read {
  std::optional<field> value;
  field* object_field = nullptr;
  std::string error;
};

source_read read_source(const ui_binding_source& src, scene& sc, object& widget,
                        const ui_binding_services& services, float fps) {
  source_read out;
  using kind = ui_binding_source::kind;
  switch (src.type) {
    case kind::settings:
      if (!services.settings)
        out.error = "no settings store";
      else if (!(out.value = services.settings->get(src.key)))
        out.error = "setting '" + src.key + "' is not set";
      return out;
    case kind::storage:
      if (!services.storage || !(out.value = services.storage(src.key)))
        out.error = "storage key '" + src.key + "' is not set";
      return out;
    case kind::loading:
      if (src.key != "progress") {
        out.error = "unknown loading value '" + src.key + "'";
      } else {
        auto p = services.loading_progress ? services.loading_progress() : std::nullopt;
        out.value = field{p ? *p : 0.0f};
      }
      return out;
    case kind::engine:
      if (src.key == "fps")
        out.value = field{fps};
      else if (!services.engine || !(out.value = services.engine(src.key)))
        out.error = "unknown engine value '" + src.key + "'";
      return out;
    case kind::global:
    case kind::scene:
    case kind::self: {
      scene* target_scene = &sc;
      if (src.type == kind::global) {
        target_scene = services.global_scene ? services.global_scene() : nullptr;
        if (!target_scene) {
          out.error = "no global scene";
          return out;
        }
      }
      object* obj = resolve_ui_path(*target_scene, widget, src.path);
      if (!obj) {
        out.error = "no object at '" + src.path + "'";
        return out;
      }
      component* comp = obj->find_component(key_t{src.component});
      const key_t fk{src.field};
      field* f = comp ? comp->findField(fk) : nullptr;
      if (!f || !script_bridge::field_readable(*comp, fk)) {
        out.error = "no script-visible " + src.component + "." + src.field;
        return out;
      }
      out.value = std::optional<field>{std::in_place, *f};
      out.object_field = f;
      return out;
    }
  }
  return out;
}

} // namespace

bool ui_binding_source::two_way() const {
  return type == kind::settings || type == kind::global || type == kind::scene || type == kind::self;
}

std::optional<ui_binding_source> parse_ui_binding(const std::string& text) {
  std::string s = trim(text);
  if (s.size() >= 4 && s.compare(0, 2, "{{") == 0 && s.compare(s.size() - 2, 2, "}}") == 0)
    s = trim(s.substr(2, s.size() - 4));
  const auto colon = s.find(':');
  if (colon == std::string::npos || colon + 1 >= s.size())
    return std::nullopt;
  const std::string prefix = s.substr(0, colon);
  const std::string rest = s.substr(colon + 1);
  ui_binding_source src;
  using kind = ui_binding_source::kind;
  if (prefix == "settings" || prefix == "storage" || prefix == "loading" || prefix == "engine") {
    src.type = prefix == "settings" ? kind::settings
        : prefix == "storage"       ? kind::storage
        : prefix == "loading"       ? kind::loading
                                    : kind::engine;
    src.key = rest;
    return src;
  }
  if (prefix != "global" && prefix != "scene" && prefix != "self")
    return std::nullopt;
  src.type = prefix == "global" ? kind::global : prefix == "scene" ? kind::scene : kind::self;
  const auto dot2 = rest.rfind('.');
  const auto dot1 = dot2 == std::string::npos || dot2 == 0 ? std::string::npos : rest.rfind('.', dot2 - 1);
  if (dot1 == std::string::npos)
    return std::nullopt;
  src.path = rest.substr(0, dot1);
  src.component = rest.substr(dot1 + 1, dot2 - dot1 - 1);
  src.field = rest.substr(dot2 + 1);
  if (src.component.empty() || src.field.empty())
    return std::nullopt;
  if (src.type != kind::self && (src.path.empty() || src.path[0] != '/'))
    return std::nullopt; // scene and global paths are absolute
  register_key_name(hash(src.component.c_str()), src.component);
  register_key_name(hash(src.field.c_str()), src.field);
  return src;
}

int ui_binding_set::update(scene& sc, const std::vector<object*>& elements, const ui_binding_services& services,
                           float fps) {
  ++frame_;
  int writes = 0;
  for (object* obj : elements) {
    auto* comps = obj->findField<dynamic_ptr>("components"_key);
    if (!comps || !*comps)
      continue;
    (*comps)->forEachChild<dynamic>([&](key_t, dynamic& comp) {
      // Collected first: writes below must not run inside forEach().
      std::vector<std::pair<key_t, std::string>> bindings;
      comp.forEach([&](key_t fk, const field& f) {
        if (!f.is<std::string>() || f.as<std::string>().empty())
          return;
        auto name = lookup_registered_key_name(fk.id);
        if (!name || name->size() <= kSuffix.size() ||
            name->compare(name->size() - kSuffix.size(), kSuffix.size(), kSuffix) != 0)
          return;
        bindings.emplace_back(fk, std::string{name->substr(0, name->size() - kSuffix.size())});
      });
      for (const auto& [binding_key, target_name] : bindings) {
        state& st = states_[{&comp, binding_key.id}];
        st.seen = frame_;
        const std::string& text = comp.findField(binding_key)->as<std::string>();
        if (st.text != text) {
          st = state{};
          st.seen = frame_;
          st.text = text;
          st.source = parse_ui_binding(text);
        }
        auto warn = [&](const std::string& why) {
          if (!st.warned)
            log_warning(kLogScene, "UI binding '" + text + "' of '" + path_of(*obj) + "' (" + target_name +
                                       "): " + why);
          st.warned = true;
        };
        if (!st.source) {
          warn("unknown source");
          continue;
        }
        field* target = comp.findField(key_t{target_name});
        if (!target) {
          warn("the component has no field '" + target_name + "'");
          continue;
        }
        source_read src = read_source(*st.source, sc, *obj, services, fps);
        if (!src.value && st.source->type == ui_binding_source::kind::settings && services.settings) {
          // An unset setting: the widget keeps its authored value (the
          // default) until the player changes it, which creates the key.
          if (st.has_target && !same(st.last_target, *target)) {
            services.settings->set(st.source->key, *target);
            ++writes;
            st.last_source = services.settings->get(st.source->key);
          }
          st.last_target = *target;
          st.has_target = true;
          continue;
        }
        if (!src.value) {
          warn(src.error);
          continue;
        }
        try {
          if (!st.last_source || !same(*st.last_source, *src.value)) {
            // The source changed: the widget follows (no actions run).
            if (assign_converted(*target, *src.value))
              ++writes;
            st.last_source = src.value;
          } else if (st.source->two_way() && !same(st.last_target, *target)) {
            // The player changed the widget: write the source back.
            if (st.source->type == ui_binding_source::kind::settings)
              services.settings->set(st.source->key, *target);
            else if (src.object_field)
              assign_converted(*src.object_field, *target);
            ++writes;
            st.last_source = read_source(*st.source, sc, *obj, services, fps).value;
          }
          st.last_target = *target;
        } catch (const std::exception& e) {
          warn(e.what());
        }
      }
    });
  }
  for (auto it = states_.begin(); it != states_.end();)
    it = it->second.seen == frame_ ? std::next(it) : states_.erase(it);
  return writes;
}

} // namespace bdg::genie
