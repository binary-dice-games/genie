# 24_prefabs — implementation plan

Implements [DESIGN.md](DESIGN.md). Follow the steps in order; each ends
green (build plus the named tests) before the next starts. Update this plan
before diverging from it, and tag each step with its result when done.

## Step 1. Lossless field <-> JSON value codec

**Goal:** prefabs can serialize field values losslessly, without depending
on the MCP module.

**Revised before implementation:** the first draft moved `src/mcp/field_json`
into `genie_core`. That codec validates input for agents (ranges, tool
errors, asset loading) and writes lossy summaries (`"<object>"`,
`"<n bytes>"`), so it cannot round-trip a field. Prefabs get their own small
exact codec instead; `field_json` and `object_templates` stay as they are.

**Deliverables:**
- `src/scene/field_codec.*`: `field_to_value(const field&) -> json` and
  `value_to_field(const json&, const field* proto) -> field`. Plain JSON for
  bool, int, float, string, key (registered name or `"#hex"`), float and int
  arrays; `{"$bison": "<base64>"}` (bison's buffer serializer) for every other
  type, including nested `dynamic_ptr` values.
- bison's vendored `nlohmann_json` included from `genie_core`.

**Tests:** every scalar/array type round-trips exactly; a nested
`dynamic_ptr` field and a byte vector round-trip through `$bison`; an
unregistered key round-trips through `"#hex"`; a JSON number read for an int
or float prototype keeps the prototype's type.

**Result:** done. `genie_prefab_codec_tests` (field codec cases).

## Step 2. `"prefab_node"`, `PrefabInstanceComponent`, `prefab_codec`

**Goal:** an object subtree converts to and from the `.prefab` JSON format.

**Deliverables:**
- `object::"prefab_node"` (`key_t`, default 0, `Hidden`, `ScriptReadOnly`).
- `PrefabInstanceComponent` (`src/scene/prefab_instance_component.*`) with
  the fields of DESIGN section 3, override-record helpers (add, remove,
  find, path compare), registered in `"genie"`.
- `src/scene/prefab_codec.*`: `to_prefab_json(const object&)` and
  `from_prefab_json(text, ctx)` (deterministic output, unknown
  classes/fields skipped with a warning, ids never written).

**Tests:** subtree with nested children and several components round-trips
to an equal tree (ignoring `"id"`); output is byte-identical across two
writes; unknown class and unknown field are skipped and logged; malformed
JSON fails with `std::runtime_error`.

**Result:** done. `genie_prefab_codec_tests` (codec, records).

## Step 3. `prefab_asset` and `asset_manager::load_sync`

**Goal:** prefabs load as assets, synchronously when needed.

**Deliverables:**
- `prefab_asset` (`"PrefabAsset"`): `"path"`, read-only `"revision"`
  (content hash), parsed tree in a mutex-guarded C++ member, bison method
  `root()`.
- `asset_manager::load_sync(path, class)` (C++ and bison method), with the
  in-flight behavior of DESIGN D7.
- Asset window: `.prefab` type icon.

**Tests:** `load` then `find` returns the same instance; `load_sync` on an
uncached path returns a `loaded` asset; `load_sync` while an async load is
in flight returns a loaded asset and the async completion leaves it
loaded; revision changes when the file content changes; sandbox escape
path is rejected.

**Result:** done. `genie_assets_tests` (4 new cases).

## Step 4. `prefab_manager`: instantiate, create, unpack

**Goal:** single-level prefabs usable from C++, RMI and the C ABI.

**Deliverables:**
- `src/server/prefab_manager.*` (`"__GeniePrefabManager"`), attached in
  `context::attach_managers()` and special-cased like other managers.
- Bison methods `instantiate`, `create_from_object` (non-variant case),
  `unpack`, `find_instances`, `overrides` (DESIGN section 5.2).
- `expand()` without nesting yet (deep copy of the parsed tree).

**Tests:** instantiate twice gives two subtrees with distinct, unique ids
and equal content, root name/position applied; `create_from_object` writes
a file that loads back equal and links the source object; `create` on a
non-root instance node fails; unpack removes the link and keeps values;
an RMI round-trip test through `genie::client` instantiates by path and
gets an object proxy; a Python `Session` test reaches the manager.

**Result:** done. `genie_prefab_manager_tests`; `make_instance()` added for scripts (step 10).

## Step 5. Overrides, sync, revert, apply (single level)

**Goal:** linked instances follow their prefab except where overridden.

**Deliverables:**
- Override recording API on `prefab_manager` (used by step 7's hooks),
  node paths (DESIGN section 6.1), implicit root overrides (6.2).
- In-place `sync()` (6.5), `revert`, `apply` (6.4, single level),
  `sync_scene`; `scene_manager.load` calls `sync_scene`.
- Propagation to all loaded instances after apply and after a prefab
  reload (asset rebuild path).

**Tests:** prefab field change reaches a non-overridden instance and
skips an overridden one; added component survives sync; removed component
stays removed; added child survives, and is reparented to the nearest
surviving ancestor when its prefab parent disappears; new prefab node
appears with a fresh id; matched objects keep pointer identity and id
across sync; revert restores the prefab value; apply writes the file,
clears the records and updates a second instance; a scene saved with a
stale instance is up to date after load; a missing prefab leaves the
saved instance intact with a warning; root position is never synced.

**Result:** done. `genie_prefab_manager_tests`.

## Step 6. Nested prefabs

**Goal:** prefabs can contain prefab instances.

**Revised:** variants are deferred (DESIGN D11); creating a prefab from an
instance root makes an independent original. The expand cache is deferred
too (D12).

**Deliverables:**
- Recursive `expand()` with cycle and depth checks (DESIGN section 9).
- Ownership through `"synced_nodes"` and paths through nested roots;
  apply of a record inside a nested instance becomes a nested override in
  the outer prefab (6.1, 6.3, 6.4).
- `create_from_object` on an instance root unpacks it first.

**Tests:** inner prefab change reaches an outer instance; outer prefab's
override of an inner value wins over the inner prefab; a scene override
on an inner node wins over both and is recorded on the outermost
instance; apply of that override writes a nested override into the outer
file and leaves the inner file untouched; direct and indirect cycles fail with an error naming the cycle; an object
added by the outer prefab under a nested instance survives an inner-prefab
change.

**Result:** done. `genie_prefab_manager_tests` (`NestedPrefabTest`).

## Step 7. Editor commands and override tracking

**Goal:** every editor prefab action is undoable and edits record overrides.

**Deliverables:**
- `src/editor/prefab_commands.*`: the five commands of DESIGN section 7.2.
- Tracking hooks in `set_field_command`, `call_method_command` (touched
  fields list, filled for the `PoseComponent` setters),
  `add_component_command`, `remove_component_command`; refusal in
  `remove_object_command`/`reparent_object_command` for non-root prefab
  nodes; no tracking in play mode or for prefab-mode content.

**Tests:** set field then undo adds then removes the record; undo of a
field edit that was already overridden keeps the record; gizmo-style
`call_method_command` records `position`; delete/reparent of a prefab node
is refused and leaves the scene unchanged; each prefab command's undo
restores the exact previous file bytes and scene state; one group per
command.

**Result:** done. `genie_editor_prefab_commands_tests`. Touched fields come from `set_<field>` method names (DESIGN 7.1).

## Step 8. Editor UI

**Goal:** prefabs are usable from the editor without code.

**Deliverables:**
- Assets: drag `.prefab` to Scene view/Hierarchy instantiates; drag a
  Hierarchy row to the Assets panel creates a prefab.
- Hierarchy: prefab tint/icon, added-object badge, context menu entries.
- Inspector: prefab bar on instance roots; override markers and per-field
  and per-component Revert/Apply. **Before this sub-step, propose the
  required `wish::object_inspector` hook to the user (DESIGN section 10)
  and implement it only once approved.**
- Create menu "Prefabs" category and the `"prefab"` template key.

**Tests:** editor window tests drive each action through the widget tree
(drag payload, context menu clicks) and check scene state; Inspector
shows a marker exactly on overridden fields; an automation screenshot
check of the Hierarchy/Inspector on `sdl3_gpu` or `web_deferred`
(CLAUDE.md "Automation").

**Result:** done. The `wish::object_inspector` hook was proposed, approved and added (wish `26cac75`, branch `claude/inspector-field-decorator`; wish tests in `test_object_inspector`); the Inspector marks overridden fields with per-field Revert / Apply to Prefab. `.prefab` drops land on the Hierarchy scene root (DESIGN section 11). `genie_editor_prefab_ui_tests`; no automation screenshot was taken.

## Step 9. Prefab edit mode

**Goal:** edit a prefab's content in isolation.

**Deliverables:**
- Open (double-click, Hierarchy "Open Prefab", Inspector "Open") loads
  `expand(P)` into an isolated `"Prefab: <path>"` scene; breadcrumb bar
  with Save/Close in the EditorShell; history cleared on enter and exit.
- Save writes the file (new nodes get `"prefab_node"`s), refuses cycles,
  syncs every loaded instance.

**Tests:** open, edit, save changes the file and updates an instance in
another scene; close without save leaves the file untouched; new object
added in edit mode appears in instances; save refused while playing.

**Result:** done, driven from the File menu (Save Prefab / Close Prefab) rather than a breadcrumb bar. `genie_editor_prefab_ui_tests`.

## Step 10. Scripts, MCP, docs

**Goal:** the remaining surfaces and user documentation.

**Deliverables:**
- `genie.scene.instantiate(...)` in `genie_module.py` and the runtime;
  `docs/scripting.md` table row.
- MCP tools of DESIGN section 5.3 and the `get_object` prefab report;
  `docs/mcp.md` update.
- `docs/prefabs.md` (format, workflow, overrides, nesting, API); row in
  README's "Further Documentation"; README concept summary line.
- Mark `spec/INDEX.md` row Implemented; record deviations in DESIGN.

**Tests:** script instantiates a prefab in play mode and the instance is
linked; `clone()` of an instance stays linked; MCP tool tests for each
new tool including undo of the group; wasm build compiles and the
prefab unit tests pass under the wasm test runner.

**Result:** done except the wasm run (not built in this environment). `genie_scripting_tests`, `genie_mcp_tests`.

## Completion criteria

- All step tests pass on Linux; MSVC/MSYS2 build compiles; wasm build
  passes its prefab tests.
- A prefab created in the editor, instantiated three times, overridden on
  one instance and changed in prefab edit mode updates the other two and
  keeps the override, verified end to end through automation.
- Scenes with instances save, load (including with a stale or missing
  prefab) and enter/exit play mode correctly.
- DESIGN.md, `spec/INDEX.md`, `docs/prefabs.md` and README describe the
  built behavior.

**Status at completion:** Linux build and every test pass (full `ctest`).
Not verified here: the MSVC/MSYS2 and wasm builds, and an end-to-end run
of the real app through automation (the editor flows are covered by the
window tests in `genie_editor_prefab_ui_tests` instead).

