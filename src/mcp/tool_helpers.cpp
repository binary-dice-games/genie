// MIT License © 2026 Binary Dice Games
/// @file tool_helpers.cpp
/// @brief Implementation of the MCP tool helpers.
#include "src/mcp/tool_helpers.hpp"
#include "src/scene/sketch_layer.hpp"
#include "src/server/scene_manager.hpp"

#include "src/editor/editor_manager.hpp"
#include "src/mcp/field_json.hpp"
#include "src/scene/component.hpp"
#include "src/scene/layer.hpp"
#include "src/scene/object.hpp"
#include "src/server/genie_context.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <ctime>

namespace bdg::genie::mcp {

using namespace bdg::bison;

std::vector<std::string> scene_names(tool_context& tc) {
  std::vector<std::string> out;
  if (tc.ctx.scene_manager)
    tc.ctx.scene_manager->for_each_scene([&](key_t k, scene&) { out.push_back(key_name(k)); });
  std::sort(out.begin(), out.end());
  return out;
}

scene_handle find_scene(tool_context& tc, const std::string& name) {
  scene_handle h{key_t{0U}, nullptr};
  if (!tc.ctx.scene_manager)
    return h;
  tc.ctx.scene_manager->for_each_scene([&](key_t k, scene&) {
    if (!h.sc && (key_name(k) == name || k == key_t{name}))
      h.key = k;
  });
  if (h.key.id)
    h.sc = tc.ctx.scene_manager->find(h.key);
  return h;
}

scene_handle resolve_scene(tool_context& tc, const json& args) {
  if (args.contains("scene") && args["scene"].is_string()) {
    auto h = find_scene(tc, args["scene"].get<std::string>());
    if (!h.sc)
      throw tool_error("not_found", "scene '" + args["scene"].get<std::string>() + "' is not loaded", "loaded scenes: " + json(scene_names(tc)).dump());
    return h;
  }
  if (auto active = tc.em.active_scene(); active.id && tc.ctx.scene_manager)
    if (auto sc = tc.ctx.scene_manager->find(active))
      return {active, sc};
  // In a game: the running scene, not the loading screen that stays loaded.
  if (auto running = tc.ctx.scene_manager ? tc.ctx.scene_manager->active() : key_t{0U}; running.id)
    if (auto sc = tc.ctx.scene_manager->find(running))
      return {running, sc};
  scene_handle first{key_t{0U}, nullptr};
  if (tc.ctx.scene_manager)
    tc.ctx.scene_manager->for_each_scene([&](key_t k, scene&) {
      if (!first.sc || key_name(k) < key_name(first.key))
        first.key = k;
    });
  if (first.key.id)
    first.sc = tc.ctx.scene_manager->find(first.key);
  if (!first.sc)
    throw tool_error("not_found", "no scene is loaded", "create one with create_scene");
  return first;
}

void require_not_sketch(const layer& lyr) {
  if (dynamic_cast<const sketch_layer*>(&lyr))
    throw tool_error("protected", "sketch layers are written by the user only",
        "build on a game layer; read the sketch with get_sketch");
}

std::optional<key_t> find_layer_key(scene& sc, const std::string& name) {
  // The name shown first: a renamed layer keeps its key, and another layer may
  // have its old name now.
  std::optional<key_t> by_name;
  std::optional<key_t> by_key;
  sc.for_each_layer_ordered([&](key_t k, layer& l) {
    if (!by_name && layer_display_name(l, k) == name)
      by_name = k;
    if (!by_key && (key_name(k) == name || k == key_t{name}))
      by_key = k;
  });
  return by_name ? by_name : by_key;
}

object_ref parse_object_ref(tool_context& tc, const json& value, const scene_handle& scene) {
  object_ref ref{scene.key, key_t{0U}};
  if (value.is_number_unsigned()) {
    ref.object_id = key_t{value.get<hash_t>()};
  } else if (value.is_object() && value.contains("id") && value["id"].is_number_unsigned()) {
    ref.object_id = key_t{value["id"].get<hash_t>()};
    if (value.contains("scene") && value["scene"].is_string()) {
      auto h = find_scene(tc, value["scene"].get<std::string>());
      if (!h.sc)
        throw tool_error("not_found", "scene '" + value["scene"].get<std::string>() + "' is not loaded");
      ref.scene_name = h.key;
    }
  } else {
    throw tool_error("invalid_argument", "an object is addressed by its integer id, or {\"scene\": name, \"id\": n}");
  }
  if (!resolve_object(tc.ctx, ref))
    throw tool_error("not_found", "no object with id " + std::to_string(ref.object_id.id) + " in scene '" + key_name(ref.scene_name) + "'", "use get_scene_hierarchy or find_objects to list ids");
  return ref;
}

object& require_object(tool_context& tc, const object_ref& ref) {
  auto* obj = resolve_object(tc.ctx, ref);
  if (!obj)
    throw tool_error("not_found", "object " + std::to_string(ref.object_id.id) + " no longer exists");
  return *obj;
}

std::string layer_name(tool_context& tc, key_t scene, key_t key) {
  std::string out;
  if (auto sc = tc.ctx.scene_manager->find(scene))
    sc->for_each_layer_ordered([&](key_t k, layer& l) {
      if (k == key)
        out = layer_display_name(l, k);
    });
  return out.empty() ? key_name(key) : out;
}

std::string object_path(tool_context& tc, const object_ref& ref) {
  std::vector<std::string> parts;
  object_ref cur = ref;
  for (int guard = 0; guard < 256; ++guard) {
    auto* obj = resolve_object(tc.ctx, cur);
    auto loc = locate_object(tc.ctx, cur);
    if (!obj || !loc)
      return "?";
    parts.push_back(obj->get_as<std::string>("name"_key, std::string{}));
    if (!loc->parent_object) {
      parts.push_back(layer_name(tc, cur.scene_name, loc->layer_key));
      break;
    }
    cur = *loc->parent_object;
  }
  std::reverse(parts.begin(), parts.end());
  std::string out;
  for (size_t i = 0; i < parts.size(); ++i)
    out += (i ? "/" : "") + parts[i];
  return out;
}

json save_point_json(const save_point& p) {
  const std::time_t secs = std::chrono::system_clock::to_time_t(p.time);
  std::tm tm_utc{};
#if defined(_WIN32)
  gmtime_s(&tm_utc, &secs);
#else
  gmtime_r(&secs, &tm_utc);
#endif
  char buf[32];
  std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02dZ", tm_utc.tm_year + 1900, tm_utc.tm_mon + 1,
                tm_utc.tm_mday, tm_utc.tm_hour, tm_utc.tm_min, tm_utc.tm_sec);
  return {{"position", p.position},
          {"path", p.path},
          {"scene", key_name(p.scene)},
          {"time", std::string{buf}},
          {"opened", p.opened}};
}

