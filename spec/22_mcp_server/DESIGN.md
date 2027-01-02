# 22_mcp_server — MCP server for AI-agent control of the editor

## 1. Purpose and scope

An in-process [Model Context Protocol](https://modelcontextprotocol.io) (MCP)
server inside `genie::server`, so an AI agent (Claude Code, Claude Desktop,
any MCP client) can **inspect** the running editor's state and **act** on it
in response to a user request such as "add a scene using the pirate level
assets with 10 enemies". Every action an agent takes is an `editor_command`
on the editor's own undo/redo stack ([../09_editor/DESIGN.md](../09_editor/DESIGN.md)
section 2), so the user sees the result live in the Viewport/Hierarchy/Inspector
and can Ctrl+Z it like any manual edit.

Owns (new): `src/mcp/` (protocol, transport, tools, JSON<->field bridge),
`docs/mcp.md`. Changes: `src/editor/editor_command.*` (new commands, group
command), `src/editor/editor_manager.*` (group API, revision counter,
active scene), `src/server/genie_server.*` (starts/stops the service),
`app/main.cpp` (flags).

Does NOT do: author or import new asset files (it works with assets already
under the session `resource_dir`; baking stays the build-time pipeline of
[../13_asset_toolchains/DESIGN.md](../13_asset_toolchains/DESIGN.md)); drive
UI widgets by pixel/dot-path (that is wish's automation module, a different
tool for testing, not for editing); run arbitrary scripts, shell commands or
file access; expose multiple concurrent sessions; remote/internet access
(localhost by default, no TLS).

## 2. Design goals

1. **Everything mutating is undoable.** No tool changes scene or asset state
   except through `editor_manager::execute()`. One tool call (or one
   `batch`) is exactly one undo step.
2. **Reflection-driven, not per-class.** Tools are generic over the bison
   class registry (`describe_class`, `set_fields`, `add_component`), so a new
   component or field is agent-visible with no MCP code, matching how the
   Inspector works. No component name is hardcoded in `src/mcp/`.
3. **The agent sees what the user sees.** It operates on the live editor
   session (same scene, same selection, same undo stack), never on a copy.
4. **Safe by construction.** Localhost-only, optional bearer token, Origin
   check, sandboxed asset paths, no arbitrary-method calls, edits refused
   during play mode.
5. **Cheap for the agent.** Compact, bounded responses (depth/limit/
   truncation flags), inline creation of fully-configured objects, bulk ops
   (`duplicate_object copies=N`, `batch`), errors that name valid
   alternatives.
6. **Testable without a socket.** Protocol handling is a pure
   `request JSON -> response JSON` function; HTTP is a thin shell around it.

## 3. Architecture

```
 MCP client (agent) --HTTP POST /mcp (JSON-RPC 2.0)--> civetweb thread
                                                         |
                                  mcp_service::handle(json) -> tool lookup
                                                         |
                       acquire session lock (read for queries, write for edits)
                                                         |
              tool handler: reads genie::context / builds editor_command(s)
                                                         |
                  editor_manager::execute(ctx, cmd)   -> undo stack
                                                         |
              release lock;  event_manager::send() already enqueued;
              the 16 ms editor event pump refreshes Hierarchy/Inspector
```

Components (all `src/mcp/`):

- **`mcp_service`** — owned by `genie::server`; started in `start()` when
  `--mcp_port` is non-zero, stopped first in `stop()`. Holds the tool
  registry and the target-session policy. Session-agnostic JSON-RPC
  dispatcher: `initialize`, `ping`, `tools/list`, `tools/call`,
  `resources/list`, `resources/read`, `prompts/list` (empty).
- **HTTP transport** (`mcp_http.cpp`) — Streamable HTTP, single endpoint
  `POST /mcp`, on civetweb's C API directly (the `civetweb-c-library` target
  wish already builds, except on Android/Emscripten, where the transport is
  compiled out). wish's `civetweb_server` wrapper cannot host a custom route,
  and using the C API needed no wish change. Responds with
  `application/json` (no SSE in v1; `GET /mcp` returns 405, which the spec
  permits). Validates `Origin` (reject non-localhost: DNS-rebinding
  guard), optional `Authorization: Bearer <token>`.
