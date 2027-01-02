# genie — MCP server (AI-agent control of the editor)

genie can run a [Model Context Protocol](https://modelcontextprotocol.io)
server inside the editor process. An AI agent (Claude Code, Claude Desktop, any
MCP client) connects to it, **reads** the editor's live state (scene
hierarchy, components and their properties, assets, class schemas) and
**acts** on it — create scenes and objects, set fields, duplicate, reparent,
delete. Every action is an editor command on the normal undo/redo stack, so
the user sees the result live and can press Ctrl+Z. Design:
[spec/22_mcp_server/DESIGN.md](../spec/22_mcp_server/DESIGN.md).

## Starting it

```sh
./build/app/genie --mcp_port=8765
```

| Flag | Config key | Default | Meaning |
|------|------------|---------|---------|
| `--mcp_port` | `mcp.port` | `0` (off) | HTTP port; the endpoint is `http://127.0.0.1:<port>/mcp` |
| `--mcp_bind` | — | `127.0.0.1` | Bind address. Keep it on localhost |
| `--mcp_token` | `mcp.token` | empty | If set, clients must send `Authorization: Bearer <token>` |
| — | `mcp.allow_play_edits` | `false` | Allow edits while the simulation is playing |

Connect a client, for example Claude Code:

```sh
claude mcp add --transport http genie http://127.0.0.1:8765/mcp
```

Requests whose `Origin` header is not localhost are rejected (DNS-rebinding
guard). The server speaks the Streamable HTTP transport with JSON responses
(no server-sent events yet).

## What the agent can do

Read-only: `get_editor_state`, `get_scene_hierarchy`, `get_object`,
`find_objects`, `list_classes`, `describe_class`, `list_assets`, `get_asset`,
`get_undo_history`, `get_log`, `list_input_actions`, `get_tilemap`,
`get_tilemap_cells`.

Screenshots: `get_screenshot` returns a PNG of what the editor shows, so an
agent can check its own work. `target` is `editor` (default: the whole window
with every panel, plus where the Scene and Game views are in the image),
`scene` or `game` (that view alone). For a view it reports `world_visible`,
the world rectangle the image covers (y down), so pixels map to world
positions. `max_size` (default 1600) scales the image down, `delay_ms`
(default 150) gives assets time to load. The view must be on screen: the Game
tab is behind the Scene tab (bring it forward with `show_panel`). It works
in every editor build (no `WISH_ENABLE_AUTOMATION` needed) but not inside
`batch`. `show_panel {panel}` shows an editor panel and brings its tab to the
front (`game`, `scene`, `log`, `assets`, ...). `set_scene_view` moves the
Scene view's camera first: `frame` (object ids to centre and fit) or `center`
and/or `zoom`.

Input: `send_input` uses the window like a person, in the editor's panels or
in the running game (also in `--mode=game`). `events` play in order, one step a
frame, and the call returns once the last was drawn:

```json
{"target": "game", "events": [
  {"type": "click", "x": 640, "y": 380},
  {"type": "text", "text": "127.0.0.1"},
  {"type": "key", "key": "enter"},
  {"type": "drag", "x": 100, "y": 100, "to_x": 300, "to_y": 100},
  {"type": "wait", "ms": 500}
]}
```

| Event | Fields |
|-------|--------|
| `move`, `mouse_down`, `mouse_up` | `x`, `y`, `button` (`left`, `right`, `middle`) |
| `click` | `x`, `y`, `button`, `count` (2 is a double click), `hold_ms` |
| `drag` | `x`, `y`, `to_x`, `to_y`, `button`, `steps` |
| `touch_down`, `touch_move`, `touch_up` | `finger` (0 to 9, default 0), `x`, `y`: fingers on the touch screen, for touch controls and touch bindings. They are not the pointer: `click` presses the game's menus |
| `wheel` | `x`, `y`, `dy` (up is positive), `dx` |
| `key` | `key` (names as in input maps), `modifiers` (`ctrl`, `shift`, `alt`), `hold_ms`, `action` (`press`, `down`, `up`) |
| `text` | `text`, typed into the focused field |
| `gamepad` | `control` (`button_south`, `left_stick_x`, ...), `value`, `hold_ms`, `hold`, `gamepad` (1 to 8, default 1). The first event plugs that gamepad in; `connected: false` unplugs it |
| `action` | as `send_action` |
| `wait`, `release_all` | `ms` |

