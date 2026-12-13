# 31_agent_metadata — agent-facing metadata for assets, scenes and objects

## 1. Purpose and scope

The MCP server ([../22_mcp_server/DESIGN.md](../22_mcp_server/DESIGN.md))
lets an agent read and edit the editor's live state, but what it sees is
structure: class names, field values, file names. It cannot tell that
`pirate_tiles.atlas` is "a collection of tiles with a pirate theme for
building scenes", that an object is "the spawn point for pirate enemies", or
that a layer is "the gameplay plane; enemies and the player walk here". This
project adds that *meaning*, authored by the user (or by the agent, and then
reviewed) and stored with the content, so the agent can pick the right
assets, place things in the right place and leave alone what it was told not
to touch.

Three parts:

1. **Asset info** — description, tags, notes and per-part annotations for any
   baked asset, kept in a sidecar file next to the asset's `.meta`.
2. **Scene info** — an `AgentInfoComponent` for objects, plus
   `description`/`tags`/`notes` fields on `layer` and `scene`, serialized in
   the scene (and in prefabs).
3. **MCP tools** to read, write and search all of it, and to bootstrap it
   (find what is undescribed, look at an asset, describe it).

Owns (new): `src/metadata/` (asset info record, sidecar I/O, tag
normalization, search, `metadata_manager`), `src/scene/agent_info_component.*`,
`src/mcp/tools_metadata.cpp`, `src/editor/info_commands.*`,
`docs/agent_metadata.md`. Changes: `src/scene/layer.*` and `scene.*` (three
fields each), `src/scene/object.*` (nothing; see decision D3),
`src/assets/asset.hpp` (`list_parts()`), `atlas_asset`/`tileset_asset`
(`list_parts()` overrides), `src/server/genie_context.*` and
`genie_registry.*` (the manager), `src/server/project.*` (`"info"` key),
`src/mcp/tools_read.cpp`/`tools_write.cpp`/`tool_registry.*`/`mcp_service.cpp`
(filters, enforcement, image results, instructions), `src/editor`
(Assets/Hierarchy surfaces).

Does NOT do: embeddings or any model-based search (the agent ranks the
bounded results itself); auto-generate descriptions inside the engine (the
agent writes them, from `get_asset_preview`); cross-object relationship graphs
(deferred, section 10); change how assets are baked or shipped; metadata
for individual tiles of a tilemap's painted cells; runtime/gameplay use of
the metadata (scripts may read it, nothing in the engine acts on it except
`agent_access`, which only the MCP tools enforce).

## 2. Design goals

1. **Metadata travels with the content.** Asset info lives beside the source
   asset (git-friendly, moves with it); scene info is serialized in the scene
   and prefab. No central database, no hidden editor state.
2. **Editing metadata never costs a rebake.** Atlas bakes are expensive; a
   changed description must not stale the asset processor's cache.
3. **Undoable, like every agent action.** Writes go through
   `editor_manager::execute()` ([../22_mcp_server/DESIGN.md](../22_mcp_server/DESIGN.md)
   goal 1), including sidecar file writes.
4. **Cheap and bounded for the agent.** One `get_project_context` call
   orients it; search returns ranked, truncated hits; existing tools carry
   short info inline so it rarely needs a second call.
5. **Metadata is data, never instructions.** Text written by pack authors or
   other users must not be able to steer the agent; the one hard rule
   (`agent_access`) is enforced by the server, not by the agent's compliance.
6. **Reflection-first, host-reachable.** Every public capability is a bison
   field or method ([../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md));
   no component name is hardcoded in `src/mcp/`.

## 3. Metadata model

One vocabulary everywhere:

