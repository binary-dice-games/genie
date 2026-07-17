// MIT License © 2026 Binary Dice Games
/**
 * @file genie_server.hpp
 * @brief genie::server — genie's game server, built on wish::server.
 */
#pragma once

#include "src/server/genie_context.hpp"

#include <server/server.hpp>

namespace bdg::genie {

/**
 * @brief Base class for genie game servers.
 *
 * Inherits all wish RMI-server behaviour (`wish::server`, itself built on
 * `bison::rmi::server`) unchanged: automatic wish UI class registration,
 * per-client session lifecycle, and the renderer-driven frame loop. Adds a
 * `genie::context` per session (DESIGN.md §2), carrying `asset_manager`/
 * `scene_manager`/`event_manager` alongside everything `wish::context`
 * already provides.
 *
 * New 2D game engine server-side classes (e.g. scene graph nodes, sprite
 * batches, physics/collision components) are registered and exposed here as
 * the engine grows -- mirroring how `wish::server` hosts UI element classes.
 *
 * ## Usage
 *
 * `on_session_created(wish::context&)` is the same virtual hook
 * `wish::server` itself exposes -- genie::server overrides it to attach its
 * three services, so a further subclass overriding it again must call
 * `genie::server::on_session_created(s)` first to keep that attachment:
 *
 * ```cpp
 * class my_game_server : public genie::server {
 *  public:
 *   using genie::server::server;
 *
 *  protected:
 *   void on_session_created(wish::context& s) override {
 *     genie::server::on_session_created(s); // attaches asset/scene/event managers
 *     auto& gs = static_cast<genie::context&>(s);
 *     ...
 *   }
 *   void on_session_destroyed(wish::context& s) override { ... }
 * };
 * ```
 */
class server : public wish::server {
 public:
  using wish::server::server;

  /**
   * @brief Register every genie class (`register_engine_classes()`), then
   *        delegate to `wish::server::start()` (which registers wish's own
   *        UI classes and starts the accept/render loops).
   *
   * Hides (rather than overrides -- `wish::server::start()` isn't virtual)
   * the base class's `start()`, mirroring the same non-virtual-hiding
   * pattern `wish::standalone::start()` uses for its own class registration.
   */
  void start(bison::rmi::auth_module_ptr auth_module = nullptr);

 protected:
  /**
   * @brief Returns session-aware objects for genie's own session-scoped
   *        singleton services (`asset_manager`, `scene_manager`,
   *        `event_manager`), extending `find_singleton_service`-style
   *        dispatch (DESIGN.md §2). Falls back to
   *        `wish::server::on_create_object()` for every other class.
   */
  bison::dynamic_ptr on_create_object(bison::rmi::context& ctx, bison::key_t ns, bison::key_t klass) override;

  // Attaches genie's session-scoped singleton services to a freshly created
  // genie::context (DESIGN.md §2). Protected (not private, unlike the
  // wish-level hook it overrides) so a further subclass overriding this same
  // hook can still call genie::server::on_session_created(s) to keep the
  // attachment -- see the class doc's "Usage" example.
  void on_session_created(wish::context& s) override;

 private:
  // Factory hook: construct genie::context instead of wish::context.
  std::unique_ptr<bison::rmi::context> on_create_context(bison::key_t session_id) override;
};

} // namespace bdg::genie
