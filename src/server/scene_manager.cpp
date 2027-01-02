// MIT License © 2026 Binary Dice Games
/// @file scene_manager.cpp
/// @brief Registers and implements the per-session scene manager.
#include "src/server/scene_manager.hpp"
#include "src/server/package_manager.hpp"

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

std::string scene_manager::holder_of(key_t name) {
  return "scene:" + std::to_string(name.id);
}

key_t scene_manager::global_key() {
  static const key_t key = [] {
    register_key_name(hash(kGlobalName), kGlobalName);
    return key_t{hash(kGlobalName)};
  }();
  return key;
}

void scene_manager::refuse_global(key_t name, const char* what) {
  if (name == global_key())
    throw std::runtime_error(std::string{"genie::scene_manager: "} + what +
                             "() cannot be used on the global scene \"__global\"");
}

scene_ptr scene_manager::global_scene() const {
  return *global_.rlock();
}

void scene_manager::set_global_scene(scene_ptr sc) {
  if (sc) {
    (*sc)["name"_key] = std::string{kGlobalName};
    sc->for_each_layer_ordered([](key_t, layer& l) { l.link_objects(); });
    sc->reindex_objects();
  }
  *global_.wlock() = std::move(sc);
}

scene_ptr scene_manager::load(const std::string& path, key_t name) {
  refuse_global(name, "load");
  if (switch_guard_ && name.id != 0U && name == active())
    switch_guard_(name);
  // Acquire the new scene's packages before the scene it replaces releases
  // its own (spec/36_asset_packages section 4.2).
  auto pm = packages();
  const std::string loading = "loading:" + holder_of(name);
  if (pm)
    pm->acquire_scene(loading, path);
  scene_ptr loaded;
  try {
    loaded = scene::load(path, resource_dir_);
  } catch (...) {
    if (pm)
      pm->release(loading);
    throw;
  }
  if (on_claimed_)
    on_claimed_(name);
  publish_loaded(name, loaded, pm ? loading : std::string{});
  return loaded;
}

void scene_manager::publish_loaded(key_t name, scene_ptr sc, const std::string& packages_from) {
  publish(name, std::move(sc), packages_from, true);
}

void scene_manager::publish_restored(key_t name, scene_ptr sc, const std::string& packages_from) {
  publish(name, std::move(sc), packages_from, false);
}

void scene_manager::publish(key_t name, scene_ptr sc, const std::string& packages_from, bool run_hook) {
  refuse_global(name, "load");
  if (switch_guard_ && name.id != 0U && name == active())
    switch_guard_(name);
  // Loose mode: the links are known now that the scene is read (the
  // catalog lists them for a built scene); acquire before the store
  // releases the replaced scene's.
  if (auto pm = packages(); pm && !packages_from.empty())
    pm->acquire_links(packages_from, sc->packages());
  store(name, sc, true, packages_from);
  if (run_hook && on_loaded_)
    on_loaded_(*sc);
}

void scene_manager::store(key_t name, scene_ptr sc, bool may_activate, const std::string& packages_from) {
  bool replaced = false;
  {
    auto lk = scenes_.wlock();
    replaced = lk->count(name) != 0;
    (*lk)[name] = std::move(sc);
  }
  if (auto pm = packages())
    pm->transfer(packages_from, holder_of(name)); // empty from: drops the replaced scene's
  auto sw = switch_.wlock();
  if (replaced && sw->previous == name)
    sw->previous = key_t{0U};
  if (may_activate && sw->active.id == 0U)
    sw->active = name;
}

void scene_manager::set_active(key_t name) {
  refuse_global(name, "set_active");
  if (!find(name))
    throw std::runtime_error("genie::scene_manager: set_active() needs a loaded scene");
  if (switch_guard_ && name != active())
    switch_guard_(name);
  switch_.wlock()->pending = name;
}

key_t scene_manager::active() const {
  return switch_.rlock()->active;
}