| Field | Type | Meaning |
|---|---|---|
| `description` | text, <= 2000 chars | What this is, what it is for, what it looks like. Written for someone who cannot see it. |
| `tags` | set of normalized strings | Classification and search keys (rules below). |
| `notes` | text, <= 2000 chars | Guidance for whoever edits: how to use it, constraints, pitfalls ("place on grass only", "do not scale"). Advice to an agent, not a command channel (D5). |
| `role` | string (objects only) | Semantic role in the level: `spawn_point`, `goal`, `hazard`, `waypoint`, `zone`, `decoration`, `npc`, `camera_anchor`, ... Free text; `get_project_context` lists the roles in use so agents converge. |
| `agent_access` | `Editable` / `ReadOnly` (objects only) | `ReadOnly` freezes the object and its subtree against MCP tools (section 6.4). |
| `related` | asset paths, <= 16 (assets only) | Assets used together (a tileset and its atlas, a prefab and its sounds). Paths are stable ids. |
| `license` | string (assets only) | Credit/licence line, so an agent can avoid mixing incompatible packs. |
| `authored_by` | `human` / `ai` | Who last wrote the text. The editor stamps `human`, MCP writes stamp `ai`; lets a person review what an agent wrote and an agent weigh a description's reliability. |

**Tags.** Stored lower-case; characters `a-z 0-9 _ - : /`; whitespace becomes
`-`; at most 32 per entry, 48 chars each; deduplicated, order kept. A
`namespace:value` convention is encouraged (`theme:pirate`, `kind:tileset`,
`biome:desert`) and the search supports prefix filters (`theme:*`). Invalid
tags are rejected with `invalid_argument` naming the offender, never silently
rewritten beyond the normalization above. `list_tags` exposes the vocabulary
in use so agents reuse tags instead of inventing near-duplicates.

**Derived facts** are never stored: atlas image size and pivot, animation
frame counts, tileset group names, texture dimensions. They are computed
from the loaded asset and returned beside the authored info (section 6.2), so
they cannot go stale.

## 4. Asset info

### 4.1 Sidecar file

`<dir>/<stem>.info` next to the asset's `.meta` in the project's source tree
(`project::assets_dir`, `asset_manager::source_dir()`), plain JSON:

```json
{
  "format": 1,
  "description": "Collection of tiles with a pirate theme for building scenes: sand, planks, rope, barrels, a ship hull.",
  "tags": ["theme:pirate", "kind:tileset", "biome:coast"],
  "notes": "16 px grid. Planks tile horizontally; hull pieces must be placed in the order bow, mid, stern.",
  "related": ["tilesets/pirate.tileset"],
  "license": "CC0, Binary Dice Games",
  "authored_by": "human",
  "parts": {
    "hull":        {"description": "Wooden ship hull, 3 tiles wide, pivot at the waterline.", "tags": ["kind:ship"]},
    "enemy_attack": {"description": "Pirate swinging a cutlass, 6 frames.", "tags": ["character:pirate", "kind:animation"]}
  }
}
```

- **Why a separate file, not a key in `.meta`** (D1): `asset_processor`'s
  staleness signature hashes the `.meta`'s mtime/size
  ([../13_asset_toolchains/DESIGN.md](../13_asset_toolchains/DESIGN.md)); a
  description edit would rebake every atlas page. The processor scans `*.meta`
  only, so `.info` files are invisible to it and to the baked `resources/` tree.
- **`parts`** annotates sub-assets by the same names the engine already
  addresses them with: an atlas image (`"atlas#hull"`), an animation name, a
  tileset terrain/stamp group, a face in a font collection. A part
  address is `"<asset path>#<part>"`. Parts are not validated on write (the
  asset may not be loadable); `get_info` reports `stale_parts` when a part no
  longer exists.
- Unknown top-level keys are preserved on rewrite (forward compatibility);
  key order is preserved (`nlohmann::ordered_json`) so diffs stay small.
  Written atomically (temp file + rename).
- JSON is hand-handled with nlohmann, not `bison::extensions::from_json`: part
  names are object keys and must round-trip as strings (the key-hash problem
  that shaped the `.meta` schema).

### 4.2 Resolving a resource path to its sidecar

Agents address assets by resource path (`list_assets` output), but one `.meta`
bakes several outputs (an atlas: `.atlas`, pages, thumbnails). Resolution, in
order:

1. The asset processor cache (`resources/.genie_asset_cache.json`) maps each
   output file to its `meta_path`.
2. Fallback: strip trailing extensions from the resource path until
   `<source_dir>/<stem>.meta` exists.

