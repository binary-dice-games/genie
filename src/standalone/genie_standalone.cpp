// MIT License © 2026 Binary Dice Games
/// @file genie_standalone.cpp
/// @brief Implementation of genie::standalone.
#include "src/standalone/genie_standalone.hpp"

#include "src/server/genie_registry.hpp"

#include <memory>

namespace bdg::genie {

using namespace bdg::bison;

void standalone::start() {
  register_engine_classes();
  wish::standalone::start();
}

std::unique_ptr<bison::rmi::context> standalone::on_create_context(bison::key_t session_id) {
  return std::make_unique<genie::context>(session_id);
}

void standalone::request_render() {
  auto sync_ctx = session_context_ptr();
  if (!sync_ctx)
    return;
  wish::context_wlock{*sync_ctx}->dirty.store(wish::kDirtySettleFrames, std::memory_order_release);
}

void standalone::pump_editor_events() {
  auto sync_ctx = session_context_ptr();
  if (!sync_ctx)
    return;
  event_manager_ptr em;
  {
    auto sess = wish::context_wlock{*sync_ctx};
    em = static_cast<context&>(*sess).event_manager;
  }
  if (em)
    em->dispatch({"on_editor_scene_changed"_key, "on_editor_select_object"_key});
}

void standalone::on_session_created(wish::context& s) {
  auto& gs = static_cast<context&>(s);
  gs.asset_manager = asset_manager::instantiate(gs.resource_dir, session_context_ptr());
  gs.scene_manager = scene_manager::instantiate(gs.resource_dir);
  gs.event_manager = event_manager::instantiate();
  gs.editor_manager = editor_manager::instantiate(gs.scene_manager, gs.event_manager);
  gs.audio_manager = audio_manager::instantiate(gs.asset_manager, gs.resource_dir);
  gs.physics_manager = physics_manager::instantiate(gs.event_manager);
  gs.nav_manager = nav_manager::instantiate(gs.event_manager);
  gs.input_manager = input_manager::instantiate(gs.event_manager, gs.resource_dir);
  gs.animation_manager = animation_manager::instantiate(gs.event_manager, gs.asset_manager);
  gs.particle_manager = particle_manager::instantiate(gs.event_manager, gs.asset_manager, gs.physics_manager);
#ifdef GENIE_VIDEO_ENABLED
  gs.video_manager = video_manager::instantiate(gs.asset_manager, gs.audio_manager, gs.resource_dir);
#endif
  gs.coroutine_manager = coroutine_manager::instantiate();
}

bison::dynamic_ptr standalone::on_create_object(bison::rmi::context& ctx, bison::key_t ns, bison::key_t klass) {
  if (wish::detail::current_context) {
    auto& s = static_cast<context&>(*wish::detail::current_context);
    if (klass == "__GenieAssetManager"_key && s.asset_manager)
      return std::static_pointer_cast<dynamic>(s.asset_manager);
    if (klass == "__GenieSceneManager"_key && s.scene_manager)
      return std::static_pointer_cast<dynamic>(s.scene_manager);
    if (klass == "__GenieEventManager"_key && s.event_manager)
      return std::static_pointer_cast<dynamic>(s.event_manager);
    if (klass == "__GenieEditorManager"_key && s.editor_manager)
      return std::static_pointer_cast<dynamic>(s.editor_manager);
    if (klass == "__GenieAudioManager"_key && s.audio_manager)
      return std::static_pointer_cast<dynamic>(s.audio_manager);
    if (klass == "__GeniePhysicsManager"_key && s.physics_manager)
      return std::static_pointer_cast<dynamic>(s.physics_manager);
    if (klass == "__GenieNavManager"_key && s.nav_manager)
      return std::static_pointer_cast<dynamic>(s.nav_manager);
    if (klass == "__GenieInputManager"_key && s.input_manager)
      return std::static_pointer_cast<dynamic>(s.input_manager);
    if (klass == "__GenieAnimationManager"_key && s.animation_manager)
      return std::static_pointer_cast<dynamic>(s.animation_manager);
    if (klass == "__GenieParticleManager"_key && s.particle_manager)
      return std::static_pointer_cast<dynamic>(s.particle_manager);
#ifdef GENIE_VIDEO_ENABLED
    if (klass == "__GenieVideoManager"_key && s.video_manager)
      return std::static_pointer_cast<dynamic>(s.video_manager);
#endif
    if (klass == "__GenieCoroutineManager"_key && s.coroutine_manager)
      return std::static_pointer_cast<dynamic>(s.coroutine_manager);
  }
  return wish::standalone::on_create_object(ctx, ns, klass);
}

} // namespace bdg::genie
