// MIT License © 2026 Binary Dice Games
/// @file genie_context.cpp
/// @brief Implementation of genie::context.
#include "src/animation/animation_manager.hpp"
#include "src/animation/property_animation_manager.hpp"
#include "src/assets/asset_manager.hpp"
#include "src/audio/audio_manager.hpp"
#ifndef GENIE_PLAYER_ONLY
#include "src/editor/animation_session.hpp"
#include "src/editor/editor_manager.hpp"
#endif // GENIE_PLAYER_ONLY
#include "src/events/event_manager.hpp"
#include "src/extensions/extension_host.hpp"
#include "src/game_ui/ui_manager.hpp"
#include "src/i18n/localization_manager.hpp"
#include "src/input/cursor_manager.hpp"
#include "src/input/input_manager.hpp"
#include "src/input/touch_overlay.hpp"
#include "src/loading/scene_loader.hpp"
#include "src/navigation/nav_manager.hpp"
#include "src/vision/vision_manager.hpp"
#include "src/net/network_manager.hpp"
#include "src/packaging/vfs.hpp"
#include "src/particle/particle_manager.hpp"
#include "src/persistence/save_manager.hpp"
#include "src/persistence/settings_store.hpp"
#include "src/physics/physics_manager.hpp"
#include "src/render/video_settings.hpp"
#include "src/scene/path_mover.hpp"
#include "src/scripting/coroutine_manager.hpp"
#include "src/scripting/script_manager.hpp"
#include "src/server/genie_context.hpp"
#include "src/logging/genie_log.hpp"
#include "src/config/config.hpp"
#include "src/server/cull_volume_fader.hpp"
#include "src/server/package_manager.hpp"
#include "src/server/performance_manager.hpp"
#include "src/server/prefab_manager.hpp"
#include "src/server/scene_manager.hpp"
#include "src/video/video_manager.hpp"