key_t class_of(const dynamic& d) {
  return d.as<key_t>(dynamic::CLASS);
}

json object_brief(tool_context& tc, const object_ref& ref, object& obj) {
  return {{"id", ref.object_id.id},
          {"name", obj.get_as<std::string>("name"_key, std::string{})},
          {"class", key_name(class_of(obj))},
          {"path", object_path(tc, ref)}};
}

void for_each_component_of(object& obj, const std::function<void(key_t, component&)>& fn) {
  auto* f = obj.findField<dynamic_ptr>("components"_key);
  if (f && *f)
    (*f)->forEachChild<component>([&](key_t k, component& c) { fn(k, c); });
}

void for_each_child_of(object& obj, const std::function<void(key_t, object&)>& fn) {
  auto* f = obj.findField<dynamic_ptr>("children"_key);
  if (f && *f)
    (*f)->forEachChild<object>([&](key_t k, object& c) { fn(k, c); });
}

void for_each_layer_object(layer& lyr, const std::function<void(key_t, object&)>& fn) {
  auto* f = lyr.findField<dynamic_ptr>("objects"_key);
  if (f && *f)
    (*f)->forEachChild<object>([&](key_t k, object& c) { fn(k, c); });
}

bool is_in_subtree(object& root, key_t candidate_id) {
  if (root.id() == candidate_id)
    return true;
  bool found = false;
  for_each_child_of(root, [&](key_t, object& c) {
    if (!found && is_in_subtree(c, candidate_id))
      found = true;
  });
  return found;
}

key_t require_class(const std::string& name, std::optional<key_t> must_descend_from) {
  auto k = resolve_class(name);
  if (!k)
    throw tool_error("not_found", "unknown class '" + name + "'", "use list_classes to see registered classes");
  if (must_descend_from && !class_descends_from(*k, *must_descend_from))
    throw tool_error("invalid_argument", "class '" + name + "' is not a " + key_name(*must_descend_from));
  return *k;
}

std::string require_string(const json& args, const char* name) {
  if (!args.contains(name) || !args[name].is_string())
    throw tool_error("invalid_argument", std::string("'") + name + "' (string) is required");
  return args[name].get<std::string>();
}

} // namespace bdg::genie::mcp
