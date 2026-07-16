// MIT License © 2026 Binary Dice Games
/**
 * @file genie_client.hpp
 * @brief genie::client — genie's application-facing client, built on
 *        wish::client.
 */
#pragma once

#include <client/client.hpp>

namespace bdg::genie {

/**
 * @brief Base class for genie game clients.
 *
 * Inherits all wish RMI-client behaviour (`wish::client`, itself built on
 * `bison::rmi::client`) unchanged. Game-specific client-side helpers (input
 * handling, scene/asset convenience methods, ...) are added here as the 2D
 * game engine grows.
 *
 * ## Usage
 *
 * ```cpp
 * class my_game_client : public genie::client {
 *  protected:
 *   void on_session() override { ... }
 * };
 * ```
 */
class client : public wish::client {
 public:
  using wish::client::client;
};

} // namespace bdg::genie
