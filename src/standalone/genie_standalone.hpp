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
 * attachment:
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
   * virtual) the base class's `start()`.
   */
  void start();

  /**
   * @brief Drain and deliver any pending `editor_manager` events
   *        (`"on_editor_scene_changed"_key`/`"on_editor_select_object"_key`).
   *
   * `editor_manager::select()`/`execute()` (etc.) only *enqueue* an event
   * (`event_manager::send()`) -- delivery normally happens only when some
   * editor UI component's own `on_event()` runs and calls `dispatch()`
   * afterward (see `src/editor/DESIGN.md` §2's "Known limitation"). A
   * mutation triggered from outside any editor widget's own event -- e.g.
   * `Viewport` click-to-select (`genie_ui_renderer.cpp`'s
   * `try_select_object_at()`) -- has no such widget event of its own, so
   * without this, its selection change would sit undelivered until the user
   * happened to click something in the Hierarchy window.
   *
   * Safe to call from outside any render/dispatch context (e.g. the host
   * app's own idle loop, once per iteration): briefly acquires the session's
   * write lock to read `event_manager`, then calls `dispatch()` after
   * releasing it -- the same "lock only long enough to grab the pointer,
   * dispatch outside the lock" pattern `hierarchy_window::on_event()` uses,
   * so a subscriber (e.g. `hierarchy_window::refresh_from_scene()`)
   * re-acquiring the write lock for its own update never deadlocks.
   * A no-op before the session exists or if no event is pending.
   */
  void pump_editor_events();

  /**
   * @brief Mark the session dirty so the render loop draws a few more
   *        frames, even though nothing about the UI tree itself changed.
   *
   * Ordinary RMI dispatch (`instantiate`/`object.set`/`object.call`) marks
   * the session dirty as a side effect of `on_after_dispatch()` -- but
   * `genie_client_c.cpp`'s automation functions deliberately bypass that
   * dispatch path entirely (see their own "Automation" section comment for
   * why: it would otherwise deadlock, since automation's `get_tree`/
   * `screenshot` handlers block waiting for a render-thread-serviced future
   * while `on_after_dispatch()`'s wlock is held for the *entire* call). A
   * `query_tree()`/`capture_screenshot()` request queued that way needs some
   * other way to guarantee the (otherwise possibly idle) render loop
   * actually renders a frame to service it -- this is that other way. Safe
   * to call from any thread; a no-op before the session exists.
   */
  void request_render();

 protected:
  /**
   * @brief Returns session-aware objects for genie's own session-scoped
   *        singleton services (`asset_manager`, `scene_manager`,
   *        `event_manager`). Falls back to `wish::standalone::on_create_object()`
   *        for every other class.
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
