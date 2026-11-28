// MIT License © 2026 Binary Dice Games
/// @file scene_manager.cpp
/// @brief Registers and implements the per-session scene manager.
#include "src/server/scene_manager.hpp"

#include "src/scene/ref_param.hpp"

#include <stdexcept>
#include <utility>

namespace bdg::genie {

using namespace bdg::bison;

// ── scene_manager ─────────────────────────────────────────────────────────────

scene_manager_ptr scene_manager::instantiate(std::filesystem::path resource_dir) {
  return std::make_shared<scene_manager>(
      dynamic::instantiate("genie"_key, "__GenieSceneManager"_key), std::move(resource_dir));
}

scene_manager::scene_manager(dynamic&& base, std::filesystem::path resource_dir)
    : dynamic(std::move(base)), resource_dir_(std::move(resource_dir)) {}

scene_ptr scene_manager::load(const std::string& path, key_t name) {
  auto loaded = scene::load(path, resource_dir_);
  (*scenes_.wlock())[name] = loaded;
  if (on_loaded_)
    on_loaded_(*loaded);
  return loaded;
}

scene_ptr scene_manager::create(key_t name) {
  auto sc = dynamic::instantiate<scene>("genie"_key, "Scene"_key);
  (*scenes_.wlock())[name] = sc;
  return sc;
}

scene_ptr scene_manager::add(key_t name, scene_ptr sc) {
  if (!sc)
    throw std::runtime_error(
        "genie::scene_manager: add() needs a Scene object");
  // Same post-processing scene::load() applies, so a scene assembled from
  // separately created layers/objects behaves like a loaded one.
  sc->for_each_layer_ordered([](key_t, layer& l) { l.link_objects(); });
  sc->reindex_objects();
  (*scenes_.wlock())[name] = sc;
  return sc;
}

void scene_manager::unload(key_t name) {
  scenes_.wlock()->erase(name);
}

scene_ptr scene_manager::find(key_t name) const {
  auto lk = scenes_.rlock();
  auto it = lk->find(name);
  return it != lk->end() ? it->second : nullptr;
}

void scene_manager::for_each_scene(const std::function<void(key_t, scene&)>& fn) const {
  auto lk = scenes_.rlock();
  for (const auto& [name, sc] : *lk) {
    if (sc)
      fn(name, *sc);
  }
}

void scene_manager::save(key_t name, const std::string& path) const {
  auto sc = find(name);
  if (!sc)
    throw std::runtime_error("genie::scene_manager: no scene loaded under the given name to save");
  sc->save(path, resource_dir_);
}

// ── registration ──────────────────────────────────────────────────────────────

void register_scene_manager() {
  auto proto = dynamic_ptr{"__GenieSceneManager"_rkey, {}};
  proto->addMethod(
      "load"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            set_ref_result(
                result,
                "scene"_key,
                static_cast<scene_manager&>(self).load(
                    p.as<std::string>("path"_key), key_param(p, "name"_key)));
            return result;
          },
          attr<DisplayName>("load"),
          attr<Description>("Load a scene from a sandboxed path and register it under a lookup name, "
                            "replacing any scene already registered under that name. Params: \"path\" "
                            "(string), \"name\" (key_t).")});
  proto->addMethod(
      "create"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            set_ref_result(
                result,
                "scene"_key,
                static_cast<scene_manager&>(self).create(
                    key_param(p, "name"_key)));
            return result;
          },
          attr<DisplayName>("create"),
          attr<Description>("Create a fresh empty scene and register it under a lookup name, replacing "
                            "any scene already registered under that name. Params: \"name\" (key_t). "
                            "Returns \"scene\" (object, the new scene).")});
  proto->addMethod(
      "add"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            auto sc = std::dynamic_pointer_cast<scene>(
                resolve_ref_param(p, "scene"_key));
            static_cast<scene_manager&>(self).add(key_param(p, "name"_key), sc);
            return dynamic{};
          },
          attr<DisplayName>("add"),
          attr<Description>(
              "Register an existing Scene (e.g. one a client instantiated and filled over "
              "RMI) under a lookup name, replacing any scene already registered under "
              "that name. Params: \"name\" (key_t), \"scene\" (Scene object, or its "
              "RMI object id).")});
  proto->addMethod(
      "unload"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<scene_manager&>(self).unload(key_param(p, "name"_key));
            return dynamic{};
          },
          attr<DisplayName>("unload"),
          attr<Description>(
              "Remove a previously loaded scene so subsequent find() calls for it "
              "return null. Params: \"name\" (key_t).")});
  proto->addMethod(
      "find"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            if (auto found = static_cast<scene_manager&>(self).find(
                    key_param(p, "name"_key)))
              set_ref_result(result, "scene"_key, found);
            return result;
          },
          attr<DisplayName>("find"),
          attr<Description>("Look up a previously loaded scene by its load() name. Params: \"name\" "
                            "(key_t). Returns null if not currently loaded.")});
  proto->addMethod(
      "save"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<scene_manager&>(self).save(
                key_param(p, "name"_key), p.as<std::string>("path"_key));
            return dynamic{};
          },
          attr<DisplayName>("save"),
          attr<Description>(
              "Save a previously loaded scene to a sandboxed path. Params: \"name\" "
              "(key_t, its load() name), \"path\" (string).")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Scene Manager"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Per-session scene load/unload/lookup service. Scenes are not stored directly "
                        "on the session context -- all access goes through this class, keyed by a "
                        "caller-supplied name rather than nested inside one another."));
  dynamic::addClass("genie"_key, std::move(proto));
}

} // namespace bdg::genie
