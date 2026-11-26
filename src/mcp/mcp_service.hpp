// MIT License © 2026 Binary Dice Games
/**
 * @file mcp_service.hpp
 * @brief The Model Context Protocol server: JSON-RPC dispatch over the tool
 *        registry, plus an optional localhost HTTP transport
 *        (spec/22_mcp_server/DESIGN.md section 3).
 */
#pragma once

#include "src/mcp/mcp_json.hpp"
#include "src/mcp/tool_registry.hpp"

#include <context/context.hpp>

#include <functional>
#include <memory>
#include <mutex>
#include <string>

namespace bdg::genie::mcp {

/// @brief Settings from `--mcp_*` flags / the `mcp.*` config keys.
struct mcp_config {
  /// Address the HTTP transport binds to (localhost only by default).
  std::string bind = "127.0.0.1";
  /// TCP port; 0 asks the OS for a free one (see `mcp_service::port()`).
  int port = 0;
  /// If non-empty, requests must carry `Authorization: Bearer <token>`.
  std::string token;
  /// Permit edits while the simulation is running.
  bool allow_play_edits = false;
};

/// @brief Returns the session the tools operate on (null if none yet).
using session_provider = std::function<wish::sync_context_ptr()>;

/**
 * @brief MCP server.
 *
 * `handle()` is the whole protocol as a pure request-to-response function so
 * tests need no socket; `start()` puts it behind `POST /mcp` on civetweb.
 *
 * Tool calls take the target session's write lock for their whole duration
 * (the render loop and widget events use the same lock, so no UI edit can
 * interleave) and are serialized against each other.
 */
class mcp_service {
 public:
  mcp_service(session_provider provider, mcp_config cfg);
  ~mcp_service();

  mcp_service(const mcp_service&) = delete;
  mcp_service& operator=(const mcp_service&) = delete;

  /**
   * @brief Process one JSON-RPC message (or batch).
   * @return The response body, or an empty string when none is due (a
   *         notification).
   */
  std::string handle(const std::string& request);

  /// @brief Start the HTTP transport.
  /// @throws std::runtime_error if it cannot bind, or was built without HTTP.
  void start();

  /// @brief Stop the HTTP transport; safe to call repeatedly.
  void stop();

  /// @brief The bound HTTP port (0 if not started).
  int port() const;

  tool_registry& tools() {
    return tools_;
  }
  const mcp_config& config() const {
    return cfg_;
  }

 private:
  json handle_message(const json& msg, bool& respond);
  json call_tool(const json& params);
  json read_resource(const json& params);

  session_provider provider_;
  mcp_config cfg_;
  tool_registry tools_;
  std::mutex call_mutex_;
  struct http;
  std::unique_ptr<http> http_;
};

/// @brief Text sent to clients in `initialize.instructions` and served as
///        the `genie://guide` resource.
const std::string& agent_guide();

} // namespace bdg::genie::mcp
