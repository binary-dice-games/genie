// MIT License © 2026 Binary Dice Games
/**
 * @file genie_standalone.hpp
 * @brief genie::standalone — in-process game server+client session, no
 *        transport, built on wish::standalone.
 */
#pragma once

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
};

} // namespace bdg::genie
