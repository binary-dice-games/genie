# src/editor — Implementation Plan (Iteration 1: Hierarchy Window)

See [DESIGN.md](DESIGN.md) for the architecture this plan builds. All steps
below are complete; this file is kept as the implementation record (see root
[CLAUDE.md](../../CLAUDE.md) on `PLAN.md`'s purpose) and as the reference for
extending this feature further (Inspector window, reparenting, etc.).

## 1. Stable object ids + scene index

**Goal**: an `object`'s identity survives being moved to a different parent,
and is resolvable in O(1) from a `scene`.

**Deliverables**:
- `src/scene/object.hpp/.cpp`: `"id"` field, `object::create(name)` (assigns
  the id via `bison::rmi::shared::generate_id()`, never reassigned).
- `src/scene/scene.hpp/.cpp`: `reindex_objects()`, `find_object(key_t) const`,
  an `object_index_` member; `scene::load()` calls `reindex_objects()` after
  `link_objects()`.

**Tests** (`src/scene/tests/test_scene_classes.cpp`):
`CreateAssignsAUniqueNonZeroId`, `FindObjectResolvesAnIndexedObjectById`,
`FindObjectReturnsNullForAnUnknownId`,
`FindObjectSurvivesReparentAfterReindexing` (the property this step exists
for — detach from one parent, re-attach under another, `reindex_objects()`,
confirm `find_object()` still resolves it), `ReindexDropsARemovedObjectFromTheIndex`,
`LoadReindexesSoAFreshlyLoadedSceneIsImmediatelyQueryable`. **Status: done, passing.**

## 2. `remove_collection_entry` + `layer::remove_subtree`

**Goal**: an engine-level inverse of `set_collection_entry()`/the quad-tree's
insert path exists, independent of the editor.

**Deliverables**:
- `src/scene/object.cpp`: `remove_collection_entry(dynamic&, key_t, key_t)`.
- `src/scene/layer.hpp/.cpp`: `layer::remove_subtree(object&)` (public) +
  `remove_subtree_cells(object&)` (private recursive).

**Tests** (`src/scene/tests/test_quad_tree.cpp`):
`RemoveSubtreeEvictsTheObjectsCellsFromSubsequentQueries`,
`RemoveSubtreeEvictsDescendantCellsToo`,
`RemoveSubtreeIsANoOpForAnObjectNeverQueried`. **Status: done, passing.**

## 3. `src/editor/scene_path.hpp/.cpp`

**Goal**: a thin, editor-side addressing wrapper over step 1's id/index,
resolving both pre- and post-reparent.

**Deliverables**: `object_ref { scene_name, object_id }`,
`resolve_object(context&, const object_ref&)`,
`resolve_layer(context&, key_t scene_name, key_t layer_key)`.

**Tests** (`src/editor/tests/test_scene_path.cpp`, 6 cases against a real
`tracking_server` + `memory_server_transport` + `bison::rmi::client` harness).
**Status: done, passing.**

## 4. `editor_manager` skeleton + wiring

**Goal**: the singleton plumbing exists end-to-end (`genie::context` →
`genie::standalone`/`genie::server` → `genie_registry.cpp`), and the
enqueue-only `send()` design is proven — nothing is delivered until an
explicit `dispatch()` call.

**Deliverables**: `src/editor/editor_manager.hpp/.cpp`; `editor_manager_ptr`
field on `genie::context`; construction + `on_create_object()` branch in
both `genie_standalone.cpp` and `genie_server.cpp`; `register_editor_manager()`
in `genie_registry.cpp`.

**Tests** (`src/editor/tests/test_editor_manager.cpp`):
`SceneChangedEventIsEnqueuedNotDeliveredUntilAnExplicitDispatch`,
`SelectEventIsAlsoEnqueuedNotDeliveredSynchronously`, plus stack mechanics
(`UndoReversesAndRedoReappliesACreate`, `UndoOnAnEmptyStackIsANoOp`,
`RedoOnAnEmptyStackIsANoOp`, `ExecutingANewCommandClearsTheRedoStack`).
**Status: done, passing.**

## 5. Four `editor_command` subclasses

**Goal**: create/remove/set-field/call-method each round-trip correctly
against a real in-memory scene, including nested creation and undo/redo.

**Deliverables**: `src/editor/editor_command.hpp/.cpp` —
`create_object_command`, `remove_object_command`, `set_field_command`,
`call_method_command`, plus the shared `attach_object()`/
`evict_from_quad_tree()` helpers (see DESIGN.md §5).

**Tests** (`src/editor/tests/test_editor_manager.cpp`):
`CreateNestedChildRelinksParentPointers`,
`UndoOfANestedCreateRemovesOnlyTheChild`,
`RemoveObjectCommandEvictsAndUndoRestoresIt`,
`SetFieldCommandSetsAndUndoRestoresTheOldValue`,
`CallMethodCommandInvokesRedoAndUndoMethods`. **Status: done, passing.**

Three real bugs were caught here before any manual testing (see git history
for the fixing commits): a stale scene index after removal (reindex was
called before the actual detach), `create_object_command::redo()`
generating a fresh id on every call instead of reusing the cached object
(broke redo-after-undo), and `bison::dynamic_ptr`'s non-null default
constructor making `if (!member)` null-checks always false unless
explicitly initialized to `{nullptr}`.

## 6. `hierarchy_window` skeleton — read-only

**Goal**: the layout renders and `refresh_from_scene()` reflects live scene
state; the event subscriptions fire only after an explicit `dispatch()`,
never synchronously from `execute()`/`select()`.

**Deliverables**: `src/editor/hierarchy_window.hpp/.cpp` — `on_init()`
builds `Window > VerticalLayout > [toolbar, Table]`, subscribes to both
editor channels, calls `refresh_from_scene()` once.

**Tests** (`src/editor/tests/test_hierarchy_window.cpp`):
`InstantiationBuildsExpectedWindowTree`, `SettingSceneShowsTheLayerRow`.
**Status: done, passing.**

## 7. Selection

**Goal**: row click → `editor_manager::select()` → highlight update, via
the same enqueue-then-dispatch flow as any other mutation.

**Deliverables**: `on_row_selected()` in `hierarchy_window.cpp`.

**Tests**: covered by step 8's create/remove tests (which rely on selection
to determine create's parent and remove's target) plus
`DoubleClickCollapsesAndExpandsANonLeafRow`/`DoubleClickOnALeafRowIsANoOp`
(the row-activation half of the same event routing). **Status: done, passing.**