- **`mcp_stdio_transport`** (not implemented; see PLAN step 7) — `--mcp_stdio`, for clients that
  launch genie as a subprocess. stdout carries only protocol frames; engine
  logging already goes to stderr.
- **`tool_registry`** — name -> {JSON input schema, annotations
  (readOnly/destructive/idempotent hints), handler}. Handlers are plain
  functions `json (tool_context&, const json& args)`.
- **`field_json`** — the dynamic<->JSON bridge (section 5.3), shared by all
  tools; reuses the attribute reading `object_inspector` already does
  (`DisplayName`, `Description`, `Range`, `Enum`, `Hidden`, `DropTarget`,
  `ColorField`).
- **`command_group`** (in `src/editor/`) — RAII helper over
  `editor_manager::begin_group/end_group/abort_group`.

JSON uses `nlohmann::json` (vendored in bison's `extern/json`, already in
the build tree); it is not used for bison objects themselves, only for the
protocol and tool payloads.

### Which session

wish sessions have separate `genie::context`s; a second connection would get
its own empty context, so an external MCP process could never see the
editor's scene. That is why the service lives in the server process and
attaches to an existing session: the one whose `editor_manager` has an
EditorShell attached (`editor_manager::mark_ui_attached()`, called by the
shell's init), else the oldest session. `get_editor_state` reports the
session id. Multi-session targeting is out of scope.

### Threading and locking

A tool call runs on a civetweb worker thread and takes the target session's
**write lock** for its whole duration (a whole `batch` included), as
`pump_editor_events()` does. Query tools take the write lock too: bison's
`findField()` caches inherited defaults on first read, so concurrent
"readers" (the render loop holds the read lock) would race. Widget events and render both run under that lock, so a human
click can never interleave inside a group. Rules:

- Never call `event_manager::dispatch()` from a tool (enqueue only; the pump
  delivers after the lock is released), same reasoning as
  [../09_editor/DESIGN.md](../09_editor/DESIGN.md) section 2.
- Never create wish `ui_element`s from a tool: UI refresh is the pump's job.
- All mutating calls additionally serialize on one `mcp_service` mutex so
  two agent connections cannot interleave groups.
- A tool must not hold the lock while waiting on anything external; the
  render thread needs the same lock.

## 4. Key abstractions (additions to the editor)

| Item | Role and invariants |
|---|---|
| `group_command` | An `editor_command` holding an ordered list of child commands; `redo` runs them in order, `undo` in reverse. `description()` is the agent-supplied label. |
| `editor_manager::begin_group(label)` / `end_group()` / `abort_group(ctx)` | While a group is open `execute()` runs each command immediately (so later steps can use ids created earlier) and appends it to the group instead of the undo stack. `end_group` pushes one `group_command`, clears redo. `abort_group` undoes the collected commands in reverse and discards them (atomic batch). Only one group open at a time; caller holds the session write lock for its whole life. Empty group pushes nothing. |
| `editor_manager::revision()` | Monotonic counter bumped by every `execute/undo/redo`. Tools accept optional `expected_revision`; mismatch -> `stale_state` error (optimistic concurrency against concurrent human edits). |
| `editor_manager::active_scene()` / `set_active_scene()` | The scene tools default to. Transient, not undoable. `editor_shell` sets it on init and `retarget_scene()`, and `refresh_chrome()` follows it: when it names another loaded scene the Scene view and panels retarget to it, and when the shown scene was unloaded (e.g. undoing `create_scene`) the shell moves to a loaded one. |
| `editor_manager::mark_ui_attached()` | Set by the shell on init. MCP targets the session with a UI attached, and the play-mode edit refusal only applies to such sessions (a headless session simulates continuously). |
| `editor_manager::undo_depth()` / `undo_descriptions()` | History inspection for `get_editor_state` and `get_undo_history`. |
| `create_scene_command` | Creates an empty `scene` (with named layers) registered in `scene_manager`; undo unloads it. Needed because scene creation had no command. |
| `"AI: "` label | `tool_registry::invoke()` opens every edit tool's group labelled `"AI: <label>"`, so Edit > Undo reads "Undo AI: Add 10 enemies" (no per-command flag was needed). |
| `set_field_command` dirty marking | A raw field write now also marks the object dirty in its layer's quad-tree, so `set_fields` on a pose's `position` moves the object for picking and culling (previously only the `PoseComponent` setters did). |

Existing commands (create/remove/duplicate/reparent object, add/remove
component, set_field, set_asset_field, call_method) are
reused unchanged. `call_method_command` is only reachable through dedicated
tools that supply a correct inverse (`set_transform`); there is no generic
"call any method" tool (it cannot be undone safely).

## 5. Public API contract (MCP tools)

### 5.1 Conventions

- **Object address:** `{"scene": "name", "id": 123}`; `scene` defaults to the
  active scene (in a game the running one) and may be omitted; a bare integer means an id in that
  scene. The stable object `"id"` is canonical
  ([../09_editor/DESIGN.md](../09_editor/DESIGN.md) section 1). Responses
  always give `id` plus a readable `path` ("Layer/Parent/Child").
- **Classes** are named by registered key (`"PoseComponent"`) or by
  `DisplayName`; responses give both.
- **Results** are JSON in a single text content item (and
  `structuredContent` where the client supports it). **Errors** are tool
  results with `isError: true` and `{code, message, hint}`; codes:
  `not_found`, `invalid_argument`, `unknown_field` (hint lists the nearest
  valid keys), `out_of_range`, `wrong_state` (e.g. editing during play),
  `stale_state`, `not_supported`, `internal`. Protocol-level problems use
  JSON-RPC errors.
- Every mutating result includes `revision`, `undo_label` (what Ctrl+Z will
  now undo) and the ids it created.
- Query results are bounded: `limit` (default 200) and `depth` parameters;
  `truncated: true` when cut.

### 5.2 Tools

Read-only (annotation `readOnlyHint`):

| Tool | Arguments | Returns |
|---|---|---|
| `get_editor_state` | — | session id, play state, active scene, loaded scenes, selection, `revision`, undo/redo labels and depths, build capabilities |
| `get_scene_hierarchy` | `scene?`, `root?`, `depth?`, `limit?`, `include_components?` | Tree of layers/objects: id, name, class, children, component class names, `visible` when hidden; optionally each object's world position |
| `get_object` | `object` | Class, own fields, every component with all field values, children ids, parent, layer, `visible` and `visible_in_tree`; `panel_open` for a menu panel |
| `find_objects` | `scene?`, `name?` (substring), `class?`, `component?`, `limit?` | Matching objects (id, path, class) |
| `list_classes` | `kind`: `object`/`component`/`asset`, `category?` | Registered classes: key, display name, category, description |
| `describe_class` | `class` | Fields with type, default, description, range, enum values, asset-ref hints; methods exposed to tools. The agent's schema source |
| `list_assets` | `folder?`, `type?` (`texture`/`atlas`/`sound`/`font`/`shader`/`video`), `search?`, `limit?` | Entries under `resource_dir`: path, type; an atlas lists its images and animation names; a texture its size |
| `get_asset` | `path`, `class` | The asset's fields (e.g. atlas images, a tileset's groups and tiles), loading it synchronously if nothing uses it yet |
| `get_undo_history` | `limit?` | Descriptions of undo and redo stacks, marking `AI:` entries |
| `get_log` | `min_level?`, `component?`, `limit?` | Recent engine log entries (`src/logging/genie_log.hpp`), to see why an asset failed to load |
| `get_screenshot` | `target?` (`editor`/`scene`/`game`), `max_size?`, `delay_ms?` | PNG of the window or of one view, with the world rectangle a view shows (section 5.3a) |
| `send_input` | `events`, `target?`, `max_size?`, `keep_held?` | Mouse, keyboard, text, gamepad, touch and action events played into the window (section 5.3c) |
| `send_action` | `action`, `pressed?`/`value?`/`x?`,`y?`/gesture fields, `hold_ms?`, `hold?`, `release?` | Fires an input action of the running game |
| `list_input_actions` | — | Loaded actions, their kind, controls, map state and value |