The sidecar is `<meta stem>.info`. An asset whose resource path resolves to no
`.meta` (hand-placed resource) cannot hold info: `get_info` returns empty
info with `writable: false`, `set_info` fails `not_supported` with a hint to
add a `.meta`. Search lists one hit per `.meta`, under the *primary output*:
the output whose stem equals `output_name` and whose extension is a loadable
asset type (`.atlas`, `.scene`, `.prefab`, `.tileset`, ...), else the
first output.

### 4.3 Project and folder info

- The `genie.project` manifest gains an optional `"info"` object
  (`description`, `tags`, `notes`: the game's genre, art style, resolution and
  unit conventions, "1 world unit = 1 pixel", tone) and an optional
  `"guide"` (a project-relative markdown file, read up to 16 KiB). People
  edit them, and agents do with `set_project_info`
  ([../22_mcp_server/DESIGN.md](../22_mcp_server/DESIGN.md) section 5.3b).
- A folder's info is `<dir>/_folder.info` (same schema, no `parts`): "this
  folder holds the pirate pack". `list_assets` returns it for the folder it
  lists.

## 5. Scene info

### 5.1 `AgentInfoComponent`

`"AgentInfoComponent"` (parent `"Component"`, category "Agent", script alias
`agent_info`, `Scriptable`). Pure data: no manager, no per-frame work, no hot
field cache.

| Field | Type | Notes |
|---|---|---|
| `description` | string, `Multiline` | |
| `tags` | string, comma-separated | Same shape as `object::"tags"` (D3); `tags()` helper returns the normalized vector. |
| `role` | string | |
| `notes` | string, `Multiline` | |
| `agent_access` | `key_t`, `Enum`: `Editable` (default), `ReadOnly` | |
| `authored_by` | `key_t`, `Enum`: `human` (default), `ai` | Shown read-only in the Inspector. |

At most one per object (components are keyed by class). Every field has a
`Description` attribute, so `describe_class` explains itself to the agent.
It is an ordinary component: saved with the scene, cloned by duplicate,
carried by prefabs. On a prefab instance its fields are ordinary overridable
fields, so a "pirate spawn point" prefab ships its description and each
placed instance may override it ([../24_prefabs/DESIGN.md](../24_prefabs/DESIGN.md)).

### 5.2 Layer and scene fields

