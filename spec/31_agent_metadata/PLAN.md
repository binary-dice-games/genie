# 31_agent_metadata — implementation plan

> **Implementation status.** Done: steps 1-6 in a reduced form and step 8 (editor
> surfaces, below). Not done: `asset::list_parts()` and derived facts (step 2),
> `genie://project` and `list_assets` info/`described`/folder info (step 6),
> `get_asset_preview` (step 7), and demo content (step 9). Step 8 deviations: the
> asset "Edit Info" is an Agent Info section in the Inspector (select the asset)
> rather than a modal from the Assets context menu; the read-only marker is a
> `[AI: read-only]` label suffix, not a glyph. The `.meta` audit found one deleting
> path (undo of Create Material), which now removes the `.info` too; the editor
> has no move/rename of assets.
> Implemented: `src/metadata/` (tags, `.info` read/patch/write, path
> resolution), `AgentInfoComponent` and layer/scene fields, `set_asset_info_command`,
> `get_project_context`/`get_info`/`set_info`/`search_metadata`/`list_tags`,
> `agent_access` enforcement (`protected`, central in `tool_registry::invoke`),
> and the `info` hooks of `get_object`/`get_scene_hierarchy`/`find_objects`/`create_object`.
> Deviations: there is no `metadata_manager`; the MCP layer reads sidecars
> directly (the directory walk per search as designed); asset search addresses a
> `.meta` by its stem path (`atlases/pirate`) because the processor cache is not
> consulted; `search_metadata` also covers sketch layers and elements (spec 32).

Implements [DESIGN.md](DESIGN.md): asset `.info` sidecars, `AgentInfoComponent`
and layer/scene fields, `metadata_manager`, `agent_access` enforcement and the
MCP tools. Section references ("DESIGN 6.4") point into that document.

Follow the steps in order. Update this plan before diverging from it and tag
each step's result when done (`[done]`, `[done, deviated: ...]`). Every step
keeps the native build and the `wasm` preset building and all existing tests
green. Until step 6 no MCP behavior changes; until step 3 no scene file,
class or existing test changes behavior. Old scene files load unchanged
(missing fields take defaults).

## Step 1: asset info record and sidecar I/O

**Goal:** a pure C++ library reads, validates, merges and writes `.info`
files (DESIGN 3, 4.1, 6.3).

**Deliverables:**
- `src/metadata/tags.hpp/.cpp`: `normalize_tag()`, `normalize_tags()`
  (lower-case, charset, whitespace to `-`, dedupe, 32 tags x 48 chars),
  `split_tags()`/`join_tags()` for comma-separated fields, prefix matching.
- `src/metadata/asset_info.hpp/.cpp`: `asset_info` struct (description,
  tags, notes, related, license, authored_by, parts, preserved unknown keys),
  `read_asset_info()`, `apply_patch()` (DESIGN 6.3 semantics, limit checks
  that throw `std::invalid_argument` naming the offender), `write_asset_info()`
  (nlohmann `ordered_json`, atomic temp + rename, unknown keys and key order
  preserved). A newer `"format"` or malformed file yields a typed error and is
  never overwritten.
- `genie_metadata` static library (no wish/SDL dependency, like
  `genie_toolchains`) linked into `genie_core`; `genie_metadata_tests`.

**Tests:** tag normalization edge cases; patch semantics (replace, add/remove
tags, clear, absent keys untouched, limits rejected with nothing changed);
round trip keeps unknown keys and ordering; atomic write leaves the old file
on failure; corrupt and newer-format files are reported and not overwritten.

## Step 2: path resolution, folder info, `list_parts()`

**Goal:** map a resource path (or `path#part`) to its sidecar, and let assets
report their parts (DESIGN 4.2, 4.3, 6.1).

**Deliverables:**
- `src/metadata/info_paths.hpp/.cpp`: `resolve_info_path(source_dir,
  resources_dir, resource_path)` using the asset-processor cache
  (`.genie_asset_cache.json` outputs), falling back to extension stripping;
  `primary_output()` rule; `_folder.info` lookup; sandbox check (`..`/absolute
  rejected).
- `asset::list_parts()` virtual (default empty) returning `{name, kind,
  facts}`; overrides on `atlas_asset` (images: size, pivot, slice; animations:
  frame count) and `tileset_asset` (terrain/stamp groups).

**Tests:** resolution for a multi-output atlas, a single-output asset, an
`output_name` override, an unresolvable resource; traversal rejected;
`list_parts()` of a loaded atlas and tileset fixture.

## Step 3: `AgentInfoComponent` and layer/scene fields

**Goal:** scene-side metadata exists, saves, clones and reaches prefabs
(DESIGN 5.1, 5.2).

**Deliverables:**
- `src/scene/agent_info_component.hpp/.cpp`: fields per DESIGN 5.1 with
  `Description`, `Multiline` and `Enum` attributes, `tags()` helper, script
  alias `agent_info`, registered with `_rkey` in `genie_registry`.
- `layer` and `scene`: `description`, `tags`, `notes` fields (`_rkey`,
  `Description`, `Multiline`), scriptable like their siblings.

**Tests:** save/load round trip of all three; an old scene file loads with
empty defaults; `clone_ptr()` keeps the component; a prefab with the component
instantiates and a per-instance `description` override survives sync and
revert; the component appears in the Create menu and in `describe_class`.

## Step 4: `metadata_manager` and project info

**Goal:** one server-side owner for reads, search and tag vocabulary
(DESIGN 6.1, 6.5, 4.3).