Mutating (each = one undo step; all require edit mode, accept
`expected_revision?` and `label?`):

| Tool | Arguments | Notes |
|---|---|---|
| `create_scene` | `name`, `layers?` (default one "Default") | `create_scene_command`; becomes active when `activate` is true |
| `create_object` | `scene?`, `layer`, `parent?`, `name`, `class?`, `transform?` ({position, rotation, scale}), `components?` ([{class, fields}]), `fields?`, `select?` | One call yields a fully configured object: create + add components + set fields, grouped |
| `set_fields` | `object`, `component?`, `fields` ({key or path: value}) | One `set_field_command` per field, grouped; validates against Range/Enum |
| `set_transform` | `object`, `position?`, `rotation?`, `scale?`, `space?` (`local`/`world`) | Goes through `call_method_command` on `PoseComponent` setters (they dirty the layer quad-tree; raw field writes do not) |
| `set_asset_fields` | `asset`, `class`, `fields` | `set_asset_field_command` per field |
| `add_component` / `remove_component` | `object`, `class` (+`fields?` on add) | |
| `duplicate_object` | `object`, `copies?` (default 1), `offset?` ([dx, dy], applied cumulatively), `name_pattern?` | One group; the bulk path for "10 enemies" |
| `reparent_object` | `object`, `new_parent?` or `layer?` | Rejects self/descendant parents like the Hierarchy window |
| `delete_objects` | `objects` | Skips objects whose ancestor is also listed (same rule as Hierarchy removal); `destructiveHint` |
| `batch` | `operations`: [{tool, arguments}], `label` | All operations as one group, atomic: on failure at index *i* the group is aborted and `failed_index` reported. Later operations may reference earlier results as `"$0.id"`, `"$1.ids[2]"` |
| `undo` / `redo` | `count?` (default 1, max 20) | Operates on the shared stack, so it can undo a human edit; returns the labels reverted |

