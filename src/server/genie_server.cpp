// MIT License © 2026 Binary Dice Games
/// @file genie_server.cpp
/// @brief Implementation of genie::server.
#include "src/server/genie_server.hpp"

#include "src/server/genie_registry.hpp"

#include <memory>
#include <utility>

namespace bdg::genie {

using namespace bdg::bison;

void server::start(bison::rmi::auth_module_ptr auth_module) {
  register_engine_classes();
  wish::server::start(std::move(auth_module));
}

std::unique_ptr<bison::rmi::context> server::on_create_context(bison::key_t session_id) {
  return std::make_unique<genie::context>(session_id);
}

void server::on_session_created(wish::context& s) {
  auto& gs = static_cast<context&>(s);

  // The base class (bison::rmi::server::client_worker) has already inserted
  // this session into session_contexts() before firing on_session_created --
  // look up its own sync_context_ptr the same way wish::server::on_create_object
  // does, so asset_manager can lock session state from its background
  // decode threads.
  wish::sync_context_ptr sync_ctx;
  {
    auto lp = session_contexts().rlock();
    auto it = lp->find(gs.session_id.id);
    if (it != lp->end())
      sync_ctx = it->second;
  }

  gs.asset_manager = asset_manager::instantiate(gs.resource_dir, sync_ctx);
  gs.scene_manager = scene_manager::instantiate(gs.resource_dir);
  gs.event_manager = event_manager::instantiate();
  gs.editor_manager = editor_manager::instantiate(gs.scene_manager, gs.event_manager);
  gs.audio_manager = audio_manager::instantiate(gs.asset_manager, gs.resource_dir);
  gs.physics_manager = physics_manager::instantiate(gs.event_manager);
  gs.nav_manager = nav_manager::instantiate(gs.event_manager);
  gs.input_manager = input_manager::instantiate(gs.event_manager, gs.resource_dir);
  gs.animation_manager = animation_manager::instantiate(gs.event_manager, gs.asset_manager);
#ifdef GENIE_VIDEO_ENABLED
  gs.video_manager = video_manager::instantiate(gs.asset_manager, gs.audio_manager, gs.resource_dir);
#endif
  gs.coroutine_manager = coroutine_manager::instantiate();
}

bison::dynamic_ptr server::on_create_object(bison::rmi::context& ctx, bison::key_t ns, bison::key_t klass) {
  auto& s = static_cast<context&>(ctx);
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
#ifdef GENIE_VIDEO_ENABLED
  if (klass == "__GenieVideoManager"_key && s.video_manager)
    return std::static_pointer_cast<dynamic>(s.video_manager);
#endif
  if (klass == "__GenieCoroutineManager"_key && s.coroutine_manager)
    return std::static_pointer_cast<dynamic>(s.coroutine_manager);
  return wish::server::on_create_object(ctx, ns, klass);
}

} // namespace bdg::genie