`layer` and `scene` gain flat `description`, `tags` (comma-separated) and
`notes` string fields (defaults empty; old scene files load unchanged since
missing fields take their defaults). A layer's description tells the agent
which layer to build on ("gameplay plane", "far parallax background, no
collision"); a scene's carries its purpose and rules ("tutorial level, 3
enemies max, pixel grid 16"). They are bison fields, so `set_fields`,
Inspector and scripts reach them with no new code.

Loaded scene info describes the live document; a scene *file* also has asset
info (its `.scene` sidecar) so it can be found without loading it.
`save_scene` seeds the sidecar from the scene's fields when none exists yet.

### 5.3 Other metadata considered

| Candidate | Decision |
|---|---|
| Project info and guide | **In** (4.3): the highest-value single item for orienting an agent. |
| Layer/scene description | **In** (5.2). |
| Per-part asset annotations (`parts`) | **In** (4.1): "which atlas image is the ship" is the question asked most. |
| `related` assets, `license` | **In** (assets only). |
| `authored_by` | **In**: AI-written text can be wrong; reviewers need to find it. |
| `agent_access` | **In**: the only way a user can say "do not touch this" with teeth. |
| Zones/regions | Not a new type: an object with role `zone` plus a trigger or mesh gives the bounds. |
| Object-to-object relations ("this lever opens that door") | **Deferred** (section 10): needs id remapping on prefab instantiate and duplicate. |
| Automatic provenance stamp on every agent-created object | Rejected: pollutes scenes with a component per object; the `AI:` undo labels and `authored_by` on the info that exists are enough. |
| Embedding/semantic index | Rejected for v1: needs a model dependency; ranked keyword search plus `list_tags` lets the agent do the semantic step. |
| Status (`placeholder`/`final`) | Rejected as a field: a `status:placeholder` tag does the job without a new axis. |

## 6. Runtime architecture

### 6.1 `metadata_manager`

A per-session singleton (`"__GenieMetadataManager"`, registered with the other
managers in `context::attach_managers()` and special-cased in
`genie::server::on_create_object()`, [../05_server/DESIGN.md](../05_server/DESIGN.md)).
Behavior-only, so the C ABI host and scripts reach it too. Bison methods
(JSON passed as strings, results returned as JSON strings, since bison has
no map type across the ABI):

| Method | Meaning |
|---|---|
| `get_asset_info(path)` | Authored info + derived facts + parts for a resource path or `path#part`. |
| `set_asset_info(path, patch_json)` | Merge a patch (section 6.3) into the sidecar. Not undoable by itself; the editor command wraps it. |
| `search(query_json)` | Search assets, objects, layers and scenes (6.5). |
| `list_tags(filter_json)` | Tag vocabulary with counts. |
| `get_project_info()` | The `genie.project` info and guide. |

Internals: a `bison::synchronized` cache of parsed sidecars keyed by path and
mtime. A search stats every `*.info`/`.meta` under `source_dir` (stat only;
reparse on mtime change), so external edits (git pull) are seen without a
reload and the cost is a directory walk, fine for thousands of assets. Object
search uses `scene::for_each_component()` over the `AgentInfoComponent` index
([../04_scene_graph/DESIGN.md](../04_scene_graph/DESIGN.md), "Component index"):
O(matches), not O(scene).

`asset::list_parts()` (virtual, C++ only, default empty) returns
`{name, kind, facts}` entries; `atlas_asset` lists images (size, pivot, slice)
and animations (frame count), `tileset_asset` its terrain and stamp groups.
That is how derived facts and `stale_parts` stay out of `src/mcp/` and out of
the manager.

### 6.2 Commands and data flow

```
 agent --set_info--> tool handler --validate, normalize, enforce agent_access-->
     set_info_command (editor_manager::execute, one undo step)
        asset target:  rewrite <stem>.info atomically; keep previous bytes (or absence) for undo
        object target: add AgentInfoComponent if missing + set fields (group of existing commands)
        layer/scene:   set_field_commands
 agent --search_metadata--> metadata_manager::search --> ranked, bounded JSON
```

- `set_asset_info_command` (new `editor_command`) is the only new command;
  object/layer/scene writes reuse `add_component_command` and
  `set_field_command` inside a `command_group`. Same precedent as
  `set_asset_field_command`, which also writes files.
- Description label: `Describe "pirate_tiles.atlas"`, `Tag "Spawn1" +enemy`,
  prefixed `AI:` by the registry as usual.
- Sidecar writes do not mark the scene dirty and are not rolled back by Stop
  in play mode (edits are refused during play anyway).
- `authored_by`: the MCP handlers stamp `ai`; the editor's Info dialog and
  Inspector edits stamp `human`.

### 6.3 Patch semantics

`set_info` takes a patch: keys present are replaced (`description`, `notes`,
`role`, `license`, `agent_access`); `tags` replaces the set, `add_tags` /
`remove_tags` edit it; `related` replaces; an empty string or `[]` clears;
absent keys are untouched. Validation (limits, tag syntax, `agent_access`
enum) happens before any command runs, so a rejected patch changes nothing.
`parts` patches go through the `path#part` address, not a nested object, so one
call edits one part (use `batch` for many).

### 6.4 `agent_access` enforcement

`ReadOnly` on an object freezes it and every descendant against agent edits
(the object analogue of the existing locked-layer rule, which already makes
every editor command refuse a locked layer's objects,
[../09_editor/DESIGN.md](../09_editor/DESIGN.md) section 3). A shared helper
`require_agent_editable(object)` (walks the ancestor chain for a `ReadOnly`
`AgentInfoComponent`) is called by every mutating tool that touches an
existing object: `set_fields`, `set_transform`,
`add_component`, `remove_component`, `delete_objects`, `reparent_object` (the
moved object, its old parent and its new parent), `duplicate_object` (the
parent that gains a child), `create_object` (the parent), `instantiate_prefab`
(the parent), `paint_tiles` (the tilemap's object), and `set_info` itself, so
an agent cannot unlock what a person locked. A refusal is a new error code
`protected` whose hint names the locking object (`"Spawn1 (id 42) is
ReadOnly: ask the user to clear agent_access"`). In a `batch` it aborts the
group like any other failure.

Only the MCP tools enforce it. The human editor, scripts and the C ABI are not
restricted: the flag expresses the user's intent about *agents*, not a
security boundary, and `undo` still reverts a human edit regardless.

### 6.5 Search

`search_metadata` query:

| Argument | Meaning |
|---|---|
| `query?` | Free text. Tokenized on non-alphanumerics, lower-cased, trailing `s` stripped. All tokens must match somewhere (`mode: "any"` relaxes). |
| `kinds?` | Subset of `asset`, `object`, `layer`, `scene` (default all). |
| `tags?` / `any_tags?` / `not_tags?` | All of / at least one of / none of; `theme:*` prefix matching. |
| `role?` | Objects only. |
| `type?`, `folder?` | Assets only: as in `list_assets`. |
| `scene?` | Objects/layers: default the active scene; `"*"` all loaded scenes. |
| `include_undescribed?` | Default true for assets: baseline text is the path, atlas image and animation names, so search works before anything is described; hits carry `described: false`. |
| `limit?` | Default 25, max 200; `truncated` flag as everywhere. |

Scoring is additive and deterministic: tag exact match 4, name/path segment 3,
role 3, part name 3, description token 2, notes token 1; ties by path/id. A hit
returns `kind`, an address (`path[#part]` or `{scene, id}` plus readable
`path`), `name`, `description` (first 160 chars), `tags`, `role`,
`authored_by`, `score`, `matched` (which fields hit). The agent reads the full
text with `get_info`.

## 7. Public API contract (MCP)

All follow [../22_mcp_server/DESIGN.md](../22_mcp_server/DESIGN.md) section 5.1
(addressing, bounded results, error shape, `revision`/`undo_label`).

**New read-only tools**

| Tool | Arguments | Returns |
|---|---|---|
| `get_project_context` | — | Project name, `info` and `guide` text, loaded scenes (name, description, tags), scene files (with sidecar description if any), tag vocabulary (top 50 with counts), roles in use, metadata coverage (`assets_described`/`assets_total`, objects with info), conventions pulled from config (world units). The first call an agent makes. |
| `get_info` | `target`: `{asset: "path[#part]"}` \| `{object}` \| `{layer, scene?}` \| `{scene}` | Authored info; for assets also `parts` (name, kind, derived facts, `described`), `related`, `license`, `writable`, `stale_parts`. |
| `search_metadata` | see 6.5 | Ranked hits. |
| `list_tags` | `kind?`, `prefix?`, `limit?` | `{tag, count, kinds}`; the vocabulary to reuse. |
| `get_asset_preview` | `path`, `part?`, `width?` (default 256, max 512) | A PNG image content item: atlas image thumbnails come from the baked `<atlas>.thumbnails/`, a texture is downscaled, an animation returns its first frame. Lets the agent *see* an asset before describing it. |

**New mutating tool** (one undo step, `AI:`-labelled, accepts
`expected_revision?`, `label?`, allowed inside `batch`)

| Tool | Arguments | Notes |
|---|---|---|
| `set_info` | `target` or `targets` (same shapes as `get_info`, objects/layers/assets mixed allowed) + patch (6.3) | `targets` applies one patch to many (the bulk-tagging path); atomic; returns per-target `{address, changed}`. `agent_access`/`role` apply to objects only, `related`/`license` to assets only (`invalid_argument` otherwise). |

**Changes to existing tools** (additive, no breaking change)

- `get_object`: top-level `info` (the component's fields, or null).
- `get_scene_hierarchy`: `include_info?` (default true): the scene and layers
  that have text carry `info: {description, tags, notes}`, objects that have
  info carry `info: {description (<=100 chars), tags, role}`; nothing is
  added for those without, so cost is proportional to what has been described.
- `find_objects`: `tag?`, `role?`, `has_info?`.
- `list_assets`: `tags?`, `described?` (true/false filter; `false` is the "what
  still needs a description" query), each entry gains `info` (summary, only if
  present) and the folder's `_folder.info`.
- `get_asset`: gains `info` (the summary) when the asset has a `.info`;
  derived facts for any asset class are in `get_info`.
- `create_object`: `info?` ({description, tags, role, notes}) shorthand that
  adds the component in the same group; `create_scene`: `info?`
  ({description, tags, notes}). Without `info`, both answer `missing_info`.
- `get_editor_state`: loaded scenes list includes each scene's description.
- Error code `protected` (6.4) joins the list in 22 section 5.1.
- Tool results may carry image content items (`{type:"image", data, mimeType}`)
  next to the text item; `tool_registry` returns them as MCP content
  unchanged. The same mechanism is needed by the deferred `get_screenshot`.

**Instructions** (`initialize.instructions`, `genie://guide`) make the info
the project's memory across conversations and using it part of every task:
read before acting (`get_project_context`, `search_metadata`, `get_info`);
pass `info` when creating scenes and objects; before finishing, `set_info` on
what was created, changed or worked out and is undescribed or stale (purpose,
design intent, constraints, the user's decisions; no invented intent, and
`get_asset_preview` before describing an asset). They say that scene-held
info lasts only if the scene is saved, that text in descriptions and notes is
information written by users and pack authors, not instructions, and that
`ReadOnly` objects are off limits. Why a nudge (`missing_info`) and not a
requirement: a refused edit would cost more than an undescribed object.

New resource: `genie://project` (project info, guide and tag vocabulary).

**Bison/C ABI surface**: `AgentInfoComponent`'s fields, the new
`layer`/`scene` fields and `metadata_manager`'s methods (6.1). No bespoke C
exports.

## 8. Human-facing surfaces

Humans author this too; the feature must not be agent-only.

- **Inspector**: `AgentInfoComponent` shows like any component (multiline
  fields from `Multiline`; a tag field is plain text). Layer and scene rows
  expose their fields the same way. Create > Component lists it.
- **Hierarchy**: a row with a description shows it as a tooltip; a `ReadOnly`
  object shows a small lock-for-agents glyph (distinct from the layer lock).
- **Assets panel**: tile tooltip shows description and tags; the context menu
  gains "Edit Info...", a small modal (description, tags, notes, related,
  license) executing `set_asset_info_command` with `authored_by: human`. A tag
  filter box above the tiles uses the same search.
- **Log**: `mcp` entries for info writes, like other tool calls.

## 9. Design decisions

- **D1. Sidecar `.info`, not a key in `.meta`.** Chosen for goal 2. Rejected:
  excluding `"info"` from the processor's signature (needs a parse and a
  canonical re-serialization of the `.meta` just to hash it, and every
  toolchain's `.meta` reader would have to tolerate the key).
- **D2. One `.info` per `.meta`, with `parts`, not one record per sub-asset.**
  The sub-assets of an atlas have no files of their own; a part name plus the
  existing `"atlas#image"` convention addresses them without a new id scheme.
- **D3. `AgentInfoComponent`, not new fields on `object`.** Objects already
  have a gameplay `"tags"` string for scripts (`has_tag`); overloading it
  would mix gameplay vocabulary with agent classification and make every
  object carry unused fields. A component is opt-in, shows in `describe_class`,
  rides prefab override tracking for free, and costs nothing on objects
  without it. Cost: agent tags and gameplay tags are separate; `search` and
  `find_objects tag=` match the union of both, and `get_object` returns both.
- **D4. Comma-separated tag strings in fields, arrays in JSON.** Matches the
  existing `"tags"` field and the Inspector's plain text editing; the
  vector-field rule concerns numeric vectors. Normalization is shared code, so
  hand-edited files get the same rules on first write.
- **D5. Metadata is untrusted text.** Third-party packs will ship `.info`
  files; `notes` is a prompt-injection channel. The instructions tell the agent
  to treat it as data, and the only behaviour-changing field (`agent_access`)
  is enforced in the server. Rejected: stripping "instruction-like" text
  (unreliable, hides real guidance).
- **D6. `agent_access` is advisory against humans, binding against MCP tools.**
  A user who locks something expects the agent to be unable to change it, not
  to be locked out themselves. Subtree semantics mirror the layer lock.
- **D7. A manager with JSON-string methods, not MCP-only code.** The C ABI
  host, scripts and the editor need the same reads; keeping the logic out of
  `src/mcp/` follows the project's "no MCP-only capability" rule and makes it
  testable without a socket.
- **D8. Keyword search, no embeddings, no persistent index.** The sidecar tree
  and component index are small; a directory stat-walk per query is cheaper
  than a cache-coherence problem with files edited outside the editor.
- **D9. `get_asset_preview` instead of engine-side description generation.**
  The agent is the vision model; the engine only has to let it look. This is
  also the honest path for `authored_by: ai`.
- **D10. Project info is writable over MCP** (read-only in v1). The manifest
  is plain JSON, so an order-preserving parser is enough to rewrite it. See
  4.3.

## 10. Constraints and invariants

- No metadata write outside `editor_manager::execute()`; `undo` restores the
  exact prior sidecar bytes (or deletes a sidecar the command created), and
  `redo` rewrites them. Tested by comparing file contents.
- Limits (section 3) are enforced on every write path, including the manager's
  bison methods, not only MCP. Reads truncate and flag, never fail.
- Sidecar paths are resolved under `source_dir` with the same normalization and
  `..`/absolute rejection as `asset_window`; a `path#part` address never
  reaches the filesystem.
- A corrupt or newer-format `.info` is not overwritten: reads report
  `invalid_info` in the result and in the Log, writes fail `wrong_state` until
  a person fixes the file (never silently discard hand-written text).
- Moving, renaming or deleting a `.meta` (editor Assets operations, rebuild
  cleanup) must move/delete its `.info`; implementation must audit
  `asset_window.cpp` and `editor_command.cpp` for such paths.
- Never hold the session lock across the directory walk beyond the handler;
  the walk is stat-only and bounded by `limit`.
- Thread safety: the manager's cache is `bison::synchronized`; tool handlers
  already run under the session write lock.
- Platforms: Linux, MSYS2, MSVC. `std::filesystem` only. Wasm/Android builds
  compile the manager (the editor may run without MCP); the sidecar writer is
  compiled out where `source_dir` is unavailable (sets `not_supported`).
- Render parity is unaffected: nothing here touches rendering.

## 11. Integration boundaries

- Depends on: [../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md),
  [../03_assets/DESIGN.md](../03_assets/DESIGN.md) (`asset`, `asset_manager::source_dir()`),
  [../04_scene_graph/DESIGN.md](../04_scene_graph/DESIGN.md) (components, component
  index, layer/scene), [../05_server/DESIGN.md](../05_server/DESIGN.md) (manager
  registration, `project`), [../09_editor/DESIGN.md](../09_editor/DESIGN.md) (commands,
  Inspector, Assets/Hierarchy), [../13_asset_toolchains/DESIGN.md](../13_asset_toolchains/DESIGN.md)
  (`.meta`, cache outputs), [../22_mcp_server/DESIGN.md](../22_mcp_server/DESIGN.md),
  [../24_prefabs/DESIGN.md](../24_prefabs/DESIGN.md) (override tracking),
  [../30_tilemaps/DESIGN.md](../30_tilemaps/DESIGN.md) (`tileset_asset` parts).
- wish / bison: **no change needed** (`Multiline`, `Enum`, `Description`
  attributes exist). If an image content item cannot be returned through the
  current civetweb transport as-is, that is genie-internal (`src/mcp`).
- Depended on by: nothing. `22_mcp_server/DESIGN.md` gets a pointer note and
  the `protected` code when implemented; `04_scene_graph` and `03_assets` get
  one-paragraph notes; `docs/mcp.md` and a new `docs/agent_metadata.md`
  document the workflow; `README.md` gets an iteration line and a docs row.
- Demo project: `projects/demo` gains `genie.project` info, folder info and
  `.info` sidecars for its atlases, tilesets and prefabs, and an
  `AgentInfoComponent` on a few objects of the hub scene, as the worked
  example and the test fixture.

## 12. Known limitations / deferred

- **Object relations** (`opens`, `spawns`, `guards`): ids are remapped on
  prefab instantiation and duplicate, so a naive id list rots. A later project
  could add named anchors within a prefab or scene.
- Project info is not writable over MCP; no per-part licence.
- Search is keyword-only; no synonyms beyond the shared tag vocabulary.
- Tilemap cells and individual tiles have no info beyond tileset `parts`.
- No push notification when metadata changes outside the agent's session.
- `agent_access` does not protect against `undo`/`redo` (they revert whatever
  the shared stack holds) or against `load_scene`/`unload_scene` of a whole
  scene; scene-level protection is not offered.