scene_ptr scene_manager::active_scene() const {
  const key_t name = active();
  return name.id != 0U ? find(name) : nullptr;
}

key_t scene_manager::previous() const {
  return switch_.rlock()->previous;
}

void scene_manager::apply_switch() {
  auto sw = switch_.wlock();
  if (!sw->pending)
    return;
  const key_t next = *sw->pending;
  sw->pending.reset();
  if (next == sw->active || !find(next))
    return;
  if (sw->active.id != 0U && !sw->loading_screens.count(sw->active))
    sw->previous = sw->active;
  if (sw->previous == next)
    sw->previous = key_t{0U};
  sw->active = next;
}

void scene_manager::mark_loading_screen(key_t name) {
  switch_.wlock()->loading_screens[name] = true;
}

scene_ptr scene_manager::create(key_t name) {
  refuse_global(name, "create");
  auto sc = dynamic::instantiate<scene>("genie"_key, "Scene"_key);
  store(name, sc, true);
  return sc;
}

scene_ptr scene_manager::add(key_t name, scene_ptr sc) {
  refuse_global(name, "add");
  if (!sc)
    throw std::runtime_error(
        "genie::scene_manager: add() needs a Scene object");
  // Same post-processing scene::load() applies, so a scene assembled from
  // separately created layers/objects behaves like a loaded one.
  sc->for_each_layer_ordered([](key_t, layer& l) { l.link_objects(); });
  sc->reindex_objects();
  store(name, sc, true);
  return sc;
}

scene_ptr scene_manager::add_scratch(key_t name, scene_ptr sc) {
  if (!sc)
    throw std::runtime_error("genie::scene_manager: add() needs a Scene object");
  refuse_global(name, "add_scratch");
  sc->for_each_layer_ordered([](key_t, layer& l) { l.link_objects(); });
  sc->reindex_objects();
  store(name, sc, false);
  return sc;
}

void scene_manager::unload(key_t name) {
  refuse_global(name, "unload");
  if (on_claimed_)
    on_claimed_(name);
  scenes_.wlock()->erase(name);
  if (auto pm = packages())
    pm->release(holder_of(name));
  auto sw = switch_.wlock();
  if (sw->active == name)
    sw->active = key_t{0U};
  if (sw->previous == name)
    sw->previous = key_t{0U};
  sw->loading_screens.erase(name);
}

scene_ptr scene_manager::find(key_t name) const {
  if (name == global_key())
    return global_scene();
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
      "set_active"_rkey,
      method{
          [](dynamic& self, const dynamic& p) -> dynamic {
            static_cast<scene_manager&>(self).set_active(key_param(p, "name"_key));
            return dynamic{};
          },
          attr<DisplayName>("set_active"),
          attr<Description>("Make a loaded scene the one that is simulated, from the next frame. "
                            "Params: \"name\" (key_t).")});
  proto->addMethod(
      "active"_rkey,
      method{
          [](dynamic& self, const dynamic&) -> dynamic {
            dynamic result;
            result["name"_key] = static_cast<scene_manager&>(self).active();
            return result;
          },
          attr<DisplayName>("active"),
          attr<Description>("Returns \"name\" (key_t) of the active scene, zero if none.")});
  proto->addMethod(
      "started"_rkey,
      method{
          [](dynamic& self, const dynamic&) -> dynamic {
            dynamic result;
            result["started"_key] = static_cast<scene_manager&>(self).started();
            return result;
          },
          attr<DisplayName>("started"),
          attr<Description>("Returns \"started\" (bool): false while the active scene still waits for its assets.")});
  proto->addMethod(
      "previous"_rkey,
      method{
          [](dynamic& self, const dynamic&) -> dynamic {
            dynamic result;
            result["name"_key] = static_cast<scene_manager&>(self).previous();
            return result;
          },
          attr<DisplayName>("previous"),
          attr<Description>("Returns \"name\" (key_t) of the previously active scene (loading screens "
                            "skipped), zero if none.")});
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
