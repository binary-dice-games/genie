// MIT License © 2026 Binary Dice Games
/**
 * @file tool_registry.hpp
 * @brief MCP tool definitions and the registry that runs them
 *        (spec/22_mcp_server/DESIGN.md sections 3 and 5).
 */
#pragma once

#include "src/mcp/mcp_json.hpp"

#include <functional>
#include <map>
#include <string>
#include <vector>

namespace bdg::genie {

class context;
class editor_manager;
class object;

namespace mcp {

/// @brief Per-call state handed to a tool handler. The caller holds the
///        session write lock for as long as it lives.
struct tool_context {
  genie::context& ctx;
  genie::editor_manager& em;
  /// Permit mutating tools while the simulation runs (`mcp.allow_play_edits`).
  bool allow_play_edits = false;
  /// Set by a tool that must wait for the render loop: run once the session
  /// lock is released, its result replaces the handler's. It must not touch
  /// `ctx` or `em`. Such tools set `tool_def::waits` (not allowed in `batch`).
  std::function<json()> after_unlock;
};

using tool_fn = std::function<json(tool_context&, const json&)>;

/// @brief How a tool interacts with the undo stack.
enum class tool_kind {
  /// Reads state only.
  query,
  /// Changes the scene or assets: runs inside one command group (one undo
  /// step), refused while playing, honours `expected_revision`.
  edit,
  /// Changes transient editor state (selection, active scene, play state) or
  /// drives the undo stack itself; no group, not recorded in history.
  editor
};

struct tool_def {
  std::string name;
  std::string description;
  /// JSON Schema (`type: object`) for the arguments.
  json input_schema;
  tool_kind kind = tool_kind::query;
  bool destructive = false;
  /// Finishes through `tool_context::after_unlock`.
  bool waits = false;
  /// Label shown in Edit > Undo ("AI: <label>") unless the call passes `label`.
  std::string default_label;
  tool_fn fn;
};

/**
 * @brief Name -> tool map plus the policy wrapper every call goes through.
 */
class tool_registry {
 public:
  void add(tool_def def);

  const tool_def* find(const std::string& name) const;

  /// @brief The `tools/list` result entries (name, description, inputSchema,
  ///        annotations).
  json list() const;

  /**
   * @brief Run tool @p name with @p args against @p tc.
   *
   * For an `edit` tool this opens an `editor_manager` command group (unless
   * one is open, as inside `batch`), checks play state and
   * `expected_revision`, and on any exception aborts the group so nothing is
   * left half-applied. Adds `revision` and `undo_label` to an object result.
   * @throws tool_error for every expected failure.
   */
  json invoke(tool_context& tc, const std::string& name, const json& args, bool nested = false) const;

 private:
  std::map<std::string, tool_def> tools_;
};

/// @brief Register the read-only tools (`src/mcp/tools_read.cpp`).
void register_read_tools(tool_registry& reg);

/// @brief Register the editing and editor-state tools
///        (`src/mcp/tools_write.cpp`, `src/mcp/tools_batch.cpp`).
void register_write_tools(tool_registry& reg);

/// @brief Register the prefab tools (spec/24_prefabs): instantiate_prefab,
///        create_prefab, apply/revert_prefab_overrides, unpack_prefab.
///        Called by register_write_tools().
void register_prefab_tools(tool_registry& reg);

/// @brief Register `read_script`, `write_script`, `attach_script` and
///        `get_script_status` (`src/mcp/tools_scripts.cpp`). Called by
///        register_write_tools().
void register_script_tools(tool_registry& reg);

/// @brief Register `set_project_info` (`src/mcp/tools_project.cpp`). Called
///        by register_write_tools().
void register_project_tools(tool_registry& reg);

/// @brief Registers `get_world`, `create_world` and `edit_world`
///        (`src/mcp/tools_world.cpp`, docs/worlds.md). Called by
///        register_read_tools().
void register_world_tools(tool_registry& reg);

/// @brief Registers `paint_tiles` (spec/30_tilemaps) and the block tools
///        (spec/71_block_shapes).
void register_tilemap_tools(tool_registry& reg);

/// @brief Registers the agent-metadata tools (spec/31): `get_project_context`,
///        `get_info`, `set_info`, `search_metadata`, `list_tags`. Called by
///        register_read_tools().
void register_metadata_tools(tool_registry& reg);

/// @brief Registers the read-only sketch tools and `get_selection`
///        (spec/32_sketch_layer DESIGN 8). Called by register_read_tools().
void register_sketch_tools(tool_registry& reg);

/// @brief Registers the post-processing effect tools (`list_post_effects`,
///        `describe_post_effect`; spec/34_post_processing DESIGN 5.6).
///        Called by register_read_tools().
void register_postfx_tools(tool_registry& reg);

/// @brief Register `list_packages` and `build_packages`
///        (`src/mcp/tools_packages.cpp`, spec/36_asset_packages section
///        6.7). Called by register_read_tools().
void register_package_tools(tool_registry& reg);

/// @brief Register `get_performance_stats` (`src/mcp/tools_perf.cpp`,
///        spec/38_performance_panel). Called by register_read_tools().
void register_perf_tools(tool_registry& reg);

/// @brief Register `send_input`, `send_action` and `list_input_actions`
///        (`src/mcp/tools_input.cpp`). Called by register_read_tools().
void register_input_tools(tool_registry& reg);

/// @brief Register `get_screenshot` (`src/mcp/tools_screenshot.cpp`). Called
///        by register_read_tools().
void register_screenshot_tools(tool_registry& reg);

/// @brief Register `list_strings`, `get_string`, `set_string` and
///        `preview_language` (`src/mcp/tools_strings.cpp`, spec/44_game_ui
///        section 10). Called by register_read_tools().
void register_string_tools(tool_registry& reg);

/// @brief The `"prefab"` entry of get_object: the object's prefab link, or
///        null if it is not part of an instance.
json prefab_info(object& obj);

} // namespace mcp
} // namespace bdg::genie