## 8. Create/Remove buttons

**Goal**: Create/Remove buttons drive `editor_manager::execute(...)` with
the correct parent/target resolved from current selection.

**Deliverables**: `on_btn_create_clicked()`, `on_btn_remove_clicked()` in
`hierarchy_window.cpp`.

**Tests** (`src/editor/tests/test_hierarchy_window.cpp`):
`CreateWithNoSelectionAddsATopLevelObjectUnderTheFirstLayer`,
`CreateUnderASelectedObjectNestsTheNewObject`,
`RemoveDeletesTheSelectedObjectAndItsSubtree`,
`RemoveWithNoSelectionIsANoOp`,
`CreateGoesThroughEditorManagersUndoStack`,
`UndoingACreateAndThenPumpingDispatchRefreshesTheRowList`.
**Status: done, passing.**

## 9. Event dispatch + `app/main.cpp` integration

**Goal**: mutations propagate end-to-end in a real running app, and the
Hierarchy window is visible next to the existing demo viewport.

**Deliverable — deviation from the original plan wording**: the plan
originally called for draining editor events from a new line inside
`render_viewport()` (genie's per-frame render hook). Implementing that
literally would have deadlocked — `render_viewport()` runs under
`render_session()`'s `context_wlock`, and the refresh handler needs that
same lock. Instead, `hierarchy_window::on_event()` calls `dispatch()`
itself after releasing its own lock scope (see DESIGN.md §4's "Draining"
subsection for the full reasoning and the resulting limitation). No
`render_viewport()` change was made.

`app/main.cpp`: instantiates `"HierarchyWindow"`, sets `"scene"` to
`"Demo"`, after `game.start()`.

**Verification**: `src/editor/tests/test_hierarchy_window.cpp`'s
`CreateGoesThroughEditorManagersUndoStack`/
`UndoingACreateAndThenPumpingDispatchRefreshesTheRowList` prove the flow
synthetically; a live browser session (wish automation module,
`--renderer web`) driving the real `genie` binary confirmed it end-to-end —
Create/Remove clicks visibly mutate the tree, correctly nested/unnested,
with round-trip-verifiable state via `get_tree()` polling. This also
surfaced and fixed a real automation-observability gap: dynamically-created
rows need registering in *both* `ctx().objects` (by id) and
`context::ui_objects` (by path) to be visible to `get_tree()` — see
DESIGN.md §6. **Status: done.**

## 10. Documentation

**Goal**: `DESIGN.md`/`PLAN.md` reflect the as-built shape, and the root
`README.md` points at them.

**Status: done** (this file, `DESIGN.md`, and the root `README.md`'s
Status section).

---

## Completion Criteria

- [x] All `src/editor/tests/*` and the `src/scene/tests` additions pass
      (`ctest`: 349/349 passing as of this iteration).
- [x] `genie` builds and runs with the Hierarchy window visible alongside
      the demo viewport.
- [x] Create/Remove/select/undo/redo all go through `editor_manager` — no
      direct field writes from `hierarchy_window`.
- [x] No synchronous `dispatch()` call inside `editor_manager` itself.
- [x] Object addressing survives reparenting and is usable outside the
      editor (`scene::find_object()`/`reindex_objects()` are plain
      `src/scene/` API, not editor-only).
- [x] End-to-end verified against a real running `genie` process via
      wish's automation module, not just unit tests.