`x` and `y` are pixels of the image `get_screenshot` returns for the same
`target` and `max_size`. With target `game` or `scene`, `world` (and
`to_world`) give a world position instead. Keys and fingers still down at the
end are released unless `keep_held` is true.

`send_action {action: "Player/Jump"}` fires an action of the project's
input maps (`.inputmap`) in the running game without knowing its controls:
`pressed` for a button, `value` for an `axis1d`, `x` and `y` for an `axis2d`,
`phase`, `direction` and the rest for a gesture. It lasts `hold_ms` (default
100), or until a call with `release` if `hold` is true. `player` gives it to one
[local player](input.md#local-players). `list_input_actions` lists the loaded
actions with their kind, controls and current value, the players and the gamepads.

Layers: `set_layer {layer, name?, index?, fields?}` renames, reorders (`index`
0 is the back) and sets `visible`, `sort_mode`, `sort_axis`,
`camera_distance`, `screen_space`, `perspective`, `backdrop`,
`after_post_processing` and `haze`, as one undo step. `create_layer {name, index?, fields?, info?}` adds one, in front of the
others or at `index`. `delete_layer {layer, with_objects?}` deletes one; a layer
with objects only when `with_objects` is true, and never the last layer. Layers
the user locked, and sketch layers, are refused.

Scenes: `set_scene {scene?, fields}` sets the scene's own fields, as the
Inspector's scene section does: `cell_size` (the grid tilemaps lie on),
`physics_plane`, the navigation settings and so on.

Scripts ([scripting.md](scripting.md)): `read_script`, `write_script` (whole
source; one that does not compile is refused with the error and nothing is
written), `attach_script {object, path, class_name?}` and
`get_script_status` (state and traceback of running instances, so play
first). Runtime errors and prints are also in `get_log`.

Project info: `set_project_info {description?, tags?, notes?, guide?}` writes
the `info` object of `genie.project` and the guide file it names (`GUIDE.md`
if none), which `get_project_context` returns to later conversations.

`get_asset` loads the asset if nothing uses it yet; for a tileset it also
lists the `groups` (id, name, terrain or stamp, a stamp's size) and the `tiles` (id, name,
group) that `paint_tiles` takes. A tile's name is the image it shows.

`get_object` returns `visible`, the object's own *Visible*, and `visible_in_tree`, which is
false also when an object above it is hidden. `get_scene_hierarchy` marks a hidden object with
`"visible": false`. Neither tells whether a camera or a hero sees it.

`get_object` also returns `panel_open` for an object with a `UiPanelComponent`:
whether the menu panel is open now, for example to wait for one after a click.

Performance: `get_performance_stats` (`window`, default 600 frames) returns FPS,
time per engine system with percentiles, scene/draw/texture counters, per-layer
object counts, the most expensive scripts and post effects, and advice
([spec/38_performance_panel](../spec/38_performance_panel/DESIGN.md)). The first
call starts collection; frames are sampled only while the game draws.

Metadata (see [agent_metadata.md](agent_metadata.md)): `get_project_context`, `get_info`,
`search_metadata`, `list_tags` (read) and `set_info` (edit: describe assets, objects, layers
and scenes; role and `agent_access` on objects). `get_object`, `get_scene_hierarchy`,
`find_objects` and `create_object` carry/accept an `info`.

The server's instructions make this agent info part of every task: read it
before changing or reusing something, pass `info` to `create_scene` and
`create_object`, and record purpose and design intent with `set_info` before
finishing. A `missing_info` entry in a result marks something left
undescribed. `get_asset` returns the asset's `info`, and
`get_scene_hierarchy` the scene's, layers' and objects'.

Post-processing (read-only; see [post_processing.md](post_processing.md)):
`list_post_effects` (built-in and project effects) and `describe_post_effect`
(parameters, textures, passes). Camera slots are edited with the camera's
methods (`add_effect`, `set_effect_param`, ...).

Localization (see [localization.md](localization.md)): `list_strings`
(`language`, `prefix`: keys with values, missing ones and the default text),
`get_string` (one key in every language), `set_string` (`key`, `language`,
`value`; edits the `.lang` source and rebakes; `null` removes the key) and
`preview_language` (switch the session's language, `qps` included). Game UI
components are edited with the ordinary field tools
([game_ui.md](game_ui.md)).

Packages (see [packages.md](packages.md)): `list_packages` (read: each
declaration, its file count or files with `include_files`, the startup
package, sizes from the last build, the last build's status) and
`build_packages` (`clean`, `wait` default true, `timeout_seconds`): bakes and
builds the packages, catalog and player project, and returns the status,
counts, errors and log tail. The editor reloads the loaded assets it baked
anew. It is not undoable, blocks the editor while it
waits, and is refused while playing. Declarations are files
(`<name>.package.meta`); a scene's links are its `packages` field.

Sketches (read-only; see [sketch.md](sketch.md)): `list_sketches`, `get_sketch`,
`get_sketch_element`, `sample_sketch_area`, `get_sketch_image` (PNG + legend; one view),
and `get_selection` (what the user selected and is looking at). Sketch layers
are written by the user only: every mutating tool refuses them with the error
code `protected`, and `undo`/`redo`/`jump_to_history` refuse to cross a sketch
step.

Editing (each call is **one undo step**, labelled `AI: <label>`):
`create_scene`, `create_object` (components, fields and transform inline),
`set_fields`, `set_transform`, `add_component`, `remove_component`, `duplicate_object` (`copies`, `offset`,
`name_pattern`), `reparent_object`, `delete_objects`, `set_asset_fields`, and
`batch` — several operations as one atomic undo step (all rolled back if one
fails; later operations may use earlier results as `"$0.id"`). New objects,
copies and prefab instances go last among their siblings (`sibling_order`), so
they are drawn in the order they were made.

`fields` maps a field's name to its value. Two forms go beyond plain values:

- **Lists and dicts.** Fields that `describe_class` gives the type `list` or
  `dict` (script `slots`, camera `post_effects`, sprite `shader_params`, a
  selector's `options`) take a whole array or object, or one value by its path:
  `{"slots.0.params.speed": 2.5}`. An index one past the end appends an entry.
  Object references inside them are `{"object": id}`.
- **Data bindings** of Game UI components: `"<field>_binding"` ties a field to a
  source, as in `{"value_binding": "{{settings:audio.music_volume}}"}`. An empty
  string removes the binding.

Prefabs ([prefabs.md](prefabs.md)), each one undo step: `instantiate_prefab`,
`create_prefab`, `apply_prefab_overrides`, `revert_prefab_overrides`,
`unpack_prefab`. `get_object` includes a `prefab` entry (the prefab, the
instance root, the object's node path, and on a root its override marks).
Objects that belong to a prefab instance cannot be deleted or reparented
(`wrong_state`).

Tilemaps ([tilemaps.md](tilemaps.md)), one undo step: `paint_tiles` paints a
`TilemapComponent` with a terrain group (random variants and automatic
transitions), a stamp group, one exact `tile` by id or name, or `erase`, over a `rect`
`[x0, y0, x1, y1]` or a list of `cells`; it returns the changed-cell count
and the cells left without an exact transition tile. `paint_blocks` fills cells
with a [block](tilemaps.md#blocks) (`shape`, `color`, `turns`, `flipped`, `sides` of a
thin wall, `collision`) on `height` levels from `level`, or only changes colors
(`recolor`) or removes blocks (`erase`); it needs no tileset. `list_block_shapes`
(read only) names the shapes and the sides each shows, and `export_block_guides
{size?}` writes their reference tiles into the project (not undoable).
`place_buildings {buildings: [{name, x, y, level?, facing?, variant?}]}` places
[buildings](tilemaps.md#buildings) of the tileset and returns those refused because
another is in the way; `remove_buildings` removes whole ones; `export_building_guides`
writes their outlines to paint over (not undoable).

**Detailing a block-out.** Build a level from plain blocks, then ask the agent to
paint it ("make the red blocks brick houses with doors and windows, the green ones
grass"). It has four tools for that:

| Tool | Use |
|------|-----|
| `get_tilemap {object, page?}` | Overview: per level the bounds, blocks by shape, painted and still unpainted faces; the block colors with hex, name and number of blocks |
| `get_tilemap_cells {object, rect?, cells?, level?, height?, shape?, color?, unpainted?, limit?, offset?}` | The blocks and the tile on each side they show. Equal neighbours are one entry with a `rect`; `covered` names the sides hidden by other blocks |
| `paint_block_faces {object, faces?, group \| tile \| erase, rect?, cells?, level?, height?, shape?, color?, unpainted?, covered?}` | Paints the sides (`top`, `sides`, `north`, `south`, `east`, `west`) of the blocks picked, without touching the blocks or painting hidden sides. A terrain `group` gets transitions on each flat surface |
| `paint_tiles {face, level, ...}` | Single details: a door, a window, a stamp |

For example, all walls of the blocks of color 3, then a row of windows on one of them:

```json
{"object": 12, "color": 3, "faces": ["sides"], "tile": "brick"}
{"object": 12, "face": "south", "level": 1, "tile": "window", "cells": [[4, 9], [6, 9]]}
```

Say what the colors stand for, in the request or in the map's
[Agent Info](agent_metadata.md), and use one color per material.

Worlds ([worlds.md](worlds.md)): `get_world` (a world's scenes with their
bounds on the map, neighbours and overlaps, the scenes not placed yet and all
worlds), `create_world {path?, plane?, grid?}` (not undoable) and
`edit_world {scenes: [{scene, position?, size?, origin?, fit?, name?}],
remove?, plane?, grid?}`, one undo step: a scene not in the world yet is
added, sized to its content by default.

Editor state, not undoable: `select_objects`, `set_active_scene`,
`set_play_state`, `undo`, `redo`, `save_scene`, `load_scene`, `unload_scene`
(`load_scene`/`unload_scene` clear the undo history, like the File menu).

Undo history, as the editor's History panel shows it
([spec/29_undo_history](../spec/29_undo_history/DESIGN.md)):

- `get_undo_history` returns `entries` (oldest first: `index`, descriptive
  `label` such as `Move "Player" to (120, 48)`, `kind`, `applied`), the
  current `position` (entries `[0, position)` are applied), `save_points`
  (`{position, path, time, opened}`, one per Save / Save As / open) and a
  `serial`. `include_children` adds the steps inside grouped entries.
- `jump_to_history {position | save_point: {path}}` moves the scene to that
  state (0 = initial state; a save point = the newest state written to that
  file), undoing or redoing as many steps as needed.
- `collapse_history {before_index}` permanently discards every entry older
  than `before_index` (destructive; the scene does not change).
- `save_scene` records a save point and returns it.

Pass the `serial` from `get_undo_history` to `jump_to_history` /
`collapse_history`; they fail with `conflict` if the history changed in
between (e.g. the user edited), and with `busy` while a batch runs. Neither
can run inside `batch`.

Edits are refused while the editor is playing (`wrong_state`), because
stopping restores the edit-time scene. Pass `expected_revision` (from
`get_editor_state`) to fail with `stale_state` if someone else edited in the
meantime.

Tools are generic over the class registry: `describe_class` returns a class's
fields (type, default, range, enum values, units), so new components need no
MCP code. Values map to JSON as: numbers/bools/strings as-is, vectors as
`[x, y]`, colors as `[r, g, b, a]` or `"#RRGGBB[AA]"`, enums by name, asset
references as a path (atlas images as `"<atlas path>#<image name>"`).

## Example

> "Add a scene using the pirate level assets with 10 enemies."

The agent calls `list_assets` (finds the pirate atlas and its image names),
`describe_class` for the components it needs, then one `batch`:
`create_scene`, `create_object` for the level, `create_object` for one
enemy (a pose and a mesh whose `image` is the enemy's atlas image), and `duplicate_object` with `copies: 9, offset: [120, 0]`. One
Ctrl+Z removes the whole scene.

## Limits

- Only the editor session with the editor UI attached is reachable.
- It cannot import or bake new asset files; it works with what is already in
  the session's resource directory.
- A sprite's look is fields of its `SpriteComponent` (`image`, `color`,
  `emissive`, `shader_name`); set them with `set_fields`.
- No stdio transport or push notifications yet.
- `get_screenshot` shows the window as it is (see `set_scene_view` and
  `show_panel`), and fails if the window is minimized.
