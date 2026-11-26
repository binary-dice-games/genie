# 22_mcp_server — implementation plan

Design: [DESIGN.md](DESIGN.md). Follow the steps in order; update this plan
before diverging; record a status tag (`[ ]` todo, `[x] done`) per step.
Every step ships with its tests (GoogleTest, `GenieSessionTest` fixture from
`src/server/tests/genie_server_test_fixture.hpp`, event pump off).

> **Deviations from the original plan** (all recorded in DESIGN.md): civetweb's
> C API is used directly instead of wish's `civetweb_server` (no wish change);
> query tools also take the session write lock; the `"AI: "` prefix is the
> group label, not a per-command flag; `_rkey` registrations were added so
> class and field names can be recovered from hashes.

## Step 1 — Protocol core, no transport  [x] done

**Goal:** a socket-free JSON-RPC/MCP dispatcher.
**Deliverables:** `src/mcp/` with `mcp_service` (`handle(std::string) ->
std::string`), `tool_registry`, `initialize`/`ping`/`tools/list`/`tools/call`
handling, JSON-RPC error mapping, tool-error result shape; CMake target
`genie_mcp` (links `nlohmann_json`); a trivial `get_editor_state`.
**Tests:** initialize handshake and version negotiation; unknown method/tool;
malformed JSON; tool exception becomes `internal`; `tools/list` schemas are
valid JSON Schema objects.

## Step 2 — Editor groundwork  [x] done

**Goal:** the editor-side primitives agents need.
**Deliverables:** `group_command`, `editor_manager::begin_group/end_group/
abort_group`, `revision()`, `active_scene()` (verify how EditorShell stores
its `"scene"`; add accessor), `mark_ui_attached()`; `create_scene_command`,
`create_material_command`; `"AI: "` label prefix support (a command flag or
wrapper). Update `spec/09_editor/DESIGN.md` section 2 and the command list.
**Tests:** group executes eagerly, is one undo step, redo reproduces ids;
abort restores state and leaves stacks untouched; nested `begin_group`
rejected; revision bumps; create_scene/create_material undo+redo.

## Step 3 — `field_json` bridge and read tools  [x] done

**Goal:** the agent can see everything.
**Deliverables:** `src/mcp/field_json.*` (section 5.3 mapping, validation,
nearest-key suggestions); tools `get_editor_state`, `get_scene_hierarchy`,
`get_object`, `find_objects`, `list_classes`, `describe_class`,
`list_assets`, `get_asset`, `get_undo_history`, `get_log`; session targeting
and read-lock handling; limit/depth/truncation.
**Tests:** round-trip for every field kind used by genie components
(vector, color, enum, asset ref, curve); hierarchy truncation; describe_class
output for Pose/Mesh/Material/Animated components; asset listing with an
atlas; path-traversal rejection.

## Step 4 — Mutating tools  [x] done

**Goal:** all undoable actions of DESIGN 5.2.
**Deliverables:** `create_scene`, `create_object` (inline components),
`create_material`, `set_fields`, `set_transform`, `set_asset_fields`,
`add_component`, `remove_component`, `duplicate_object`, `reparent_object`,
`delete_objects`, `undo`, `redo`, selection/active-scene/play tools,
scene save/load/unload; edit-mode and `expected_revision` checks; write-lock
handling; `unknown_field`/`out_of_range` errors.
**Tests:** per tool: effect, single undo step, redo; scene serialization
identical after undo; edit refused while playing; stale revision; delete
skipping listed descendants; reparent cycle rejected; `set_transform` marks
quad-tree dirty (object still picked at new position).

## Step 5 — `batch`  [x] done

**Goal:** atomic multi-operation actions with result references.
**Deliverables:** `batch` with `$n.field` references; abort-on-failure with
`failed_index`; label becomes the undo entry text.
**Tests:** 12-operation batch is one undo step; failure at index k leaves the
scene and stacks unchanged; references resolve; unknown reference errors.
**Scenario test:** build "a level with 10 enemies" from test atlas assets via
one batch (create_scene, materials, object, `duplicate_object copies=9`),
assert 10 enemy objects, undo removes all, redo restores same ids.

## Step 6 — HTTP transport, config, hardening  [x] done

**Goal:** a real agent can connect.
**Deliverables:** `mcp_http_transport` on `civetweb_server` (POST `/mcp`,
405 on GET, Origin and bearer checks, body size limit, per-call timeout),
`genie::server` start/stop wiring, flags/config in `app/main.cpp`, log lines,
shell status-bar indicator, `docs/mcp.md` (setup for Claude Code/Desktop,
tool reference, security notes). If civetweb_server cannot host the route,
stop and propose the wish change (CLAUDE.md approval flow).
**Tests:** loopback HTTP client test: initialize + tools/call; wrong Origin
403; missing/incorrect token 401; oversized body; server stop while a call is
in flight; concurrent human-style `execute()` from another thread never
interleaves inside a batch.

## Step 7 — Resources, instructions, screenshot, stdio  [~] partial

> **Status:** `instructions`, `genie://guide` and `genie://classes` are done.
> Not done: `get_screenshot`, `genie://scene/{name}`, `--mcp_stdio`, and the
> status-bar indicator (deferred; see DESIGN section 10).

**Goal:** agent quality and optional extras.
**Deliverables:** `instructions` text, `genie://guide`/`classes`/`scene/{name}`
resources, `get_screenshot` (wish automation readback, `not_supported`
otherwise), `--mcp_stdio` transport.
**Tests:** resources list/read; screenshot tool under `WISH_ENABLE_AUTOMATION`
(skipped otherwise); stdio frame round-trip through pipes.

## Step 8 — Docs and end-to-end check  [~] partial

> **Status:** `docs/mcp.md`, README, `docs/examples.md`, `spec/INDEX.md` and
> the DESIGN are done. An end-to-end run of the real app (web_deferred
> renderer, no window) built a scene with 10 enemies in one batch over HTTP,
> undid and redid it. Still to do by hand: Claude Code connected to the
> windowed app.

**Deliverables:** README "Further Documentation" row and a short status
paragraph (README stays under ~200 lines of non-iteration content; add one
line, link `docs/mcp.md`); `docs/examples.md` run instructions;
`spec/INDEX.md` status "Implemented"; DESIGN.md corrections; update
`spec/05_server/DESIGN.md` (service start/stop) and `spec/09_editor/DESIGN.md`.
Manual end-to-end: Claude Code connected to `genie --mcp_port=8765` builds the
pirate level with 10 enemies; verify Ctrl+Z removes it in one step.

## Completion criteria

- Every mutating tool is covered by an undo/redo scene-equality test.
- The 10-enemy scenario passes in CI without a window or socket (step 5) and
  over loopback HTTP (step 6).
- `docs/mcp.md` lets a new user connect an agent in under five minutes.
- No component class name appears in `src/mcp/` (grep test).
- All documentation and INDEX rows are current.