`show_panel` (`panel`) shows a panel and focuses its tab through
`editor_manager::request_panel()`: a screenshot can only see a tab in front,
and play mode leaves the Game tab behind the Scene tab.

`set_scene_view` (`frame` | `center`/`zoom`) moves the Scene camera the same
way (`editor_manager::request_view()`, applied by the editor shell, which
knows the view's size), so a screenshot can look anywhere.

Non-undoable, editor-state only (not scene mutations, like selection in
[../09_editor/DESIGN.md](../09_editor/DESIGN.md) section 2): `select_objects`
(`objects`, `mode`: replace/add/clear), `frame_selection`, `set_active_scene`,
`set_play_state` (`play`/`pause`/`step`/`stop`).

Scene lifecycle that replaces the live tree, `load_scene`, `unload_scene`,
`save_scene` (`name`, `path?`), is **not undoable** and matches the File
menu: load/unload call `editor_manager::clear_history()`; the tool
descriptions say so, and `unload_scene`/`load_scene` carry `destructiveHint`.

### 5.3a Screenshots

The renderer hands out finished frames
([../07_rendering/DESIGN.md](../07_rendering/DESIGN.md) "Frame capture"), so
the tool needs no `WISH_ENABLE_AUTOMATION` and sees exactly what the user
sees, overlays and panels included. A view is a crop of the same frame: the
Viewport records where it drew, so a hidden tab yields `not_found` instead of
stale pixels. `genie::server` puts `screen_capture_hooks` in each session's
context.

A frame only completes once the render loop can take the session lock, so the
handler may not wait for it. It sets `tool_context::after_unlock`, which
`mcp_service` runs after releasing the lock and the call mutex; such tools set
`tool_def::waits` and are refused inside `batch`.

### 5.3b Layers, scripts and project info

All are edit tools (one undo step, refused in play mode).

- `set_scene` (`scene?`, `fields`) reuses `set_scene_field_command` for the
  fields the Inspector's scene section shows; hidden ones (`layers`) are refused.
- `set_layer` (`layer`, `name?`, `index?`, `fields?`) reuses the Hierarchy and
  Inspector layer commands. `index` counts ordinary layers only. `locked` is
  not settable: it is the user's protection, and locked layers are refused.
- `create_layer` (`name`, `index?`, `fields?`, `info?`) and `delete_layer`
  (`layer`, `with_objects?`) take the same `index` and `fields`. A used name is
  refused, not made unique as in the editor: the caller goes on addressing the
  layer by the name it gave. Deleting needs `with_objects` when there are any,
  so a wrong name cannot take a level away, and a scene keeps its last layer.
- A layer is looked up by the name it shows, then by its key: a renamed layer
  keeps its key, and a new layer may have the old name.
- `read_script`, `write_script`, `attach_script`, `get_script_status`.
  `write_script` compiles the source first (`check_script_source`), so a
  broken script never reaches the project; then `write_files_command` writes
  the source and its `.meta`, rebakes and reloads it. `get_script_status` is
  `script_runtime::status()`, empty outside play mode.
- `set_project_info` writes `genie.project`'s `info` (key order kept) and the
  guide, through the same command, so undo restores the exact bytes. A guide
  longer than the 16 KiB `get_project_context` returns, or a `GUIDE.md` the
  manifest does not name, is never overwritten.
- `edit_world` runs the World panel's `edit_world_command`, so an agent's
  layout and the user's share one history and one set of placement rules. A
  scene whose bounds are unknown (no preview, not loaded) is refused with
  `wrong_state` and its preview requested, rather than placed with a guessed
  size. `create_world` is an editor tool, not undoable, like New World.
  `get_world` derives `neighbours` and `overlaps` so an agent can check that
  the player can walk between scenes without doing the geometry.

### 5.3c Input

- `send_input` plays mouse, keyboard, text, gamepad and touch events into the window,
  so an agent uses the editor or the running game like a person; `send_action`
  sets an input action of the project's `.inputmap` files whatever its
  bindings; `list_input_actions` shows the loaded ones. How input is injected:
  `spec/12_input/DESIGN.md`, "Injected input".
- The renderer owns the `input_injector` and `genie::server` puts it in the
  session's context, so it needs neither `WISH_ENABLE_AUTOMATION` nor a window
  with the system's focus, and works in `--mode=game` as in the editor.
- Pointer positions are pixels of the `get_screenshot` image with the same
  `target` and `max_size`: the agent points at what it saw. They are resolved
  against a fresh frame before the first step, so a call whose view is hidden
  or whose position is outside plays nothing.
- One step a frame, and the call waits (`after_unlock`) until the last was
  drawn: a screenshot after it shows the result. Keys still down at the end
  are released unless `keep_held`; `send_action` releases after `hold_ms`. A
  window that stops drawing cancels the rest and releases everything.
- Actions need the game running and their map enabled; otherwise the tools
  refuse with `wrong_state` instead of letting the input vanish.
- All are `editor` tools: input is not an undo step, though what it does in
  the editor is.

### 5.3 JSON <-> field value mapping (`field_json`)

| bison field | JSON |
|---|---|
| bool / int / float / string | same |
| `key_t` field | string name (hashed) or integer |
| enum-tagged (`Enum` attribute) | enum label string (case-insensitive) or integer |
| vector-typed (`position`, `scale`, `size`, ...) | array `[x, y]` |
| `ColorField` | `[r, g, b, a]` floats 0..1, or `"#RRGGBB[AA]"` |
| `dynamic_ptr` with `DropTarget` (asset reference) | asset path string, e.g. `"textures/pirates/ship.atlas#hull"`; resolved via `asset_manager->load()` exactly as an Inspector drop (same code path, so the result is the same `dynamic_ptr`) |
| `std::vector<T>` / curve fields | JSON arrays; `ParticleCurve` as array of `[t, v]` |
| `dynamic_ptr` with `NestedData` (`src/scene/nested_data.hpp`: script slots, post effects, shader parameters, UI options) | array or object, described as `list`/`dict`. `"<field>.<entry>..."` names one value inside: the tool stores a changed copy of the whole field, so it stays one undoable `set_field_command`. Without a prototype the present value's type decides, else the JSON's; key values are `{"object": id}` or `{"key": name}` |
| other nested `dynamic_ptr` (tilemap chunks, child collections) | `"<object>"`; not writable |
| `"<field>_binding"` (spec 44 section 8.2; no prototype declares these) | the binding's text, checked with `parse_ui_binding()`; shown by `get_object` when set |
| `Hidden` fields | omitted from `describe_class`/`get_object` unless `include_hidden`, except references and `NestedData`; writable by name |

Writes validate `Range` (reject, never clamp silently) and unknown keys
(`unknown_field` with suggestions). Reads emit the same shapes so a value
can be round-tripped.

### 5.4 Resources and instructions

- `initialize` returns `instructions` text: how to work in genie (layers and
  depth ordering, world units, atlas image references, "describe a class
  before setting its fields", "use `batch`/inline `components` rather than
  many calls", that all changes are undoable).
- Resources (read-only mirrors, `resources/list` + `resources/read`):
  `genie://guide` (the same longer guide), `genie://classes` (all classes,
  compact), `genie://scene/{name}` (hierarchy). No subscriptions in v1.

### 5.5 Configuration

| Flag / `genie.json` key | Default | Meaning |
|---|---|---|
| `--mcp_port` / `mcp.port` | 0 (off) | HTTP port |
| `--mcp_bind` / `mcp.bind` | `127.0.0.1` | Bind address |
| `--mcp_token` / `mcp.token` | empty | If set, bearer token required |
| `--mcp_stdio` | off | stdio transport (later step) |
| `mcp.allow_play_edits` | false | Permit mutating tools while playing |

Client setup example (Claude Code): `claude mcp add --transport http genie
http://127.0.0.1:8765/mcp` — documented in `docs/mcp.md`.

### Name recovery

A bison key is a one-way hash; the registry can only name it if it was
registered with `_rkey`/`register_key_name`. genie's field, method and class
registrations (`addField`/`addMethod`/`addClass`'s first argument) therefore
use `"name"_rkey` (identical hash, plus a registry entry) so `describe_class`
and `get_object` can print real names. Scene and layer names that
arrive over RMI are registered by `key_param()`, and by `create_scene_command`.
New registrations must use `_rkey` for the same reason.

## 6. Example: "add a scene using the pirate level assets with 10 enemies"

1. `list_assets {search:"pirate"}` -> atlases/animations found.
2. `list_classes {kind:"component"}`, `describe_class` for the components
   an enemy needs (pose, mesh, animated sprite, rigidbody...).
3. `batch {label:"Pirate level with 10 enemies", operations:[ create_scene,
   create_object (ground/background, mesh `"image"` from the atlas),
   create_object (one enemy, inline components), duplicate_object
   {object:"$3.id", copies:9, offset:[120,0]} ]}`.
4. `set_active_scene`, `get_screenshot` (if available) to verify, then reply
   to the user. One Ctrl+Z removes the whole thing.

## 7. Design decisions

- **In-process service, not an external bridge process.** An external MCP
  server speaking genie's RMI would get its own session/context, not the
  editor's; and `editor_manager` is deliberately not bison-exposed
  ([../09_editor/DESIGN.md](../09_editor/DESIGN.md)). Rejected: a Python shim
  over the C ABI (same session problem). The in-process service reuses the
  exact lock discipline `pump_editor_events()` established.
- **Generic reflection tools over one tool per component.** A per-class tool
  set would need MCP edits for each new component and would blow up the tool
  list (agents degrade with hundreds of tools). Cost: the agent must
  `describe_class` first; mitigated by `instructions` and good errors.
- **Group, not many separate undo entries.** An agent action is one user
  intent; N entries would force N Ctrl+Z presses. The group API runs
  commands eagerly (needed for id chaining) rather than building a list
  up-front, which is why it needs begin/end/abort and the write lock held.
- **Atomic batches.** A half-built level after a failed call is worse than
  none; abort undoes in reverse and leaves the stack untouched.
- **Shared undo stack, `AI:` labels.** Agent and human share one history
  (they edit one document); labels make the origin visible. A separate agent
  stack would make the Viewport and undo inconsistent.
- **Refuse edits during play.** Play restores the snapshot on stop and drops
  history recorded while playing ([../21_editor_ux/DESIGN.md](../21_editor_ux/DESIGN.md)
  section 11), so agent edits would silently vanish. `wrong_state` error tells the
  agent to stop play first (or `set_play_state stop`).
- **No generic method call and no raw file/shell access.** Methods have no
  automatic inverse, and the surface should stay auditable.
- **JSON responses only, no SSE, in v1.** Every tool is request/response;
  server push (selection or scene-changed notifications) is deferred.
- **Stable-id addressing** over positional paths, for the same reparenting
  reason as the editor.

## 8. Constraints and invariants

- No scene/asset mutation outside `editor_manager::execute()`; a test greps
  tool handlers' effects by diffing the scene before/after `undo`.
- `undo` after any mutating tool restores the exact prior scene (compare
  serialized scene); `redo` reproduces ids (commands cache their created
  objects, as the existing ones do).
- Tool code holds the session lock only for the handler; no network I/O or
  sleeping while holding it.
- Handlers catch all exceptions and return `internal` errors; nothing
  propagates into civetweb's thread. Asset paths are normalized and must stay
  under `resource_dir` (same sandbox as `asset_window`).
- The service never changes rendering; a screenshot is a readback of the
  frame the user sees.
- Platforms: Linux, MSYS2, MSVC. The HTTP transport is compiled out under
  Emscripten/Android (no listening sockets); the C ABI/host library does not
  start it.
- All `bison::synchronized<T>` members added to `editor_manager` are
  explicitly initialized (see the gotcha in the editor design).
- MCP calls are logged to the Log panel (component `"mcp"`); the shell status
  bar shows a connected-agent indicator (name from `initialize.clientInfo`).

## 9. Integration boundaries

- Depends on: [../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md),
  [../05_server/DESIGN.md](../05_server/DESIGN.md) (server start/stop,
  `session_contexts()`, event pump), [../09_editor/DESIGN.md](../09_editor/DESIGN.md)
  (commands, `editor_manager`), [../03_assets/DESIGN.md](../03_assets/DESIGN.md),
  [../04_scene_graph/DESIGN.md](../04_scene_graph/DESIGN.md),
  [../21_editor_ux/DESIGN.md](../21_editor_ux/DESIGN.md) (play mode, shell).
- wish: uses the `civetweb-c-library` target directly; **no wish change was
  needed**. bison: none; `nlohmann_json` is consumed from bison's
  `extern/json` include directory.
- Depended on by: nothing. `09_editor/DESIGN.md` gains short notes on the
  group API, revision and the new commands when implemented.

## 10. Known limitations / deferred

- Not implemented yet: the stdio transport, the
  `genie://scene/{name}` resource (`genie://guide` and `genie://classes`
  exist), and the status-bar "agent connected" indicator (connections are
  logged to the Log panel, component `mcp`).
- One tool names a component class: `set_transform` (`PoseComponent`,
  whose setters give the correct undo). `set_fields` is generic; a sprite's
  image and shader are `SpriteComponent` fields
  (spec/42_sprite_surface/DESIGN.md).
- Asset-reference fields pick the asset class from the path extension
  (`.png` texture, `.atlas`, `.ttf`, `.wav`, ...).
- No push notifications (SSE) or resource subscriptions.
- No multi-session targeting; no auth beyond a bearer token (no OAuth).
- Cannot import/bake new asset files.
- No generic undoable method call; new gameplay-method tools need a
  hand-written inverse.
- Hidden/bespoke inspector fields (animation combo, curve editors) get
  dedicated tool-level handling only where listed in 5.3.
