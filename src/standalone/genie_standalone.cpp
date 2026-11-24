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
  static_cast<context&>(s).attach_managers(session_context_ptr());
}

bison::dynamic_ptr standalone::on_create_object(bison::rmi::context& ctx, bison::key_t ns, bison::key_t klass) {
  if (wish::detail::current_context) {
    if (auto mgr = static_cast<context&>(*wish::detail::current_context)
                       .find_manager(klass))
      return mgr;
  }
  return wish::standalone::on_create_object(ctx, ns, klass);
}

} // namespace bdg::genie
