// MIT License © 2026 Binary Dice Games
/// @file genie_context.cpp
/// @brief Implementation of genie::context.
#include "src/editor/animation_session.hpp"
#include "src/server/genie_context.hpp"
#include "src/logging/genie_log.hpp"

namespace bdg::genie {

using namespace bdg::bison;

void context::attach_managers(const wish::sync_context_ptr& sync_ctx) {
  files = std::make_shared<file_system>(resource_dir);
  files->register_root();
  extensions = std::make_shared<extension_host>();
  package_manager = package_manager::instantiate(files);
  std::weak_ptr<genie::package_manager> weak_packages = package_manager;
  files->set_missing_hint([weak_packages](const std::string& rel) {
    auto pm = weak_packages.lock();
    return pm ? pm->missing_file_hint(rel) : std::string{};
  });
  asset_manager = asset_manager::instantiate(resource_dir, sync_ctx);
  scene_manager = scene_manager::instantiate(resource_dir);
  scene_manager->set_package_manager(package_manager);
  event_manager = event_manager::instantiate();
  package_manager->set_event_manager(event_manager);
  scene_loader = scene_loader::instantiate(scene_manager, asset_manager, event_manager, resource_dir);
  editor_manager = editor_manager::instantiate(scene_manager, event_manager);
  audio_manager = audio_manager::instantiate(asset_manager, resource_dir);
  physics_manager = physics_manager::instantiate(event_manager);
  physics_manager->set_asset_manager(asset_manager);
  nav_manager = nav_manager::instantiate(event_manager);
  nav_manager->set_asset_manager(asset_manager);
  input_manager = input_manager::instantiate(event_manager, resource_dir);
  animation_manager =
      animation_manager::instantiate(event_manager, asset_manager);
  property_animation_manager = std::make_shared<genie::property_animation_manager>(event_manager, asset_manager);
  animation_session = std::make_shared<genie::animation_session>();
  particle_manager = particle_manager::instantiate(
      event_manager, asset_manager, physics_manager);
#ifdef GENIE_VIDEO_ENABLED
  video_manager =
      video_manager::instantiate(asset_manager, audio_manager, resource_dir);
#endif
  coroutine_manager = coroutine_manager::instantiate();
  performance_manager = performance_manager::instantiate(capture);
  net_services net;
  net.scenes = scene_manager;
  net.events = event_manager;
  // Tests and tools may supply a driver factory; otherwise the build's
  // default (UDP with GENIE_ENABLE_NET, none in the browser build).
  net.make_driver = make_net_driver ? make_net_driver : std::function<std::unique_ptr<net_driver>()>{&make_default_net_driver};
  net.content_hash = [dir = resource_dir] { return project_content_hash(dir); };
  network_manager = network_manager::instantiate(std::move(net));
  std::weak_ptr<genie::network_manager> weak_net = network_manager;
  physics_manager->set_remote_query([weak_net](const object& obj) {
    auto nm = weak_net.lock();
    return nm && nm->is_remote(obj);
  });
  prefab_manager = prefab_manager::instantiate(resource_dir, asset_manager, scene_manager, event_manager);
  script_services services;
  services.scenes = scene_manager;
  services.loader = scene_loader;
  services.events = event_manager;
  services.assets = asset_manager;
  services.coroutines = coroutine_manager;
  services.audio = audio_manager;
  services.input = input_manager;
  services.nav = nav_manager;
  services.physics = physics_manager;
  services.animation = animation_manager;
  services.packages = package_manager;
  services.resource_dir = resource_dir;
  std::weak_ptr<genie::prefab_manager> weak_prefab_maker = prefab_manager;
  services.make_prefab_instance = [weak_prefab_maker](const std::string& path) -> std::shared_ptr<object> {
    auto prefabs = weak_prefab_maker.lock();
    if (!prefabs)
      throw std::runtime_error("no prefab manager");
    return prefabs->make_instance(path);
  };
  std::weak_ptr<genie::editor_manager> weak_editor = editor_manager;
  services.request_quit = [handler = on_quit_requested, weak_editor] {
    if (auto em = weak_editor.lock(); em && em->ui_attached()) {
      log_info(kLogScripting, "genie.app.quit() ignored while playing in the editor");
      return;
    }
    if (handler)
      handler();
    else
      log_info(kLogScripting, "genie.app.quit(): this application cannot quit");
  };
  // Read at each use: tests and tools may replace the network manager.
  services.network = [this] { return network_manager; };
  script_manager = script_manager::instantiate(std::move(services));
  std::weak_ptr<genie::scene_loader> weak_loader = scene_loader;
  scene_manager->set_on_claimed([weak_loader](key_t name) {
    if (auto loader = weak_loader.lock())
      if (auto readable = lookup_registered_key_name(name.id))
        loader->cancel_name(*readable);
  });
  // A scene loaded after its prefabs changed is brought up to date on load
  // (spec/24_prefabs/DESIGN.md section 6.5).
  std::weak_ptr<genie::prefab_manager> weak_prefabs = prefab_manager;
  scene_manager->set_on_loaded([weak_prefabs](scene& sc) {
    if (auto prefabs = weak_prefabs.lock())
      prefabs->sync_scene(sc);
  });
}

scene_ptr context::begin_scene_frame() {
  if (!scene_manager)
    return nullptr;
  scene_manager->apply_switch();
  if (package_manager)
    package_manager->process_pending(); // after the switch: acquire before release
  scene_ptr current = scene_manager->active_scene();
  if (has_ticked_scene && ticked_scene.lock() != current) {
    // Extensions and scripts first: their stop/destroy code may still use the
    // other managers.
    if (extensions)
      extensions->stop_scene(*this);
    if (script_manager)
      script_manager->clear();
    if (physics_manager)
      physics_manager->reset_worlds();
    if (nav_manager)
      nav_manager->release_scene_state();
    if (animation_manager)
      animation_manager->release_scene_state();
    if (property_animation_manager)
      property_animation_manager->release_scene_state();
    if (particle_manager)
      particle_manager->release_scene_state();
#ifdef GENIE_VIDEO_ENABLED
    if (video_manager)
      video_manager->release_scene_state();
#endif
    if (audio_manager)
      audio_manager->release_scene_state();
    simulation_clock_reset.store(true, std::memory_order_release);
  }
  ticked_scene = current;
  has_ticked_scene = current != nullptr;
  return current;
}

dynamic_ptr context::find_manager(key_t klass) const {
  auto as_dynamic = [](const auto& mgr) -> dynamic_ptr {
    if (!mgr)
      return dynamic_ptr{nullptr};
    return std::static_pointer_cast<dynamic>(mgr);
  };
  if (klass == "__GenieAssetManager"_key)
    return as_dynamic(asset_manager);
  if (klass == "__GenieSceneManager"_key)
    return as_dynamic(scene_manager);
  if (klass == "__GenieSceneLoader"_key)
    return as_dynamic(scene_loader);
  if (klass == "__GenieEventManager"_key)
    return as_dynamic(event_manager);
  if (klass == "__GenieEditorManager"_key)
    return as_dynamic(editor_manager);
  if (klass == "__GenieAudioManager"_key)
    return as_dynamic(audio_manager);
  if (klass == "__GeniePhysicsManager"_key)
    return as_dynamic(physics_manager);
  if (klass == "__GenieNavManager"_key)
    return as_dynamic(nav_manager);
  if (klass == "__GenieInputManager"_key)
    return as_dynamic(input_manager);
  if (klass == "__GenieAnimationManager"_key)
    return as_dynamic(animation_manager);
  if (klass == "__GenieParticleManager"_key)
    return as_dynamic(particle_manager);
#ifdef GENIE_VIDEO_ENABLED
  if (klass == "__GenieVideoManager"_key)
    return as_dynamic(video_manager);
#endif
  if (klass == "__GenieCoroutineManager"_key)
    return as_dynamic(coroutine_manager);
  if (klass == "__GenieScriptManager"_key)
    return as_dynamic(script_manager);
  if (klass == "__GeniePrefabManager"_key)
    return as_dynamic(prefab_manager);
  if (klass == "__GeniePackageManager"_key)
    return as_dynamic(package_manager);
  if (klass == "__GeniePerformance"_key)
    return as_dynamic(performance_manager);
  if (klass == "__GenieNetworkManager"_key)
    return as_dynamic(network_manager);
  return dynamic_ptr{nullptr};
}

} // namespace bdg::genie
