// MIT License © 2026 Binary Dice Games
/**
 * @file genie_server.hpp
 * @brief genie::server — genie's game server, built on wish::server.
 */
#pragma once

#include <server/server.hpp>

namespace bdg::genie {

/**
 * @brief Base class for genie game servers.
 *
 * Inherits all wish RMI-server behaviour (`wish::server`, itself built on
 * `bison::rmi::server`) unchanged: automatic wish UI class registration,
 * per-client session lifecycle, and the renderer-driven frame loop.
 *
 * New 2D game engine server-side classes (e.g. scene graph nodes, sprite
 * batches, physics/collision components) are registered and exposed here as
 * the engine grows -- mirroring how `wish::server` hosts UI element classes.
 *
 * ## Usage
 *
 * ```cpp
 * class my_game_server : public genie::server {
 *  public:
 *   using genie::server::server;
 *
 *  protected:
 *   void on_session_created(wish::context& s) override { ... }
 *   void on_session_destroyed(wish::context& s) override { ... }
 * };
 * ```
 */
class server : public wish::server {
 public:
  using wish::server::server;
};

} // namespace bdg::genie
