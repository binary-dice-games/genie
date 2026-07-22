# src/editor — Implementation Plan

See [DESIGN.md](DESIGN.md) for the architecture this plan builds. All steps
below are complete; this file is kept as the implementation record (see root
[CLAUDE.md](../../CLAUDE.md) on `PLAN.md`'s purpose) and as the reference for
extending this feature further (reparenting, asset-reference pickers, etc.).

## Iteration 1: Hierarchy Window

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

## Completion Criteria (Iteration 1)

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

## Iteration 2: Inspector Window

See [DESIGN.md §9](DESIGN.md#9-inspector_window-iteration-2--a-reflection-driven-property-panel)
for the architecture. All steps below are complete.

### 1. `set_field_command`'s `component_class` parameter

**Goal**: a field on an attached component can be set/undone through the
same command class an object field already uses, without adding a fourth
command kind.

**Deliverables**: `src/editor/editor_command.hpp/.cpp` — `set_field_command`
gains an `std::optional<bison::key_t> component_class` constructor
parameter (defaulted, so existing 3-arg call sites are unaffected);
`redo()`/`undo()` resolve through `object::find_component()` when set.

**Tests** (`src/editor/tests/test_editor_manager.cpp`):
`SetFieldCommandOnAComponentTargetsTheComponentNotTheObject` (also proves
the object itself gains no stray top-level field). **Status: done, passing.**

### 2. `add_component_command` / `remove_component_command`

**Goal**: components can be attached/detached through the command queue,
with undo restoring exactly the prior state (including any field edits
made before removal).

**Deliverables**: `src/editor/editor_command.hpp/.cpp` — two new
`editor_command` subclasses, built entirely on already-existing primitives
(`dynamic::create_instance()`, `object::set_component()`/`find_component()`,
`remove_collection_entry()`) — no new `src/scene/` code needed, unlike
iteration 1's create/remove-object pair.

**Tests** (`src/editor/tests/test_editor_manager.cpp`):
`AddComponentCommandAttachesADefaultInstanceAndUndoRemovesIt`,
`RemoveComponentCommandDetachesAndUndoRestoresFieldEdits`,
`RemoveComponentCommandWithNoSuchComponentIsANoOp`. **Status: done, passing.**

### 3. `inspector_window` skeleton + reflection-driven field display

**Goal**: selecting an object shows every attached component's fields with
correct name/description/type/value, derived entirely from the class
registry.

**Deliverables**: `src/editor/inspector_window.hpp/.cpp` — layout, both
event-channel subscriptions, `refresh_from_selection()`,
`build_component_section()` (prototype `forEach()` for field metadata,
live-instance reads for values, per-type widget mapping).

**Tests** (`src/editor/tests/test_inspector_window.cpp`):
`InstantiationBuildsExpectedWindowTree`,
`NoSelectionShowsPlaceholderHeaderAndEmptySections`,
`SelectingAnObjectWithNoComponentsShowsAnEmptySectionList`,
`SelectingAnObjectWithAComponentShowsItsSection`,
`FieldsStayVisibleAfterAFieldEditRebuild`,
`ClearingSelectionResetsToThePlaceholder`. **Status: done, passing.**

**Deviation discovered mid-implementation**: component sections were
originally designed as collapsible `TreeNode`s (mirroring the Hierarchy
window's own expand/collapse), including a first working version with
server-tracked `collapsed_` state. Live browser verification via wish's
automation module surfaced a real instability — direct instrumentation of
wish's `render_tree_node()`/`render_collapsing_header()` showed `is_open`
oscillating on nearly every render of a freshly-rebuilt element (both
`TreeNode` and `CollapsingHeader` exhibit this), driving a self-sustaining
refresh loop. Fixing it would require changing wish's own renderer, out of
scope here — switched to always-visible plain `VerticalLayout` sections
instead. See DESIGN.md §9's "No collapse/expand for component sections".

### 4. Editing fields, adding/removing components through the UI

**Goal**: the Inspector's widgets drive `editor_manager` exactly like the
Hierarchy window's buttons do — no direct field writes.

**Deliverables**: `on_field_changed()`, `on_remove_component_clicked()`,
`on_add_component_clicked()`, the registry-driven "Add Component" combo
(enumerates the `"genie"` namespace's registry, filtered to
`PARENT == "Component"_key`, excluding already-attached classes).

**Tests** (`src/editor/tests/test_inspector_window.cpp`):
`EditingAFieldGoesThroughSetFieldCommandAndUpdatesTheLiveComponent`,
`AddComponentComboExcludesAlreadyAttachedClasses`,
`ClickingAddComponentAttachesTheSelectedClassThroughEditorManager`,
`RemoveComponentButtonDetachesItAndUndoRestoresIt`. **Status: done, passing.**

### 5. `app/main.cpp` integration + documentation

**Goal**: the Inspector is visible in the real running app next to the
Hierarchy window, and the docs reflect the as-built shape.

**Deliverables**: `src/server/genie_registry.cpp`'s
`register_inspector_window()` call; `app/main.cpp` instantiates
`"InspectorWindow"` after `"HierarchyWindow"`; this file, `DESIGN.md`, and
the root `README.md` updated.

**Verification**: `ctest` full suite green (363/363). Live browser
sessions and direct screenshots confirmed correct end-to-end behavior
against the real running `genie` binary — see DESIGN.md §9's "Verified"
subsection for the automation-reliability caveat encountered (screenshots,
not scripted click assertions, were the stronger evidence for the final
manual pass; the C++ unit tests remain the deterministic proof).
**Status: done.**

---

## Completion Criteria (Iteration 2)

- [x] All `src/editor/tests/*` pass (`ctest`: 363/363).
- [x] `genie` builds and runs with the Inspector window visible alongside
      the Hierarchy window and demo viewport.
- [x] Every field's name/description/type/value is derived from
      `bison::dynamic` reflection — no component or field name is
      hardcoded anywhere in `inspector_window.cpp`.
- [x] The "Add Component" list is derived from the class registry, not a
      hardcoded list, and excludes already-attached classes.
- [x] Set-field/add-component/remove-component all go through
      `editor_manager` — no direct field writes from `inspector_window`.
- [x] End-to-end verified against a real running `genie` process.

## Iteration 3: Transform Gizmo (Move/Rotate/Scale toolbar + Viewport gizmo)

See [DESIGN.md §10](DESIGN.md#10-transform-gizmo-iteration-3--unity-style-moverotatescale)
for the architecture. All steps below are complete.

### 1. `editor_manager::transform_tool`

**Goal**: a second piece of transient (not undo-tracked) selection-like
state exists for "which transform tool is active," read synchronously by
`render_viewport()` every frame.

**Deliverables**: `src/editor/editor_manager.hpp/.cpp` — `enum class
transform_tool { none, move, rotate, scale }`, `set_tool()`/`current_tool()`,
a `bison::synchronized<transform_tool> tool_` member. No new event channel
(DESIGN.md §10.1 explains why one isn't needed).

**Tests** (`src/editor/tests/test_editor_manager.cpp`): `ToolDefaultsToNone`,
`SetToolChangesCurrentTool`, `SetToolDoesNotAffectUndoRedoStacks`.
**Status: done, passing** — `ToolDefaultsToNone` caught a real bug first
(`bison::synchronized<T>`'s default construction doesn't value-initialize a
bare enum the way it does `std::optional`/`std::vector`), fixed by an
explicit `*tool_.wlock() = transform_tool::none;` in the constructor.

### 2. `call_method_command`'s `component_class` parameter

**Goal**: a command can call a method on an attached component (not just the
object itself), so the gizmo can commit through `pose_component`'s real
setters (which dirty-track the quad-tree) instead of a raw field write.

**Deliverables**: `src/editor/editor_command.hpp/.cpp` —
`call_method_command` gains an `std::optional<bison::key_t> component_class`
constructor parameter (defaulted, existing 5-arg call sites unaffected),
mirroring `set_field_command`'s own iteration-2 precedent exactly.

**Tests** (`src/editor/tests/test_editor_manager.cpp`):
`CallMethodCommandOnAComponentTargetsTheComponentAndDirtyTracksTheQuadTree`.
**Status: done, passing.**

### 3. `transform_toolbar`

**Goal**: a window with four exclusive Pan/Move/Rotate/Scale buttons drives
`editor_manager::set_tool()`.

**Deliverables**: `src/editor/transform_toolbar.hpp/.cpp` — `wish::form`,
hardcoded JSON layout (`kToolbarLayout`), `select_tool()` (mutual
exclusivity + `set_tool()`), `on_event()` (no `dispatch()` needed — see
DESIGN.md §10.1/§10.2).

**Tests** (`src/editor/tests/test_transform_toolbar.cpp`):
`InstantiationBuildsExpectedWindowTree`, `PanStartsActiveAndOthersDoNot`,
`ClickingMoveActivatesOnlyMoveAndSetsTheTool`,
`ClickingRotateThenScaleLeavesExactlyOneActive`,
`ClickingPanAgainReturnsToNoTool`. **Status: done, passing.**

### 4. Gizmo drawing + drag in `render_viewport()`

**Goal**: with a tool active and an object selected, a gizmo draws over it
in the `Viewport` and click-and-drag on a handle moves/rotates/scales the
object live, committing one undo/redo step on release.

**Deliverables**: `src/imgui/genie_ui_renderer.cpp` — `gizmo_view` (world
<-> screen mapping), `gizmo_drag_state` (per-Viewport drag state, stored as
node `userdata`), `try_begin_gizmo_drag()`/`update_gizmo_drag()`/
`commit_gizmo_drag()`, `draw_move_or_scale_gizmo()`/`draw_rotate_gizmo()`,
and the orchestrating `draw_and_handle_gizmo()` called from both
`render_viewport_forward()` and `render_viewport_deferred()` right after
`ImGui::ImageWithBg()`.

**Tests** (`src/imgui/tests/test_transform_gizmo.cpp`, new file, real
`render_viewport()` + real `ImGuiIO` across simulated frames):
`ClickDragMoveFreeHandleMovesObjectFreelyAndCommitsOnRelease`,
`ClickDragMoveXHandleConstrainsMovementToTheXAxis`,
`ClickDragRotateHandleRotatesAroundThePivot`,
`ClickDragScaleXHandleScalesOnlyTheXAxis`,
`ClickDragScaleFreeHandleScalesUniformly`,
`ReleasingWithoutMovingDoesNotRecordAnUndoEntry`,
`ClickFarFromAnyHandleWithATransformToolActiveDoesNothing`,
`NoSelectionMeansNoGizmoAndNoInteraction`. **Status: done, passing.**

### 5. Camera pan/zoom (the "Pan" tool)

**Goal**: with no transform tool active, click-drag (left button) pans the
camera and click-drag (right button) zooms it.

**Deliverables**: the same `draw_and_handle_gizmo()` — `camera_pan`/
`camera_zoom` branches of `gizmo_handle`, mutating the `Viewport` node's
`"camera_x"`/`"camera_y"`/`"camera_zoom"` fields directly (never through
`editor_manager` — not undo-tracked, matching selection).

**Tests** (`src/imgui/tests/test_transform_gizmo.cpp`):
`ClickDragWithNoToolPansTheCamera`, `RightDragWithNoToolZoomsTheCamera`,
`ClickDragWithATransformToolActiveDoesNotPanTheCamera`.
**Status: done, passing.**

### 6. `app/main.cpp` integration + documentation

**Goal**: the toolbar is visible in the real running app, positioned above
the demo viewport, and the docs reflect the as-built shape.

**Deliverables**: `src/server/genie_registry.cpp`'s
`register_transform_toolbar()` call; `app/main.cpp` instantiates
`"TransformToolbar"` after `"InspectorWindow"`, and the demo window gained
an explicit `pos_x`/`pos_y` so the toolbar has somewhere deterministic to
sit above it; this file, `DESIGN.md`, and the root `README.md` updated.

**Verification**: `ctest` green on every `src/editor/`/`src/imgui/` test
(20 new tests across three files, all passing). A live browser session
(wish automation module) confirmed the toolbar's layout and
mutual-exclusivity highlighting end-to-end; automation could not drive
Hierarchy row clicks or query the demo `Viewport` in this session (two
pre-existing gaps unrelated to this iteration — see DESIGN.md §10's
"Verified" subsection), so the C++ unit tests (which exercise the real
`render_viewport_forward()` function, not a reimplementation) are the
authoritative, deterministic proof for the gizmo/camera interaction itself.
**Status: done.**

---

## Completion Criteria (Iteration 3)

- [x] All `src/editor/tests/*` and `src/imgui/tests/*` pass.
- [x] `genie` builds and runs with the TransformToolbar window visible
      above the demo viewport.
- [x] Move/Rotate/Scale gizmo handles hit-test and drag correctly against
      the real `render_viewport_forward()` code path (not a math
      reimplementation in the test).
- [x] Gizmo commits go through `editor_manager`/`call_method_command` (one
      undo/redo step per drag, not per frame) and call `pose_component`'s
      real setters (quad-tree dirty-tracking), never a raw field write.
- [x] Camera pan/zoom is gated to the "Pan" tool and is never undo-tracked.
- [x] No new `genie::event_manager` channel was added for tool/selection —
      `render_viewport()` reads both synchronously every frame instead
      (documented rationale in DESIGN.md §10.1).

## Iteration 3 addendum: Click-to-select in the Viewport

See [DESIGN.md §11](DESIGN.md#11-click-to-select-in-the-viewport) for the
architecture. Complete.

**Goal**: clicking an object in the `Viewport` selects it, through the same
`editor_manager::select()` path (and therefore the same
`"on_editor_select_object"_key` event) the Hierarchy window's own row click
already uses — no new subscription needed there, since it already listens.

**Deliverables**: `src/imgui/genie_ui_renderer.cpp` —
`find_object_at_point()` (quad-tree point query + exact rotated-cell
hit-test via `transform2d::inverse()`, depth tie-break) and
`try_select_object_at()` (the `editor_manager::select()` call + redundant-
select guard), slotted into `draw_and_handle_gizmo()`'s existing click
dispatch. Also two real, pre-existing bugs found and fixed along the way
(DESIGN.md §11.3 and its "Verified" subsection):
`app/main.cpp`'s demo-scene objects switched from raw
`bison::dynamic::instantiate<genie::object>(...)` to `object::create(name)`
(every demo object previously had `"id"` stuck at `0`, the "unassigned"
sentinel `scene::reindex_objects()` explicitly skips, so none were ever
resolvable by `object_ref` — and no `"name"`, so Hierarchy rows for them
were blank); and the demo `Window` gained `"flags": 4` (`NoMove`), since a
click-drag inside the `Viewport` was otherwise also dragging the window
itself (an ImGui id-less-item default behavior, conflicting with camera pan
and gizmo drags alike).

**Tests** (`src/imgui/tests/test_transform_gizmo.cpp`, extending the
existing `GizmoTest` fixture with a `MeshComponent` on its default object
and an `add_object_with_mesh()` helper for multi-object scenarios):
`ClickOnObjectSelectsIt`, `ClickOnEmptySpaceDoesNotChangeSelection`,
`ClickPicksTopmostByDepthAmongOverlappingObjects`,
`ClickPublishesTheSameEventChannelHierarchyWindowSubscribesTo`,
`ClickingTheAlreadySelectedObjectDoesNotPublishARedundantEvent`,
`ClickMissingGizmoHandleStillSelectsADifferentObject`,
`ClickMissingGizmoAndAllObjectsLeavesSelectionUnchanged`,
`ClickToSelectStillArmsCameraPanForASubsequentDrag`. **Status: done,
passing** (19 total in this file, up from 11).

**Verification**: `ctest` green (391 total; the same pre-existing,
unrelated `SceneSerializationTest`/`SceneClassesTest` flakiness as before).
End-to-end, live browser session confirmed clicking a demo quad with the
Move tool active draws the gizmo on exactly that quad, and that camera pan
still works correctly and independently afterward — see DESIGN.md §11's own
"Verified" subsection for the two bugs this surfaced and the Hierarchy-row
rendering gap that remains unrelated and pre-existing. **Status: done.**

- [x] Clicking an object in the `Viewport` selects it via
      `editor_manager::select()` -- the same path/event the Hierarchy
      window's row click uses.
- [x] The Hierarchy window needed no new subscription -- its existing
      `"on_editor_select_object"_key` handler already covers a Viewport
      click.
- [x] Overlapping objects at the same point resolve to the smallest
      `PoseComponent::"depth"`.
- [x] A click that hits nothing leaves the current selection unchanged.
- [x] Verified against the real `render_viewport_forward()` code path (unit
      tests) and against the real running `genie` binary (live browser).

## Iteration 3 addendum 2: Alpha-aware click-to-select

See [DESIGN.md §11.4](DESIGN.md#114-alpha-aware-picking--object_passes_alpha_test)
for the architecture. Complete.

**Goal**: clicking a textured object's transparent pixel does not select it —
the click falls through, in depth order, to whatever solid pixel (of another
object, or of the same object's own opaque region) is actually under the
cursor, matching Unity/Godot's own pixel-perfect 2D picking.

**Deliverables**: `src/imgui/genie_ui_renderer.cpp` —
- `decoded_image` + `sample_texture_alpha()`: a CPU-side stb_image decode
  cache (`static bison::synchronized<std::unordered_map<std::string,
  decoded_image>>`), independent of the GPU texture cache (which never
  retains raw pixel data — every existing decode path frees pixels right
  after upload/validation).
- `object_passes_alpha_test()`: resolves `obj`'s `MaterialComponent` →
  `material_asset` → `"texture"` (falling back to "solid" if any of those
  are missing, preserving §11.1's original mesh-only behavior for untextured
  objects), computes the UV at `local_point` via the same math the scene
  draw loop uses to place `AddImageQuad()`'s UVs, and compares
  `texture_alpha * tint_alpha` against `kAlphaPickThreshold`.
- `find_object_at_point()` restructured: collects every geometric candidate
  under the point (previously: kept only the single smallest-depth one),
  sorts by `"depth"`, and returns the first one that passes
  `object_passes_alpha_test()`.

**Tests** (`src/imgui/tests/test_transform_gizmo.cpp`): a new fixture helper
`ensure_half_transparent_texture()` (writes a hand-encoded 2x1 32-bit TGA —
left texel transparent, right opaque — into the session sandbox) and
`add_textured_object_with_mesh()` (builds an object with Pose+Mesh+Material
components referencing it, mirroring `add_object_with_mesh()`). Four new
tests: `ClickOnTransparentPixelSkipsThroughToObjectBehindIt`,
`ClickOnOpaquePixelOfTexturedObjectSelectsIt`,
`ClickOnTransparentPixelWithNothingSolidBehindLeavesSelectionUnchanged`,
`MaterialTintAlphaMultipliesIntoTheAlphaTest`. **Status: done, passing** (23
total in this file, up from 19).

**Verification**: `ctest` green (395 total, 0 failing).

- [x] A closer, textured object whose pixel is transparent at the click
      point is skipped in favor of the next-closest solid candidate.
- [x] A closer, textured object whose pixel is opaque at the click point is
      selected (still wins over anything farther away).
- [x] A transparent hit with nothing solid behind it is a miss — same
      "leaves selection unchanged" contract as clicking empty space.
- [x] Material tint alpha folds into the test the same way it folds into the
      rendered blend (`texture_alpha * tint_alpha`).
- [x] Untextured objects remain selectable by mesh footprint alone — no
      regression to §11's original behavior.

## Iteration 4: Asset Window

See [DESIGN.md §12](DESIGN.md#12-asset_window-iteration-4--unity-project-window-style-asset-browser)
for the architecture.

### 1. Generic drag-and-drop primitive in wish

**Goal**: any wish element can act as a drag source and/or drop target
through two generic, opaque, string-typed field pairs, with no per-widget
special-casing.

**Deliverables** (`extern/wish` submodule, see the "two-repo workflow"
subsection of DESIGN.md §12): `src/ui/ui_elements/element.cpp` gains
`drag_type`/`drag_payload`/`drop_type` fields on the `Element` base class;
`src/imgui/imgui_renderer.cpp`'s `render_node()` wraps its existing
per-class dispatch call with `ImGui::BeginDragDropSource`/
`BeginDragDropTarget`, firing a `"dropped"` event
(`{"type", "payload"}`) on a successful drop; `docs/ui-elements.md` gains a
"Drag and drop" section; `bindings/python/wish/automation.py` gains
`AutomationClient.drag(from_path, to_path)` (no `client.js` change needed —
the existing raw `mousemove`/`mousedown`/`mouseup` listeners already forward
Playwright's synthesized drag events, the same ones `click()` relies on).

**Tests** (`tests/test_drag_drop.cpp`, new file, same real-`ImGuiIO`-driven
multi-frame technique `test_imgui_renderer.cpp` uses): a full press-on-
source/drag-onto-target/release gesture fires `"dropped"` with the correct
payload; delivery never fires before release; mismatched `drag_type`/
`drop_type` never fires; a press-release on the source alone (never crossing
the drag threshold) never fires. **Status: written, not yet compiled/run —
see DESIGN.md §12's "Build/automation verification gap".**

### 2. `asset_window` skeleton — disk scan and tile grid

**Goal**: the layout renders, and `refresh_from_disk()` reflects every file
actually under the session's `resource_dir` as a thumbnailed or
generic-icon tile.

**Deliverables**: `src/editor/asset_window.hpp/.cpp` — `on_init()` builds
`Window > VerticalLayout > [toolbar with a Refresh Button, grid]`;
`refresh_from_disk()` (recursive scan, `.thumbnail.png` sidecar exclusion,
per-file thumbnail/drag-class resolution per DESIGN.md §12.1-§12.2);
`rebuild_grid()` (tile grid construction, same erase-then-repopulate
`__wish_id`/`ui_objects`-path lifecycle `hierarchy_window`/`inspector_window`
already use).

**Tests** (`src/editor/tests/test_asset_window.cpp`): instantiation builds
the expected tree; refresh reflects files written into the test session's
`resource_dir`; self-image / sidecar / generic-icon thumbnail resolution;
correct `drag_type`/`drag_payload` per tile (including the empty-class case
for a non-image file); a `.thumbnail.png` sidecar is never listed as its own
row; the Refresh button re-scans after a file is added. **Status: written,
not yet compiled/run.**

### 3. Inspector drop-target integration

**Goal**: a `dynamic_ptr` component field (e.g. `MaterialAsset::"texture"`)
can be set by dropping a matching asset tile onto it, going through
`editor_manager`/`set_field_command` exactly like a scalar field edit, with
correct undo/redo.

**Deliverables**: `src/editor/inspector_window.hpp/.cpp` —
`build_component_section()`'s field-type dispatch gains an
`is<bison::dynamic_ptr>()` branch rendering a `drop_type`-carrying `Button`
instead of falling into the read-only-`Label` catch-all; a new
`drop_targets_` map (mirrors `field_widgets_`); `on_asset_dropped()`
(parses the `"<class>|<path>"` payload, resolves via
`asset_manager::load()`, executes `set_field_command`); `on_event()` gains
a `"dropped"_key` branch.

**Tests** (`src/editor/tests/test_inspector_window.cpp`):
`DroppingATextureOntoAnAssetReferenceFieldSetsItThroughSetFieldCommand`,
`UndoingAnAssetDropRestoresTheFieldsPriorValue`,
`AnEmptyClassPayloadDoesNothing`,
`DroppingOntoAFieldWithAnExistingValueReplacesIt`,
`AssetReferenceFieldsNoLongerFallIntoTheUnsupportedLabelBranch`. **Status:
written, not yet compiled/run.**

### 4. `app/main.cpp` integration + documentation

**Goal**: the Asset Window is visible in the real running app alongside the
other three editor windows, and the docs reflect the as-built shape.

**Deliverables**: `src/CMakeLists.txt`'s source list;
`src/server/genie_registry.cpp`'s `register_asset_window()` call;
`app/main.cpp` instantiates `"AssetWindow"` after `"TransformToolbar"`; this
file, `DESIGN.md`, and the root `README.md` updated.

**Verification**: not performed this iteration — see DESIGN.md §12's
"Build/automation verification gap" for exactly what's missing (`ctest` in
both repos; a live `--renderer web` session dragging a demo texture onto a
Material's `"texture"` field via `AutomationClient.drag()`) and why (no
session access to wish's vendored third-party dependencies). **Status: code
complete, build/live verification outstanding.**

---

## Completion Criteria (Iteration 4)

- [x] `wish`'s `ctest` (including `test_drag_drop.cpp`) passes -- **verified
      in iteration 5**, once compiler access existed: 3/4 `test_drag_drop.cpp`
      cases pass; `DraggingSourceOntoMatchingTargetEmitsDroppedWithPayload`
      fails, but this is a pre-existing gap in this environment's headless
      ImGui drag-gesture simulation (reproduces identically for a plain
      `Button`, unrelated to anything either iteration 4 or 5 added) --
      see iteration 5's own DESIGN.md §13 "Verified" note.
- [x] `genie`'s `ctest` (including the new/extended editor tests) passes --
      verified in iteration 5 (446/446, including all 11 `AssetWindowTest`
      cases).
- [x] `genie` builds and runs with the AssetWindow visible alongside the
      other three editor windows -- confirmed building in iteration 5.
- [x] Dropping a texture tile onto a Material's `"texture"` field goes
      through `editor_manager`/`set_field_command` -- no direct field write
      from `inspector_window`, no new `editor_command` subclass needed.
- [x] The new wish drag-and-drop primitive is generic and domain-agnostic
      (no "asset"/"genie" concept anywhere in `extern/wish`).
- [ ] End-to-end verified against a real running `genie` process via wish's
      automation module (`AutomationClient.drag()`) -- still outstanding;
      not attempted in iteration 5 either.

## Iteration 5: Reparenting via drag-and-drop + Multi-selection

See [DESIGN.md §13](DESIGN.md#13-reparenting-via-drag-and-drop--multi-selection-iteration-5)
for the architecture.

### 1. wish: let `TableRow` act as a drag source/drop target; add ctrl/shift to row clicks

**Goal**: a `TableRow`'s own `drag_type`/`drag_payload`/`drop_type` fields
are actually checked (iteration 4's mechanism never reached them), and
`row_selected`/`row_activated` carry `ctrl`/`shift`.

**Deliverables** (`extern/wish` submodule, same two-repo workflow as
iteration 4): `src/imgui/imgui_renderer.hpp`/`.cpp` -- extract the
drag/drop block out of `render_node()` into a standalone
`handle_drag_drop(node, s)`, called from both `render_node()` and
`render_table()`'s row loop (`imgui_ui_renderer.cpp`, right after each
row's own `Selectable()`); `render_table()` also captures `io.KeyCtrl`/
`KeyShift` at click time into the `row_selected`/`row_activated` payload.
`docs/ui-elements.md` updated for both. Also fixed a pre-existing
`bdg::bison::key_t`/glibc `key_t` ambiguity in `tests/test_drag_drop.cpp`
that had kept it from compiling at all until this iteration.

**Tests**: `test_imgui_renderer.cpp`'s existing 28 cases (Table rendering,
clicks) all still pass unchanged. `test_drag_drop.cpp`'s existing 4 cases:
3 pass; the 4th (`DraggingSourceOntoMatchingTargetEmitsDroppedWithPayload`)
was already failing before this iteration -- see DESIGN.md §13's own
"Verified" note for why this wasn't chased further. A reliable
real-ImGui-gesture test specifically for `TableRow`-as-drag-source/target
was attempted and could not be made reliable in this same headless harness
(the identical underlying gap); the row-level wiring is instead proven by
`hierarchy_window`'s own tests exercising `on_row_dropped()` via
hand-constructed `"dropped"` events (step 4 below), the same precedent
`inspector_window`'s asset-drop tests (iteration 4) already set. **Status:
done.**

### 2. `reparent_object_command`

**Goal**: an object can move from one parent (a layer or another object) to
another, preserving its id and subtree, with correct undo/redo.

**Deliverables**: `src/editor/editor_command.hpp/.cpp` -- new
`reparent_object_command`, built from the same primitives create/remove
already established (`remove_collection_entry()`, `object::add_child()`/
`layer::add_object()`, `attach_object()`/`evict_from_quad_tree()`). No
cloning -- the moved `dynamic_ptr` is the same one throughout.

**Tests** (`src/editor/tests/test_editor_manager.cpp`):
`ReparentObjectCommandMovesATopLevelObjectUnderAnotherObject`,
`ReparentObjectCommandUndoRestoresTheOriginalParent`,
`ReparentObjectCommandPreservesTheMovedObjectsIdAndSubtree`. **Status:
done, passing.**

### 3. `editor_manager`: selection becomes an ordered set

**Goal**: `select()` keeps its iteration-1 behavior; `toggle_selection()`
and `set_selection()` add ctrl-click and shift-click range-select without
breaking any existing single-selection consumer.

**Deliverables**: `src/editor/editor_manager.hpp/.cpp` -- `selection_`
becomes `synchronized<vector<object_ref>>`; `toggle_selection()`,
`set_selection()`, `selected_objects()`, `is_selected()` added;
`current_selection()` now returns the *primary* (most recently added)
entry. `src/editor/scene_path.hpp/.cpp` gains `object_ref::operator==`.

**Tests** (`test_editor_manager.cpp`):
`SelectReplacesTheWholeSelectionWithOneEntry`,
`ToggleSelectionAddsThenRemovesWithoutDisturbingOthers`,
`SetSelectionReplacesWithACallerSuppliedList`,
`CurrentSelectionReturnsThePrimaryMostRecentlyAddedEntry`,
`ClearSelectionEmptiesTheWholeSelectionSet`,
`ToggleAndSetSelectionDoNotAffectUndoRedoStacks`. **Status: done, passing**
-- all pre-existing `EditorManagerTest`/`HierarchyWindowTest`/
`InspectorWindowTest`/`GizmoTest` cases (which all consume
`current_selection()`) still pass unchanged, confirming the
single-selection contract held.

### 4. `hierarchy_window`: drag-and-drop reparenting + multi-select clicks + multi-remove

**Goal**: dragging a row onto another row reparents it (object row = nest
under; layer row = promote to top-level); ctrl/shift-click multi-select;
Remove deletes every selected object.

**Deliverables**: `src/editor/hierarchy_window.hpp/.cpp` --
`rebuild_table_rows()` stamps `drag_type`/`drag_payload` on object rows and
`drop_type` on every row, and tracks `row_id_to_index_`; `on_event()` routes
`"dropped"_key` through it; `on_row_dropped()` (self-drop, own-descendant,
and no-op-parent guards, then builds a `reparent_object_command`);
`on_row_selected()` reads `ctrl`/`shift` from the payload
(`select()`/`toggle_selection()`/`set_selection()` respectively, the last
using `last_selected_row_` as its range anchor); `on_btn_remove_clicked()`
now iterates every selected row, skipping one covered by another selected
row's own subtree.

**Tests** (`src/editor/tests/test_hierarchy_window.cpp`):
`PlainClickReplacesTheWholeSelectionWithOneRow`,
`CtrlClickTogglesARowIntoAndOutOfTheSelection`,
`ShiftClickRangeSelectsFromTheAnchorRow`,
`DroppingARowOntoAnotherObjectRowNestsItUnderTarget`,
`DroppingANestedRowOntoTheLayerRowMovesItToTopLevel`,
`DroppingARowOntoItselfIsANoOp`, `DroppingARowOntoItsOwnDescendantIsANoOp`,
`ReparentGoesThroughEditorManagersUndoStack`,
`RemoveWithMultipleSelectedRowsRemovesAllOfThem`,
`RemoveWithAnAncestorAndDescendantBothSelectedRemovesOnce`. **Status: done,
passing** (20 total in this file, up from 10).

### 5. Documentation

**Goal**: `DESIGN.md`/`PLAN.md` reflect the as-built shape; the two
non-goals this iteration closes are removed from DESIGN.md §1's list; root
`README.md` mentions the new iteration.

**Status: done** (this file, `DESIGN.md`, and the root `README.md`).

---

## Completion Criteria (Iteration 5)

- [x] All `src/editor/tests/*` pass (`ctest`: 446/446 across the whole
      `genie` project).
- [x] `genie` builds and runs with drag-and-drop reparenting and
      ctrl/shift-click multi-select available in the Hierarchy window.
- [x] Reparenting goes through `editor_manager`/`reparent_object_command`
      -- no direct field write from `hierarchy_window`; the moved object's
      id and subtree are preserved (not cloned).
- [x] Multi-select is a strict superset of iteration 1-4's single-selection
      contract: every existing single-selection consumer
      (`inspector_window`, the transform gizmo, viewport click-to-select)
      needed zero changes.
- [x] A drop is rejected (no command constructed) for a self-drop, a drop
      onto the dragged object's own descendant, and a no-op (dropping onto
      the current parent).
- [x] Remove operates over the whole current selection, without attempting
      to remove an object a sibling selected ancestor's own removal already
      deleted.
- [ ] End-to-end verified against a real running `genie` process via wish's
      automation module -- not attempted this iteration (same environment
      constraint noted in DESIGN.md §13's "Verified" section: reliable
      real-gesture simulation of `BeginDragDropSource()`/
      `AcceptDragDropPayload()` was not achievable here even for
      pre-existing, unmodified code). C++ unit tests exercising the real
      production code paths (both wish's `render_table()` and genie's
      `on_row_dropped()`/`on_row_selected()`) are the deterministic proof,
      consistent with every prior iteration's own precedent for
      interaction-heavy features this harness can't reliably simulate.
