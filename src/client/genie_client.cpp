// MIT License © 2026 Binary Dice Games
/// @file genie_client.cpp
/// @brief Implementation of genie::client.
#include "src/client/genie_client.hpp"

#include <stdexcept>
#include <unordered_map>

namespace bdg::genie {

using namespace bdg::bison;

key_t client::manager_class_key(const std::string& name) {
  static const std::unordered_map<std::string, key_t> table = {
      {"scene_manager", "__GenieSceneManager"_key},
      {"asset_manager", "__GenieAssetManager"_key},
      {"event_manager", "__GenieEventManager"_key},
      {"editor_manager", "__GenieEditorManager"_key},
      {"audio_manager", "__GenieAudioManager"_key},
      {"physics_manager", "__GeniePhysicsManager"_key},
      {"nav_manager", "__GenieNavManager"_key},
      {"input_manager", "__GenieInputManager"_key},
      {"cursor_manager", "__GenieCursorManager"_key},
      {"animation_manager", "__GenieAnimationManager"_key},
      {"particle_manager", "__GenieParticleManager"_key},
      {"video_manager", "__GenieVideoManager"_key},
      {"coroutine_manager", "__GenieCoroutineManager"_key},
      {"script_manager", "__GenieScriptManager"_key},
      {"performance", "__GeniePerformance"_key},
      {"prefab_manager", "__GeniePrefabManager"_key},
      {"network_manager", "__GenieNetworkManager"_key},
      {"scene_loader", "__GenieSceneLoader"_key},
      {"save_manager", "__GenieSaveManager"_key},
      {"localization_manager", "__GenieLocalizationManager"_key},
      {"ui_manager", "__GenieUiManager"_key},
      {"settings_store", "__GenieSettingsStore"_key},
      {"vision_manager", "__GenieVisionManager"_key},
  };
  auto it = table.find(name);
  return it != table.end() ? it->second : key_t{0U};
}

std::future<rmi::proxy::dynamic> client::find_manager(const std::string& name) {
  key_t klass = manager_class_key(name);
  if (klass == key_t{0U})
    throw std::invalid_argument(
        "genie::client: unknown manager '" + name + "'");
  return instantiate("genie"_key, klass);
}

std::optional<rmi::proxy::dynamic> client::ref_proxy(
    const dynamic& result,
    key_t field) {
  const auto* f = result.findField(field);
  if (!f || !f->is<key_t>())
    return std::nullopt;
  return make_proxy(f->as<key_t>());
}

} // namespace bdg::genie
