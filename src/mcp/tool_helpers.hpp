// MIT License © 2026 Binary Dice Games
/**
 * @file tool_helpers.hpp
 * @brief Addressing and summary helpers shared by the MCP tool handlers
 *        (spec/22_mcp_server/DESIGN.md section 5.1).
 */
#pragma once

#include "src/mcp/mcp_json.hpp"
#include "src/mcp/tool_registry.hpp"

#include "src/editor/editor_manager.hpp"
#include "src/editor/scene_path.hpp"
#include "src/scene/scene.hpp"

#include <functional>
#include <optional>
#include <string>

namespace bdg::genie {

class component;
class object;

namespace mcp {

/// @brief A loaded scene together with its `scene_manager` key.
struct scene_handle {
  bison::key_t key;
  scene_ptr sc;
};

/// @brief Names of every loaded scene.
std::vector<std::string> scene_names(tool_context& tc);

/// @brief Find a scene by name; null `sc` if not loaded.
scene_handle find_scene(tool_context& tc, const std::string& name);

/**
 * @brief The scene a call targets: `args["scene"]` if given, else the
 *        editor's active scene, else the one that runs, else the first
 *        loaded scene.
 * @throws tool_error `not_found` if none can be resolved.
 */
scene_handle resolve_scene(tool_context& tc, const json& args);

/**
 * @brief Refuses with `protected` when @p lyr is a sketch layer: sketches are
 *        written by the user only (spec/32_sketch_layer DESIGN 9). Call from
 *        every mutating tool that takes a layer (or an object in one).
 */
void require_not_sketch(const layer& lyr);

/**
 * @brief Refuses with `protected` when @p obj or one of its ancestors carries a
 *        `ReadOnly` `AgentInfoComponent` (spec/31_agent_metadata DESIGN 6.4).
 *        The hint names the locking object.
 */
void require_agent_editable(object& obj);

/**
 * @brief Runs the agent-access check for every object address in the arguments
 *        of an editing tool (`object`, `objects`, `parent`, `new_parent`, `root`).
 *        Unresolvable addresses are left for the tool itself to report.
 */
void check_agent_access(tool_context& tc, const json& args);

/// @brief `{description (<= 100 chars unless @p full), tags, role, ...}` of an
///        object's agent info, or null when it has none (spec 31).
json object_info_summary(object& obj, bool full = false);

/// @brief Applies `{description, tags, role, notes}` to a freshly made object
///        (create_object's `info` shorthand), inside the caller's command group.
void apply_object_info(tool_context& tc, const object_ref& ref, const json& info);

/// @brief Applies `{description, tags, notes}` to a scene (create_scene's
///        `info` shorthand), inside the caller's command group.
void apply_scene_info(tool_context& tc, const std::string& scene, const json& info);

/// @brief The same for a layer (create_layer's `info` shorthand).
void apply_layer_info(tool_context& tc, const std::string& scene, const std::string& layer, const json& info);

/// @brief `{description, tags, notes}` authored on a scene or layer, or null
///        when it has none.
json text_info_summary(const bison::dynamic& scene_or_layer);

/// @brief `{description (<= 160 chars), tags}` of the asset at resource path
///        @p rel, or null when it has no `.info` (spec 31).
json asset_info_summary(tool_context& tc, const std::string& rel);
/// @brief The folder's `_folder.info` summary, or null.
json folder_info_summary(tool_context& tc, const std::string& folder);
/// @brief Tag match with `prefix:*` wildcard support.
bool metadata_tag_matches(const std::string& tag, const std::string& pattern);

/// @brief Collection key of the layer named @p name; nullopt if none.
std::optional<bison::key_t> find_layer_key(scene& sc, const std::string& name);

/**
 * @brief Parse an object address: an integer id in @p scene, or
 *        `{"scene": name, "id": n}`.
 * @throws tool_error `invalid_argument` on a malformed address and
 *         `not_found` if it resolves to nothing.
 */
object_ref parse_object_ref(tool_context& tc, const json& value, const scene_handle& scene);

/// @brief Resolve @p ref or throw `not_found`.
object& require_object(tool_context& tc, const object_ref& ref);

/// @brief `"Layer/Parent/Child"` path of @p ref ("?" if unresolved).
std::string object_path(tool_context& tc, const object_ref& ref);

/// @brief The name the layer @p key of @p scene shows, which a renamed layer's
///        key does not follow.
std::string layer_name(tool_context& tc, bison::key_t scene, bison::key_t key);

/// @brief `{id, name, class, path}`.
json object_brief(tool_context& tc, const object_ref& ref, object& obj);

/// @brief `{position, path, scene, time (UTC ISO 8601), opened}` of a
///        history save point (spec/29_undo_history section 7).
json save_point_json(const save_point& p);

/// @brief Class key of any bison instance.
bison::key_t class_of(const bison::dynamic& d);

/// @brief Visit an object's components as `(class key, component&)`.
void for_each_component_of(object& obj, const std::function<void(bison::key_t, component&)>& fn);

/// @brief Visit an object's direct children.
void for_each_child_of(object& obj, const std::function<void(bison::key_t, object&)>& fn);

/// @brief Visit a layer's top-level objects.
void for_each_layer_object(layer& lyr, const std::function<void(bison::key_t, object&)>& fn);

/// @brief Whether @p candidate is @p root or one of its descendants.
bool is_in_subtree(object& root, bison::key_t candidate_id);

/// @brief Resolve a class argument (registered name or display name);
///        throws `not_found` with a hint listing similar classes.
bison::key_t require_class(const std::string& name, std::optional<bison::key_t> must_descend_from = std::nullopt);

/// @brief `args[name]` as string or throw `invalid_argument`.
std::string require_string(const json& args, const char* name);

} // namespace mcp
} // namespace bdg::genie
