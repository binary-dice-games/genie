// MIT License © 2026 Binary Dice Games
/**
 * @file tileset_meta.hpp
 * @brief Edits of a generated tileset's own `.meta` (spec/51_tileset_editor):
 *        the tile and group properties and tile weights painted by the
 *        Inspector's `TilesetEditor`.
 *
 * A `tileset` toolchain `.meta` stays the one source of the tileset
 * (spec/30_tilemaps/DESIGN.md section 5.6): painting writes the same keys a
 * hand edit would -- `"tiles": {<image>: {weight, properties}}` for a tile,
 * `"properties"` on the matching `"terrains"` / `"stamps"` entry for a group
 * -- so a rebake replays them. Nothing here touches the baked `.tileset`.
 */
#pragma once

#include "src/baked/tileset_definition.hpp"
#include "src/editor/editor_command.hpp"

#include <nlohmann/json.hpp>

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace bdg::genie {

class context;

namespace tileset_meta {

using ojson = nlohmann::ordered_json;

/// @brief How a tileset's source can be edited.
enum class source_kind {
  Generated,   ///< `.meta` with the `tileset` toolchain: edits go into its overrides.
  Definition,  ///< `.meta` with `tileset_definition`: edits go into the JSON, rebaked at once.
  Unsourced,   ///< Only a baked file: the first edit creates a definition source.
  None,        ///< Not editable (no source tree, or an unknown toolchain).
};

/// @brief A tileset's source files.
struct source_info {
  source_kind kind = source_kind::None;
  std::filesystem::path meta_file;  ///< Empty if none.
  std::filesystem::path json_file;  ///< `Definition` only.
};

/// @brief One property (or weight) change, applied straight to a definition.
struct property_edit {
  bool on_group = false;
  int32_t id = 0;                              ///< Tile or group id.
  std::string name;                            ///< `"weight"` on a tile sets its weight.
  std::optional<tile_property_value> value;    ///< Absent clears it.
};

/// @brief Applies @p edit to @p def.
/// @return false if the target or value is invalid, or nothing changes.
bool apply_edit(tileset_definition& def, const property_edit& edit);

/// @brief Whether @p meta is a generator `.meta` whose properties can be painted
///        (`"toolchain": "tileset"`).
bool is_editable(const ojson& meta);

/// @brief @p value as `.meta` JSON (floats rounded to 1/10000).
ojson to_json(const tile_property_value& value);

/// @brief Sets (or, with no @p value, clears) property @p name on @p tile's
///        own override: `"tiles"."<image>"."properties"`. The tile's other
///        own properties (@p tile as the editor sees it, including
///        `row_properties` of a stamp) are kept, since an override replaces
///        them all.
/// @return false if there was nothing to change.
bool set_tile_property(ojson& meta, const tile_def& tile, const std::string& name,
    const std::optional<tile_property_value>& value);

/// @brief Sets the `"weight"` override of @p tile's image (1 = the default;
///        "clearing" writes 1, so a rebake and the editor's preview agree).
/// @return false if @p tile already has that weight.
bool set_tile_weight(ojson& meta, const tile_def& tile, float weight);

/// @brief Sets (or clears) property @p name on the `"terrains"`, `"stamps"` or `"buildings"`
///        entry of @p group.
/// @return false if the `.meta` has no entry named like @p group, or there
///         was nothing to change.
bool set_group_property(ojson& meta, const tile_group& group, const std::string& name,
    const std::optional<tile_property_value>& value);

/// @brief Where a tile's resolved property value comes from (the order
///        `tileset_asset::property()` tries them in).
enum class property_source { Tile, Group, Default };

/// @brief A resolved property value and where it comes from.
struct resolved_property {
  tile_property_value value;
  property_source source = property_source::Default;
};

/// @brief `tileset_asset::property()` on a bare definition: @p tile's own
///        value, else its group's (a transition tile: its majority corner
///        group's, ties to the later group), else the schema default.
/// @return `std::nullopt` if @p name is not in the schema.
std::optional<resolved_property> resolve_property(
    const tileset_definition& def, const tile_def& tile, const std::string& name);

/**
 * @brief Applies the overrides of generator @p meta to @p def (a baked
 *        definition, possibly older than the `.meta`): what a rebake gives.
 *        Used so the editor shows painted edits before the rebuild.
 * @return false with @p error set if the result is not a valid definition
 *         (@p def is then unchanged).
 */
bool apply_meta(const ojson& meta, tileset_definition& def, std::string& error);

} // namespace tileset_meta

namespace tileset_meta {

/// @brief Classifies the source of tileset @p path.
source_info classify(context& ctx, const std::string& path);

/// @brief The tileset's current definition for editing: the baked one with a
///        generator's overrides applied, or a definition source's JSON.
/// @return false (with @p error) if it cannot be read.
bool load_definition(context& ctx, const std::string& path, const source_info& info, tileset_definition& out,
    std::string& error);

} // namespace tileset_meta

/**
 * @brief An undoable edit of a tileset with a definition source or none
 *        (`source_kind::Definition` / `Unsourced`): @p mutate changes the
 *        definition, which is written to `<name>.tileset.json` (created with its
 *        `.meta` on the first edit) and rebaked at once; the asset reloads.
 * @return Null if the tileset is not editable this way, @p mutate returns
 *         false, or the result is invalid.
 */
std::unique_ptr<editor_command> make_tileset_definition_command(context& ctx, const std::string& path,
    const std::string& setting, const std::function<bool(tileset_definition& def)>& mutate);

/**
 * @brief An undoable edit of the generator `.meta` of tileset @p path: @p mutate
 *        changes the parsed `.meta`, the file is written
 *        (`set_asset_files_command`) and the tileset waits for a rebuild.
 * @param setting  What changes, for the history label (e.g. `collision`);
 *                 edits with the same label and merge id merge.
 * @return Null if the tileset has no editable `.meta`, or @p mutate returns
 *         false.
 */
std::unique_ptr<editor_command> make_tileset_meta_command(context& ctx, const std::string& path,
    const std::string& setting, const std::function<bool(nlohmann::ordered_json& meta)>& mutate);

} // namespace bdg::genie
