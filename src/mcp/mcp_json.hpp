// MIT License © 2026 Binary Dice Games
/**
 * @file mcp_json.hpp
 * @brief JSON type used by the MCP server and the error type tool handlers
 *        throw (spec/22_mcp_server/DESIGN.md section 5.1).
 */
#pragma once

#include <nlohmann/json.hpp>

#include <stdexcept>
#include <string>
#include <utility>

namespace bdg::genie::mcp {

using json = nlohmann::json;

/**
 * @brief A tool failure reported to the agent as `isError: true` with
 *        `{code, message, hint}`.
 *
 * Codes: `not_found`, `invalid_argument`, `unknown_field`, `out_of_range`,
 * `wrong_state`, `stale_state`, `not_supported`, `internal`.
 */
class tool_error : public std::runtime_error {
 public:
  tool_error(std::string code, const std::string& message, std::string hint = {})
      : std::runtime_error(message), code_(std::move(code)), hint_(std::move(hint)) {}

  const std::string& code() const {
    return code_;
  }
  const std::string& hint() const {
    return hint_;
  }

  json to_json() const {
    json j = {{"code", code_}, {"message", what()}};
    if (!hint_.empty())
      j["hint"] = hint_;
    return j;
  }

 private:
  std::string code_;
  std::string hint_;
};

} // namespace bdg::genie::mcp