namespace bdg::genie {

using namespace bdg::bison;

void apply_engine_setting(const std::string& key, const bison::field& value, genie::audio_manager* audio,
                          genie::localization_manager* localization, genie::ui_manager* ui,
                          genie::video_settings_state* video) {
  auto number = [&]() -> std::optional<float> {
    if (value.is<float>() || value.is<int32_t>())
      return value.get_as<float>();
    log_warning(kLogScene, "setting '" + key + "' must be a number");
    return std::nullopt;
  };
  if (key == "audio.master_volume" || key == "audio.music_volume" || key == "audio.sfx_volume") {
    const auto v = number();
    const audio_bus bus = key == "audio.master_volume" ? audio_bus::master
        : key == "audio.music_volume"                  ? audio_bus::music
                                                       : audio_bus::sfx;
    if (v && audio)
      audio->set_bus_volume(bus, *v);
  } else if (key == "locale.language") {
    if (localization && value.is<std::string>())
      localization->set_language(value.get_as<std::string>());
  } else if (key == "ui.scale") {
    const auto v = number();
    if (v && ui)
      ui->set_ui_scale(*v);
  } else if (key == "ui.text_scale") {
    const auto v = number();
    if (v && ui)
      ui->set_text_scale(*v);
  } else if (key == "video.fullscreen" || key == "video.vsync") {
    if (!value.is<bool>())
      log_warning(kLogScene, "setting '" + key + "' must be true or false");
    else if (video)
      video->set_flag(key, value.as<bool>());
  } else if (key == "video.resolution" || key == "video.display_mode") {
    if (!value.is<std::string>() || !parse_display_mode(value.as<std::string>()))
      log_warning(kLogScene, "setting '" + key + "' must look like 1920x1080 (or 1920x1080@60)");
    else if (video)
      video->set_mode(key, value.as<std::string>());
  }
}

std::optional<bison::field> engine_setting_default(const std::string& key, const genie::audio_manager* audio,
                                                   const genie::localization_manager* localization,
                                                   const genie::ui_manager* ui) {
  if (key == "audio.master_volume" && audio)
    return field{audio->bus_volume(audio_bus::master)};
  if (key == "audio.music_volume" && audio)
    return field{audio->bus_volume(audio_bus::music)};
  if (key == "audio.sfx_volume" && audio)
    return field{audio->bus_volume(audio_bus::sfx)};
  if (key == "locale.language" && localization)
    return field{localization->language()};
  if (key == "ui.scale" && ui)
    return field{ui->ui_scale()};
  if (key == "ui.text_scale" && ui)
    return field{ui->text_scale()};
  // The window the app opened (--width/--height/--fullscreen, config video.*).
  if (key == "video.fullscreen")
    return field{genie::config::get_as<bool>("video.fullscreen", false)};
  if (key == "video.vsync")
    return field{genie::config::get_as<bool>("video.vsync", false)};
  if (key == "video.resolution") {
    const display_mode mode{genie::config::get_as<int32_t>("video.width", 1280),
                            genie::config::get_as<int32_t>("video.height", 720)};
    return field{format_resolution(mode)};
  }
  return std::nullopt;
}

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
  localization_manager = localization_manager::instantiate(files, event_manager);
  // The session language (--lang, set_language over RMI) is wish's
  // (spec/44_game_ui section 3.2); resolved against the shipped languages.
  if (!language().empty())
    localization_manager->set_language(language());
  ui_manager = ui_manager::instantiate();
  package_manager->set_event_manager(event_manager);
  scene_loader = scene_loader::instantiate(scene_manager, asset_manager, event_manager, resource_dir);
  save_manager = save_manager::instantiate(scene_manager, scene_loader, event_manager, resource_dir);
  // Before anything reads it: the player's settings below live there too.
  if (!save_dir.empty())
    save_manager->set_directory(save_dir);
  save_manager->set_global_seed(genie::config::get_as<std::string>("persistence.global_scene", std::string{}));
  save_manager->reset_globals_now(); // the global tree (spec/43_persistence section 3.1)
#ifndef GENIE_PLAYER_ONLY
  editor_manager = editor_manager::instantiate(scene_manager, event_manager);
#endif // GENIE_PLAYER_ONLY
  audio_manager = audio_manager::instantiate(asset_manager, resource_dir);
  // Player settings next to the save slots (spec/44_game_ui section 8.2);
  // the well-known keys are applied on the frame thread by update_session().
  video_settings = std::make_shared<video_settings_state>();
  ui_manager->set_video_settings(video_settings);
  settings_store = settings_store::instantiate(save_manager->directory() / "settings.json");
  settings_store->set_applier([weak_audio = std::weak_ptr<genie::audio_manager>(audio_manager),
                                  weak_loc = std::weak_ptr<genie::localization_manager>(localization_manager),
                                  weak_ui = std::weak_ptr<genie::ui_manager>(ui_manager),
                                  weak_video = std::weak_ptr<genie::video_settings_state>(video_settings)](
                                  const std::string& key, const bison::field& value) {
    apply_engine_setting(key, value, weak_audio.lock().get(), weak_loc.lock().get(), weak_ui.lock().get(),
                         weak_video.lock().get());
  });
  settings_store->set_default_provider([weak_audio = std::weak_ptr<genie::audio_manager>(audio_manager),
                                          weak_loc = std::weak_ptr<genie::localization_manager>(localization_manager),
                                          weak_ui = std::weak_ptr<genie::ui_manager>(ui_manager)](
                                          const std::string& key) {
    return engine_setting_default(key, weak_audio.lock().get(), weak_loc.lock().get(), weak_ui.lock().get());
  });
  settings_store->load();
  ui_manager->set_event_manager(event_manager);
  ui_manager->set_audio_manager(audio_manager);
  ui_manager->set_game_time(game_time);
  physics_manager = physics_manager::instantiate(event_manager);
  physics_manager->set_asset_manager(asset_manager);
  nav_manager = nav_manager::instantiate(event_manager);
  nav_manager->set_asset_manager(asset_manager);
  vision_manager = vision_manager::instantiate(event_manager);
  vision_manager->set_asset_manager(asset_manager);
  vision_manager->set_scene_manager(scene_manager);
  cull_volume_fader = std::make_shared<genie::cull_volume_fader>();
  input_manager = input_manager::instantiate(event_manager, resource_dir);
  input_manager->set_injector(injected_input);
  input_manager->set_touch_overlay(touch_overlay::from_config());
  cursor_manager = cursor_manager::instantiate(asset_manager);
  install_builtin_ui_action_map(*input_manager); // a project's own "UI" map replaces it
  ui_manager->set_input_manager(input_manager);    // input prompts (spec/44_game_ui 6.12)
  animation_manager =
      animation_manager::instantiate(event_manager, asset_manager);
  property_animation_manager = std::make_shared<genie::property_animation_manager>(event_manager, asset_manager);
  path_mover = std::make_shared<genie::path_mover>(event_manager);
#ifndef GENIE_PLAYER_ONLY
  animation_session = std::make_shared<genie::animation_session>();
#endif // GENIE_PLAYER_ONLY
  particle_manager = particle_manager::instantiate(
      event_manager, asset_manager, physics_manager);
  video_manager =
      video_manager::instantiate(asset_manager, audio_manager, resource_dir);
  coroutine_manager = coroutine_manager::instantiate();
  // One game time scale for every simulation clock (spec/44_game_ui 9.5).
  physics_manager->set_game_time(game_time);
  vision_manager->set_game_time(game_time);
  cull_volume_fader->set_game_time(game_time);
  animation_manager->set_game_time(game_time);
  property_animation_manager->set_game_time(game_time);
  path_mover->set_game_time(game_time);
  particle_manager->set_game_time(game_time);
  coroutine_manager->set_game_time(game_time);
  performance_manager = performance_manager::instantiate(capture);
  net_services net;
  net.scenes = scene_manager;
  net.events = event_manager;
  // Tests and tools may supply a driver factory; otherwise the build's
  // default (UDP with GENIE_ENABLE_NET, none in the browser build).
  net.make_driver = make_net_driver ? make_net_driver : std::function<std::unique_ptr<net_driver>()>{&make_default_net_driver};
  net.content_hash = [dir = resource_dir] { return project_content_hash(dir); };
  net.game_time = game_time;
  network_manager = network_manager::instantiate(std::move(net));
  std::weak_ptr<genie::network_manager> weak_net = network_manager;
  const auto is_remote = [weak_net](const object& obj) {
    auto nm = weak_net.lock();
    return nm && nm->is_remote(obj);
  };
  physics_manager->set_remote_query(is_remote);
  path_mover->set_remote_query(is_remote);
  physics_manager->set_before_step(
      [mover = std::weak_ptr<genie::path_mover>(path_mover)](scene& sc, float dt) {
        if (const auto m = mover.lock())
          m->step_bodies(sc, dt);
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
  services.cursor = cursor_manager;
  services.nav = nav_manager;
  services.vision = vision_manager;
  services.physics = physics_manager;
  services.animation = animation_manager;
  services.packages = package_manager;
  services.localization = localization_manager;
  services.ui = ui_manager;
  services.settings = settings_store;
  services.time = game_time;
  services.resource_dir = resource_dir;
  std::weak_ptr<genie::prefab_manager> weak_prefab_maker = prefab_manager;
  services.open_url = [handler = on_open_url](const std::string& url) {
    if (!handler)
      log_info(kLogScripting, "genie.open_url() ignored: no browser here (" + url + ")");
    return handler && handler(url);
  };
  services.make_prefab_instance = [weak_prefab_maker](const std::string& path) -> std::shared_ptr<object> {
    auto prefabs = weak_prefab_maker.lock();
    if (!prefabs)
      throw std::runtime_error("no prefab manager");
    return prefabs->make_instance(path);
  };
#ifdef GENIE_PLAYER_ONLY
  services.request_quit = [handler = on_quit_requested] {
#else
  std::weak_ptr<genie::editor_manager> weak_editor = editor_manager;
  services.request_quit = [handler = on_quit_requested, weak_editor] {
    if (auto em = weak_editor.lock(); em && em->ui_attached()) {
      log_info(kLogScripting, "genie.app.quit() ignored while playing in the editor");
      return;
    }
#endif // GENIE_PLAYER_ONLY
    if (handler)
      handler();
    else
      log_info(kLogScripting, "genie.app.quit(): this application cannot quit");
  };
  // Read at each use: tests and tools may replace the network manager.
  services.network = [this] { return network_manager; };
  services.saves = save_manager;
  script_manager = script_manager::instantiate(std::move(services));
  ui_manager->set_localization(localization_manager);
  // UI bindings (spec/44_game_ui section 8.2).
  ui_binding_services bindings;
  bindings.settings = settings_store;
  bindings.storage = [weak_scripts = std::weak_ptr<genie::script_manager>(script_manager)](
                         const std::string& key) -> std::optional<bison::field> {
    auto sm = weak_scripts.lock();
    return sm && sm->runtime() ? sm->runtime()->storage_value(key) : std::nullopt;
  };
  bindings.global_scene = [weak_scenes = std::weak_ptr<genie::scene_manager>(scene_manager)]() -> scene* {
    auto sm = weak_scenes.lock();
    return sm ? sm->global_scene().get() : nullptr;
  };
  bindings.loading_progress = [weak_loader = std::weak_ptr<genie::scene_loader>(scene_loader)] {
    auto l = weak_loader.lock();
    return l ? l->current_progress() : std::nullopt;
  };
  bindings.engine = [weak_loc = std::weak_ptr<genie::localization_manager>(localization_manager)](
                        const std::string& name) -> std::optional<bison::field> {
    auto loc = weak_loc.lock();
    if (name == "language" && loc)
      return bison::field{loc->language()};
    return std::nullopt;
  };
  ui_manager->set_binding_services(std::move(bindings));
  script_manager->set_game_time(game_time);
  // Saves reach scripts and per-object runtime state through hooks, so the
  // persistence code depends on no gameplay manager (spec/43_persistence).
  {
    save_hooks hooks;
    std::weak_ptr<genie::script_manager> weak_scripts = script_manager;
    auto ids_as_keys = [](const std::vector<std::uint32_t>& ids) {
      std::vector<key_t> keys;
      keys.reserve(ids.size());
      for (std::uint32_t id : ids)
        keys.push_back(key_t{static_cast<hash_t>(id)});
      return keys;
    };
    hooks.before_capture = [this, weak_scripts](const std::vector<std::uint32_t>& ids) {
      if (auto sm = weak_scripts.lock(); sm && sm->runtime())
        sm->runtime()->prepare_save(ids);
      const scene_ptr active = scene_manager->active_scene(), global = scene_manager->global_scene();
      path_mover->prepare_save(ids, [&](key_t id) {
        object* found = active ? active->find_object(id) : nullptr;
        return found || !global ? found : global->find_object(id);
      });
    };
    hooks.restored_objects = [weak_scripts](const std::vector<std::uint32_t>& ids) {
      if (auto sm = weak_scripts.lock(); sm && sm->runtime())
        sm->runtime()->mark_restored(ids);
    };
    hooks.globals_replaced = [weak_scripts] {
      if (auto sm = weak_scripts.lock(); sm && sm->runtime())
        sm->runtime()->clear_global_instances();
    };
    hooks.release_objects = [this, weak_scripts, ids_as_keys](const std::vector<std::uint32_t>& ids) {
      if (auto sm = weak_scripts.lock(); sm && sm->runtime())
        sm->runtime()->release_objects(ids);
      const auto keys = ids_as_keys(ids);
      if (physics_manager)
        physics_manager->forget_objects(keys);
      if (audio_manager)
        audio_manager->forget_objects(keys);
      if (particle_manager)
        particle_manager->forget_objects(keys);
      if (animation_manager)
        animation_manager->forget_objects(keys);
      if (property_animation_manager)
        property_animation_manager->forget_objects(keys);
      if (video_manager)
        video_manager->forget_objects(keys);
    };
    // spec/43_persistence section 10: only the host (or an offline
    // session) saves and loads.
    hooks.may_save = [this] { return !network_manager || network_manager->is_host(); };
    save_manager->set_hooks(std::move(hooks));
  }
  if (save_manager)
    save_manager->add_participant(key_t{"vision"}, vision_manager);
  if (audio_manager) {
    music_participant = audio_manager::music_save_participant(audio_manager);
    save_manager->add_participant(key_t{"music"}, music_participant);
  }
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

scene_ptr context::shown_scene() const {
  if (has_ticked_scene)
    return ticked_scene;
  return scene_waiting || !scene_manager ? nullptr : scene_manager->active_scene();
}

scene_ptr context::begin_scene_frame(deferred_capable_renderer* gpu) {
  if (!scene_manager)
    return nullptr;
  scene_manager->apply_switch();
  if (package_manager)
    package_manager->process_pending(); // after the switch: acquire before release
  scene_ptr current = scene_manager->active_scene();
  const simulation_state state = simulation_now();
  if (state == simulation_state::stopped)
    start_gate.reset();
  const bool runs = state == simulation_state::running || pending_steps.load(std::memory_order_acquire) > 0;
  scene_waiting = runs && current && asset_manager &&
      !start_gate.ready(*current, scene_manager->global_scene().get(), *asset_manager, resource_dir, gpu);
  scene_manager->set_started(current != nullptr && !scene_waiting);
  if (scene_waiting)
    return nullptr;
  if (has_ticked_scene && ticked_scene != current) {
    // Extensions and scripts first: their stop/destroy code may still use the
    // other managers.
    if (extensions)
      extensions->stop_scene(*this);
    // The global tree's scripts outlive scene switches (spec/43 section 6.4).
    if (script_manager && script_manager->runtime())
      script_manager->runtime()->clear_scene_instances();
    if (physics_manager)
      physics_manager->reset_worlds();
    if (nav_manager)
      nav_manager->release_scene_state();
    if (vision_manager)
      vision_manager->reset_clock();
    if (cull_volume_fader)
      cull_volume_fader->reset_clock();
    if (animation_manager)
      animation_manager->release_scene_state();
    if (property_animation_manager)
      property_animation_manager->release_scene_state();
    if (particle_manager)
      particle_manager->release_scene_state();
    if (video_manager)
      video_manager->release_scene_state();
    if (audio_manager)
      audio_manager->release_scene_state();
    simulation_clock_reset.store(true, std::memory_order_release);
  }
  if (ui_manager) {
    std::vector<std::uint64_t> loaded;
    scene_manager->for_each_scene([&](bison::key_t, scene& sc) { loaded.push_back(sc.serial()); });
    if (scene_ptr global = scene_manager->global_scene())
      loaded.push_back(global->serial());
    ui_manager->release_unloaded_scenes(loaded);
  }
  ticked_scene = current;
  has_ticked_scene = current != nullptr;
  return current;
}

#ifndef GENIE_PLAYER_ONLY
void context::reload_built_assets() {
  if (!package_manager || !asset_manager)
    return;
  if (const auto since = package_manager->take_built_since()) {
    // Some file systems keep times to 2 seconds only.
    if (asset_manager->reload_all(*since - std::chrono::seconds(2)) != 0)
      dirty.store(wish::kDirtySettleFrames, std::memory_order_release);
    prefabs_built = true;
  }
  // Prefabs stay as they are while the game plays: Stop brings back the
  // edited scene, whose instances follow then.
  if (!prefabs_built || !prefab_manager || simulation_now() != simulation_state::stopped)
    return;
  prefabs_built = false;
  if (prefab_manager->sync_all() != 0)
    dirty.store(wish::kDirtySettleFrames, std::memory_order_release);
}
#endif // GENIE_PLAYER_ONLY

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
  if (klass == "__GenieSaveManager"_key)
    return as_dynamic(save_manager);
  if (klass == "__GenieLocalizationManager"_key)
    return as_dynamic(localization_manager);
  if (klass == "__GenieUiManager"_key)
    return as_dynamic(ui_manager);
  if (klass == "__GenieSettingsStore"_key)
    return as_dynamic(settings_store);
  if (klass == "__GenieEventManager"_key)
    return as_dynamic(event_manager);
#ifndef GENIE_PLAYER_ONLY
  if (klass == "__GenieEditorManager"_key)
    return as_dynamic(editor_manager);
#endif // GENIE_PLAYER_ONLY
  if (klass == "__GenieAudioManager"_key)
    return as_dynamic(audio_manager);
  if (klass == "__GeniePhysicsManager"_key)
    return as_dynamic(physics_manager);
  if (klass == "__GenieNavManager"_key)
    return as_dynamic(nav_manager);
  if (klass == "__GenieVisionManager"_key)
    return as_dynamic(vision_manager);
  if (klass == "__GenieInputManager"_key)
    return as_dynamic(input_manager);
  if (klass == "__GenieCursorManager"_key)
    return as_dynamic(cursor_manager);
  if (klass == "__GenieAnimationManager"_key)
    return as_dynamic(animation_manager);
  if (klass == "__GenieParticleManager"_key)
    return as_dynamic(particle_manager);
  if (klass == "__GenieVideoManager"_key)
    return as_dynamic(video_manager);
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