**Deliverables:**
- `src/metadata/metadata_manager.hpp/.cpp`: session singleton
  `"__GenieMetadataManager"` attached in `context::attach_managers()` and
  special-cased in `genie::server::on_create_object()`; bison methods
  `get_asset_info`, `set_asset_info`, `search`, `list_tags`,
  `get_project_info` (JSON strings). `bison::synchronized` cache keyed by path
  and mtime; stat-walk of `*.info`/`.meta` per query.
- Search: tokenizer, additive scoring, `tags`/`any_tags`/`not_tags` with
  prefix match, `kinds`, `scene`, `limit`/`truncated`, `described` flag,
  baseline text for undescribed assets (path, image and animation names).
  Object search through `scene::for_each_component()`; matches the union of
  `AgentInfoComponent` tags and `object::"tags"`.
- `project`: optional `"info"` and `"guide"` keys (validated, `guide` read up
  to 16 KiB); config documented in `docs/building.md` only if a key is added.

**Tests:** ranking and tie-break determinism; tag filters; undescribed assets
found by name; external edit of an `.info` seen by the next search; objects
across two scenes; manager methods callable through the C ABI test harness;
project manifest with and without the new keys.

## Step 5: editor commands and `agent_access` helper

**Goal:** undoable writes and the enforcement primitive (DESIGN 6.2, 6.4).

**Deliverables:**
- `src/editor/info_commands.hpp/.cpp`: `set_asset_info_command` (stores the
  previous sidecar bytes or its absence; undo restores or deletes; redo
  rewrites), description labels (`Describe "pirate.atlas"`, `Tag "Spawn1"
  +enemy`).
- `require_agent_editable(object)` in `src/mcp/tool_helpers`: walks ancestors
  for a `ReadOnly` `AgentInfoComponent`; returns the locking object for the
  hint.

**Tests:** undo/redo restores exact file bytes, including a command that
created the sidecar; history label text; helper on nested hierarchies and on
an object with no component.

## Step 6: MCP tools and enforcement

**Goal:** the agent surface (DESIGN 7).

**Deliverables:**
- `src/mcp/tools_metadata.cpp`: `get_project_context`, `get_info`,
  `set_info` (`target`/`targets`, `authored_by: ai`, atomic, one undo step,
  allowed in `batch`), `search_metadata`, `list_tags`.
- Existing tools: `get_object` `info`; `get_scene_hierarchy` `include_info`;
  `find_objects` `tag`/`role`/`has_info`; `list_assets` `tags`/`described` and
  `info`/folder info; `create_object` `info`; `create_scene`
  `description`/`tags`/`notes`; `get_editor_state` scene descriptions;
  `save_scene` seeds a missing `.scene` sidecar.
- `agent_access` enforcement in every tool listed in DESIGN 6.4, new error
  code `protected`, `initialize.instructions`/`genie://guide` text,
  `genie://project` resource.

**Tests (`src/mcp/tests`):** every mutating tool refused on a `ReadOnly`
subtree and inside `batch` aborts atomically; `set_info` cannot unlock;
`set_info` on assets, objects, layers, scenes and mixed `targets`; invalid
tags and wrong-target fields rejected with nothing changed; `undo` after each
restores scene and files; `list_assets described=false`; context coverage
counts.

## Step 7: image results and `get_asset_preview`

**Goal:** let the agent see an asset (DESIGN 7, D9).

**Deliverables:** `tool_registry` returns image content items next to text;
`get_asset_preview` (atlas thumbnails from `<atlas>.thumbnails/`, texture
downscale via the vendored stb, first frame for an animation, `width` capped
at 512, PNG).

**Tests:** preview of an atlas image, a texture and an animation; unknown
part gives `not_found` with valid names; size cap; response shape.

## Step 8: editor surfaces

**Goal:** humans can author and review the same data (DESIGN 8).

**Deliverables:** Hierarchy tooltip and the agent-lock glyph; Assets tile
tooltip, "Edit Info..." modal (executes `set_asset_info_command` with
`authored_by: human`) and tag filter; Inspector stamps `human` when a person
edits an AI-authored component.

**Tests:** the modal and filter through wish automation where the existing
editor tests do; command-level tests for the stamp.

## Step 9: demo content, docs, specs

**Deliverables:** `projects/demo` project `info`, folder info, `.info` for its
atlases, tilesets and prefabs, `AgentInfoComponent` on a few hub objects;
`docs/agent_metadata.md`; `docs/mcp.md` tool list and `protected` code;
`README.md` iteration line and docs row; notes in `22_mcp_server`,
`03_assets` and `04_scene_graph` designs; `spec/INDEX.md` status. An audit of
`asset_window.cpp` and `editor_command.cpp` for `.meta` move/delete paths
that must carry the `.info` (DESIGN 10), with tests for each found.

**Tests:** a demo-project test asserts the shipped sidecars parse and that
`search_metadata` finds the demo's pirate-themed (or equivalent) assets.

## Completion criteria

- All steps tagged; native and `wasm` builds green; all new and existing
  tests pass.
- An agent session against the demo project can: call `get_project_context`,
  find an atlas by description, preview and describe an undescribed asset,
  create an object with `info`, be refused on a `ReadOnly` object, and undo
  every change in one Ctrl+Z each.
- Editing a description never changes `genie_asset_processor` output or
  triggers a rebake.
- `DESIGN.md` updated for any deviation; `spec/INDEX.md` row says
  "Implemented".
