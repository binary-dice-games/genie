// MIT License © 2026 Binary Dice Games
/**
 * @file agent_info_component.hpp
 * @brief genie::agent_info_component -- meaning for an AI agent attached to an
 *        object, registered "AgentInfoComponent" in the "genie" bison namespace
 *        (spec/31_agent_metadata/DESIGN.md section 5.1).
 *
 * Pure data: `"description"`, `"tags"` (comma separated), `"role"`, `"notes"`,
 * `"agent_access"` (`Editable`/`ReadOnly`: ReadOnly freezes the object and its
 * subtree against MCP tools) and `"authored_by"` (`human`/`ai`).
 */
#pragma once

#include "src/scene/component.hpp"

#include <string>
#include <vector>

namespace bdg::genie {

class agent_info_component : public component {
 public:
  explicit agent_info_component(bison::dynamic&& base) : component(std::move(base)) {}

  bison::dynamic_ptr clone_ptr() const override {
    bison::dynamic_ptr result{std::make_shared<agent_info_component>(bison::dynamic{})};
    clone_into(*result);
    return result;
  }

  /// @brief True when `"agent_access"` is `ReadOnly`.
  bool read_only() const;
  /// @brief `"tags"` split and normalized.
  std::vector<std::string> tags() const;
};

/// @brief Registers `"AgentInfoComponent"` (parent `"Component"`).
void register_agent_info_component();

/// @brief Adds the `"description"`, `"tags"` and `"notes"` fields (DESIGN 5.2)
///        to a class prototype (used by `register_layer()` and `register_scene()`).
void add_agent_text_fields(bison::dynamic& proto);

} // namespace bdg::genie
