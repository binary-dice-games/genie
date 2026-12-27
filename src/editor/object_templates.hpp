// MIT License © 2026 Binary Dice Games
/**
 * @file object_templates.hpp
 * @brief Data-driven "Create" templates: named recipes (an object class plus
 *        components with field values) loaded from JSON through bison.
 *
 * The built-in set (light, mesh, text, sound emitter, ...) is compiled in;
 * a project's `editor/object_templates.json` (beside its `genie.project`),
 * when present, replaces it.
 * Format:
 * @code
 * { "templates": [
 *   { "name": "Point Light", "category": "Lighting", "icon": "light",
 *     "object_class": "Object",
 *     "components": [
 *       { "class": "PoseComponent", "fields": { "position": [0, 0] } },
 *       { "class": "LightComponent", "fields": { "light_type": "Point" } } ] } ] }
 * @endcode
 * An entry may instead name a prefab, `{ "name": "Enemy", "prefab": "prefabs/enemy.prefab" }`,
 * which creates a linked instance (spec/24_prefabs).
 * Field values follow each field's registered type: numbers, booleans,
 * strings, arrays of numbers, enum labels (`"Point"`), key names and
 * `"#RRGGBB[AA]"` colors. A field naming an asset is set through its
 * component's setter, as the Inspector does. Unknown classes/fields are
 * skipped with a warning.
 *
 * A component may also list method calls, for state no field value can
 * express (`"params"` and `"undo_params"` are passed as they are):
 * @code
 * { "class": "ScriptComponent",
 *   "calls": [ { "method": "add_slot", "params": { "script": "a.py", "class_name": "" },
 *                "undo": "remove_slot", "undo_params": { "index": 0 } } ] }
 * @endcode
 *
 * Asset templates (asset_drop.hpp) use the same entry format.
 */
#pragma once

#include "src/bison/bison_object.hpp"
#include "src/editor/editor_command.hpp"

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace bdg::genie {

class context;

/// @brief One loaded creation recipe.
struct object_template {
  std::string name;         ///< Menu label and the new object's base name.
  std::string category;     ///< Menu group.
  std::string icon;         ///< `genie_icon()` name; empty = the object icon.
  bison::key_t object_class;///< Object class to instantiate (default "Object").
  bison::dynamic_ptr spec;  ///< The template's JSON node (read-only).
  /// Sandbox path of a `.prefab` to instantiate instead of building from
  /// `"components"` (the template's `"prefab"` key, or a `.prefab` file found
  /// under the resource dir; spec/24_prefabs).
  std::string prefab;
  /// Built-in UI widget to create (a `ui_widget_recipe_names()` entry, or
  /// "Canvas"; spec/44_game_ui/DESIGN.md section 6.14). Set by the "UI"
  /// category of object_create_choices().
  std::string ui_widget;
};

/// @brief The built-in templates JSON document.
const std::string& builtin_object_templates_json();

/// @brief Parse @p json_text into templates.
/// @return The templates; empty (and a logged warning) if it is malformed.
std::vector<object_template> parse_object_templates(const std::string& json_text);

/// @brief Parse @p json_text, one entry of the format above, into a template.
/// @return nullopt (and a logged warning) if it is malformed or has no name.
std::optional<object_template> parse_object_template(const std::string& json_text);

/// @brief Load `<project_dir>/editor/object_templates.json` if it exists and
///        parses to at least one template, else the built-in set.
/// @param project_dir Directory holding `genie.project`; empty (no project)
///        selects the built-in set.
std::vector<object_template> load_object_templates(const std::filesystem::path& project_dir);

/// @brief One entry of a Create menu.
struct create_choice {
  std::string label;
  std::string icon; ///< Sandbox icon path.
  object_template tmpl;
};

/// @brief Every Create menu entry, grouped by category (first-appearance
///        order): the JSON templates of @p project_dir (load_object_templates()), then one plain entry per registered
///        `Object` subclass (e.g. script-defined object classes), then a
///        "Prefabs" category with every `.prefab` under @p resource_dir.
std::vector<std::pair<std::string, std::vector<create_choice>>> object_create_choices(
    const std::filesystem::path& project_dir, const std::filesystem::path& resource_dir);

/**
 * @brief Create an object from @p tmpl through the editor's undoable commands.
 *
 * A UI widget (`tmpl.ui_widget`) goes under @p parent_object when that is a
 * canvas or inside one, else under the first canvas of a screen-space layer
 * (@p parent_layer first); with no canvas, one is created, in
 * @p parent_layer if it is screen-space, else in a new screen-space "UI"
 * layer.
 *
 * Runs inside one undo group (a nested open group is respected: the commands
 * simply join it).
 * @return Reference to the created object, or nullopt if the layer/parent
 *         could not be resolved.
 */
std::optional<object_ref> instantiate_object_template(context& gs, const object_template& tmpl,
    bison::key_t scene_name, bison::key_t parent_layer, std::optional<object_ref> parent_object);

/**
 * @brief What a Create menu does: add @p tmpl under the selected object, else
 *        at the top of the active layer of @p scene_name, and select it.
 *
 * Never creates in a sketch layer: the first other layer takes its place.
 * @return Reference to the created object, or nullopt if there is no layer
 *         to put it in or creating it failed.
 */
std::optional<object_ref> create_under_selection(context& gs, bison::key_t scene_name, const object_template& tmpl);

} // namespace bdg::genie
