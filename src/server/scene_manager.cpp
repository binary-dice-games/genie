// MIT License © 2026 Binary Dice Games
/// @file scene_manager.cpp
/// @brief Registers and implements the per-session scene manager.
#include "src/server/scene_manager.hpp"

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
  return loaded;
}

void scene_manager::unload(key_t name) {
  scenes_.wlock()->erase(name);
}

scene_ptr scene_manager::find(key_t name) const {
  auto lk = scenes_.rlock();
  auto it = lk->find(name);
  return it != lk->end() ? it->second : nullptr;
}

// ── registration ──────────────────────────────────────────────────────────────

void register_scene_manager() {
  auto proto = dynamic_ptr{"__GenieSceneManager"_key, {}};
  proto->addMethod(
      "load"_key,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            result["scene"_key] = std::static_pointer_cast<dynamic>(
                static_cast<scene_manager&>(self).load(p.as<std::string>("path"_key), p.as<key_t>("name"_key)));
            return result;
          },
          attr<DisplayName>("load"),
          attr<Description>("Load a scene from a sandboxed path and register it under a lookup name, "
                            "replacing any scene already registered under that name. Params: \"path\" "
                            "(string), \"name\" (key_t).")});
  proto->addMethod(
      "unload"_key,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<scene_manager&>(self).unload(p.as<key_t>("name"_key));
            return dynamic{};
          },
          attr<DisplayName>("unload"),
          attr<Description>("Remove a previously loaded scene so subsequent find() calls for it "
                            "return null. Params: \"name\" (key_t).")});
  proto->addMethod(
      "find"_key,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            dynamic result;
            if (auto found = static_cast<scene_manager&>(self).find(p.as<key_t>("name"_key)))
              result["scene"_key] = std::static_pointer_cast<dynamic>(found);
            return result;
          },
          attr<DisplayName>("find"),
          attr<Description>("Look up a previously loaded scene by its load() name. Params: \"name\" "
                            "(key_t). Returns null if not currently loaded.")});
  (*proto)[dynamic::CLASS].addAttribute(attr<DisplayName>("Scene Manager"));
  (*proto)[dynamic::CLASS].addAttribute(
      attr<Description>("Per-session scene load/unload/lookup service. Scenes are not stored directly "
                        "on the session context -- all access goes through this class, keyed by a "
                        "caller-supplied name rather than nested inside one another."));
  dynamic::addClass("genie"_key, std::move(proto));
}

} // namespace bdg::genie
