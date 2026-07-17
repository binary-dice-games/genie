// MIT License © 2026 Binary Dice Games
/**
 * @file genie_standalone.hpp
 * @brief genie::standalone — in-process game server+client session, no
 *        transport, built on wish::standalone.
 */
#pragma once

#include "src/server/genie_context.hpp"

#include <standalone/standalone.hpp>

namespace bdg::genie {

/**
 * @brief Hosts a single genie game session entirely in-process, on top of
 *        `wish::standalone` -- no transport, no envelope serialization.
 *
 * Mirrors `wish::standalone`'s role: it plays both the "server" (owns the
 * renderer and session state) and "client" (exposes `instantiate`/wish-level
 * convenience methods) roles in one object. Used by the `genie` app, which
 * is genie's equivalent of `wish standalone` -- for now the only supported
 * mode, since the client and server run in the same process with no
 * transport between them.
 *
 * ## Usage
 *
 * ```cpp
 * bdg::genie::standalone sa{std::make_unique<bdg::wish::sdl3_renderer>("My Game")};
 * sa.start();
 * // ... render loop runs on its own thread until the window closes ...
 * sa.stop();
 * ```
 *
 * `on_session_created(wish::context&)` is the same virtual hook
 * `wish::standalone` itself exposes -- genie::standalone overrides it to
 * attach its three services, so a further subclass overriding it again must
 * call `genie::standalone::on_session_created(s)` first to keep that
 * attachment (mirrors `genie::server`'s identical usage pattern):
 *
 * ```cpp
 * class my_game_session : public genie::standalone {
 *  public:
 *   using genie::standalone::standalone;
 *
 *  protected:
 *   void on_session_created(wish::context& s) override {
 *     genie::standalone::on_session_created(s); // attaches asset/scene/event managers
 *     auto& gs = static_cast<genie::context&>(s);
 *     ...
 *   }
 * };
 * ```
 */
class standalone : public wish::standalone {
 public:
  using wish::standalone::standalone;

  /**
   * @brief Register every genie class (`register_engine_classes()`), then
   *        delegate to `wish::standalone::start()` (which registers wish's
   *        own UI classes and starts the render thread).
   *
   * Hides (rather than overrides -- `wish::standalone::start()` isn't
   * virtual) the base class's `start()`, mirroring `genie::server::start()`'s
   * identical non-virtual-hiding pattern.
   */
  void start();

 protected:
  /**
   * @brief Returns session-aware objects for genie's own session-scoped
   *        singleton services (`asset_manager`, `scene_manager`,
   *        `event_manager`), mirroring `genie::server::on_create_object()`.
   *        Falls back to `wish::standalone::on_create_object()` for every
   *        other class.
   */
  bison::dynamic_ptr on_create_object(bison::rmi::context& ctx, bison::key_t ns, bison::key_t klass) override;

  // Attaches genie's session-scoped singleton services to a freshly created
  // genie::context (DESIGN.md §2). Protected (not private, unlike the
  // wish-level hook it overrides) so a further subclass overriding this same
  // hook can still call genie::standalone::on_session_created(s) to keep the
  // attachment -- see the class doc's "Usage" example.
  void on_session_created(wish::context& s) override;

 private:
  // Factory hook: construct genie::context instead of wish::context.
  std::unique_ptr<bison::rmi::context> on_create_context(bison::key_t session_id) override;
};

} // namespace bdg::genie
