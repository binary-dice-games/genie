# 29_undo_history — implementation plan

Implements [DESIGN.md](DESIGN.md): descriptive command labels, the
`editor_manager` history snapshot/jump API, save points, collapse, edit
merging, the History panel and the MCP tools. Persisting history (DESIGN
10) is not part of this plan. Section references ("DESIGN 5.2") point into
that document. Follow the steps in order. Update this plan before
diverging from it, and tag each step with its result when done (`[done]`,
`[done, deviated: ...]`).

Every step keeps the native build, the `wasm` preset and all existing
tests green. Existing tests that assert today's generic labels (e.g.
`"Set Field"`) are updated in the step that changes that label.

## Step 1: Value and name formatting helpers [done]

**Goal:** one formatter turns field values, keys and long labels into
short display text.

**Deliverables:**
- `src/editor/command_text.hpp/.cpp`: `format_value()`, `humanize_key()`,
  `ellipsize()`, `kMaxLabel` (96), plus `object_label(const object&)`
  (name, fallback collection key), `class_label(ns, klass)` (DisplayName
  without " Component") and `field_label(const dynamic&, key_t)`
  (DisplayName field attribute, fallback humanized key); DESIGN 5.2, 5.3.
- `src/editor/CMakeLists.txt` (or the editor source list): add the file.

**Tests (`src/editor/tests/test_command_text.cpp`):**
`CommandText.FloatsTrimTrailingZeros` (`96`, `0.5`, `1.333`);
`CommandText.Vec2AndColorAsTuples`; `CommandText.BoolsAsOnOff`;
`CommandText.StringsQuotedAndEllipsized`;
`CommandText.AtlasReferenceShowsImageName`;
`CommandText.ObjectsAndArraysAsBraces`;
`CommandText.HumanizeSnakeCase` (`move_speed` -> `Move Speed`);
`CommandText.EllipsizeKeepsUtf8Whole`;
`CommandText.FieldLabelPrefersDisplayName`;
`CommandText.ClassLabelDropsComponentSuffix`.

## Step 2: Descriptive labels on every command [done, deviated: label tests are in `test_undo_history.cpp` (`UndoHistoryTest.*Label*`), several DESIGN 5.2 rows per test]

**Goal:** every command on the stacks describes what it did in the
formats of DESIGN 5.2, captured once before it first runs.

**Deliverables:**
- `src/editor/editor_command.hpp/.cpp`: `history_kind` enum;
  `describe(ctx)`, `label()`, `capture_label(ctx)`, `kind()`,
  `child_labels()`/`child_count()` (DESIGN 5.1); a `describe()` and `kind()`
  override for every command; `group_command` children accessors.
- `src/editor/prefab_commands.hpp/.cpp`: same for the prefab commands.
- `src/editor/editor_manager.cpp`: `execute()` calls `capture_label()`
  before `redo()`; the locked-layer warning uses `describe(ctx)`;
  `undo_description()`/`redo_description()`/`*_descriptions()` return
  labels.
- Update tests that assert the old generic strings.

**Tests (`test_editor_manager.cpp`, `test_prefab_commands.cpp`):**
one test per DESIGN 5.2 row, e.g. `EditorCommandLabel.CreateObject`,
`.CreateTypedObjectUnderParent`, `.DeleteUsesNameBeforeRemoval`,
`.ReparentUnderObject`, `.ReparentToLayer`, `.Reorder`,
`.AddRemoveComponent`, `.SetComponentField`, `.RenameObject`,
`.HideShowObject`, `.LayerFieldLockVisible`, `.AssetFieldUsesFileName`,
`.MaterialShaderAndImage`, `.GizmoMoveRotateScale`,
`.OtherSetterAsSetField`, `.OtherMethodCall`, `.GroupKeepsLabel`,
`.PrefabCommands`; `EditorCommandLabel.StableAfterRename` (rename the
object after a set; the stacked label keeps the old name);
`EditorCommandLabel.KindPerCommand`;
`EditorManagerTest.LockedLayerWarningIsDescriptive`.

## Step 3: History snapshot, serial and channel [done, deviated: tests in `test_undo_history.cpp`; the snapshot also reports `total`, and a limited window keeps entries on both sides of the position]

**Goal:** `editor_manager` reports both stacks as one ordered list with
the current position, and announces every stack change.

**Deliverables:**
- `src/editor/editor_manager.hpp/.cpp`: `history_entry`,
  `history_snapshot`, `history(limit)`, `history_serial()`; bump the serial
  and send `"on_editor_history_changed"` from `execute()`, `undo()`,
  `redo()`, `end_group()`, `abort_group()`, `clear_history()` and the
  play-mode stop path (DESIGN 3.1, 3.3); class doc comment lists the new
  channel. The existing `undo_descriptions()`/`redo_descriptions()` stay.

**Tests (`test_editor_manager.cpp`):**
`EditorHistory.EmptyHasPositionZero`;
`EditorHistory.OrderIsOldestFirstThenNextRedo` (three executes, one undo:
entries in order, position 2); `EditorHistory.LimitKeepsEntriesNearPosition`
(`first_index` set, redo entries kept);
`EditorHistory.GroupHasChildren` (labels oldest first, capped at 10,
`child_count` exact); `EditorHistory.InGroupReported`;
`EditorHistory.SerialBumpsOnEveryStackChange` (each listed mutation bumps
once; a refused locked-layer execute does not);
`EditorHistory.ChannelSentOnEveryStackChange` (via
`tests/session_event_recorder.hpp`-style recording on the event manager).

## Step 4: Jump to a history position [done, deviated: tests in `test_undo_history.cpp`, refusals combined in `JumpRefusals`]

**Goal:** `jump_to()` moves to any position in one call, safely against a
stale view.

**Deliverables:**
- `src/editor/editor_manager.hpp/.cpp`: `jump_to(ctx, position,
  expected_serial)` (DESIGN 3.2): repeated undo/redo steps, one
  `on_editor_scene_changed` and one `on_editor_history_changed` at the
  end, revision bumped per step.

**Tests (`test_editor_manager.cpp`):**
`EditorHistoryJump.BackSeveralSteps` (scene field values equal those after
the same number of `undo()` calls); `EditorHistoryJump.ForwardIntoRedo`;
`EditorHistoryJump.ToInitialState`; `EditorHistoryJump.ToCurrentIsNoOp`;
`EditorHistoryJump.OutOfRangeRefused`; `EditorHistoryJump.StaleSerialRefused`;
`EditorHistoryJump.RefusedWhileGroupOpen`;
`EditorHistoryJump.OneEventPerJump`;
`EditorHistoryJump.RevisionCountsSteps`;
`EditorHistoryJump.NewActionAfterJumpClearsRedo`.

## Step 5: Save points [done, deviated: manager tests in `test_undo_history.cpp`; the shell also records an opened point when the app sets its `scene_path` on an empty history; MCP `load_scene` records one too]

**Goal:** every save and open records a stable point that the history can
jump back to.

**Deliverables:**
- `src/editor/editor_manager.hpp/.cpp`: `save_point`, `mark_saved()`,
  `is_saved()`, `history_snapshot::save_points`; drop points above the
  position on a redo-clearing `execute()`, on play-mode stop and on
  `clear_history()` (DESIGN 2, 3.4); serial bump and channel on every
  change.
- `src/editor/editor_shell.cpp`: `save_scene()` (Save and Save As) and
  `open_scene()` call `mark_saved()` after success; unsaved `*` in the
  status label from `is_saved()`.
- `src/editor/prefab_mode.cpp`: prefab save records a point.

**Tests (`test_editor_manager.cpp`, `test_editor_shell.cpp`):**
`EditorSavePoints.SaveRecordsPointAtPosition`;
`EditorSavePoints.SameFileSamePositionUpdatesTime`;
`EditorSavePoints.SaveAsAddsSecondPoint`;
`EditorSavePoints.NewActionAfterUndoDropsHigherPoints`;
`EditorSavePoints.JumpToPointRestoresSavedValues`;
`EditorSavePoints.IsSavedTracksPosition`;
`EditorSavePoints.ClearHistoryDropsPoints`;
`EditorSavePoints.PlayStopDropsPlayTimePoints`;
`EditorShellTest.SaveAndSaveAsRecordPoints`;
`EditorShellTest.OpenRecordsOpenedPoint`;
`EditorShellTest.FailedSaveRecordsNothing`;
`EditorShellTest.StatusShowsUnsavedMarker`.

## Step 6: Collapse [done, deviated: tests in `test_undo_history.cpp`, refusals combined in `CollapseRefusals`]

**Goal:** the history can be cut below any applied entry without changing
the scene.

**Deliverables:**
- `src/editor/editor_manager.hpp/.cpp`: `collapse_before(index,
  expected_serial)` (DESIGN 3.5): erase the bottom of the undo stack,
  shift save points, keep a point at the new base, drop the ones below.

**Tests (`test_editor_manager.cpp`):**
`EditorCollapse.DiscardsOlderEntriesKeepsChosen` (count returned, position
shifted, chosen entry still undoable, undo stops there);
`EditorCollapse.SceneUntouchedAndRevisionUnchanged`;
`EditorCollapse.ShiftsSavePoints`; `EditorCollapse.KeepsPointAtNewBase`;
`EditorCollapse.DropsPointsBelowBase`;
`EditorCollapse.RefusesRedoIndex`; `EditorCollapse.RefusesStaleSerial`;
`EditorCollapse.RefusesWhileGroupOpen`; `EditorCollapse.IndexZeroIsNoOp`.

## Step 7: Merging consecutive edits [done, deviated: wish has no gesture start/end events for these widgets, so the Inspector uses one constant merge id and a gesture lasts until anything else happens (DESIGN 6); a merged rename reads from the name before the gesture]

**Goal:** one gesture on one property is one history entry.

**Deliverables:**
- `src/editor/editor_command.hpp/.cpp`: `try_merge()` for
  `set_field_command`, `set_layer_field_command`,
  `set_asset_field_command` and pose-setter `call_method_command`
  (DESIGN 6).
- `src/editor/editor_manager.hpp/.cpp`: `execute(ctx, cmd, merge_id = 0)`;
  merge into the top of the undo stack when ids match and no group is
  open; remember the last merge id and clear it on undo/redo/jump/any
  non-merging execute; never merge when a save point sits at the current
  position.
- `src/editor/inspector_window.cpp`: one merge id per widget activation
  (and per name-box focus); new id on selection change.
- `spec/09_editor/DESIGN.md` section 2: note the merge rule and that
  Ctrl+Z undoes a whole drag.

**Tests:**
`EditorMerge.SameFieldSameIdMerges` (one entry; undo restores the
pre-gesture value; redo the last value); `EditorMerge.ZeroIdNeverMerges`;
`EditorMerge.DifferentIdDoesNotMerge`; `EditorMerge.DifferentFieldOrTargetDoesNotMerge`;
`EditorMerge.UndoBetweenBreaksMerging`; `EditorMerge.SaveBetweenBreaksMerging`; `EditorMerge.LabelTakesNewValue`;
`EditorMerge.NotInsideGroup`;
`InspectorWindowTest.DragOnNumberIsOneHistoryEntry` (several `"changed"`
events on one field widget, then another field: two entries);
`InspectorWindowTest.TypingNameIsOneRename`.

## Step 8: History panel [done, deviated: rows are `TableRow`s in a scrolling `Table` and the wish field is `TableRow.background_color` (DESIGN 4.5); the confirmation is an inline bar, not a MessageBox; no icons were missing]

(Preceded by the wish change below, committed in wish and pulled in by a
submodule bump.)

**wish deliverables:** `src/ui/ui_elements/table.cpp`: `TableRow`
`background_color` (+ `_light`/`_dark`) fields;
`src/imgui/imgui_ui_renderer.cpp` `render_table()`: fill the row when set
(DESIGN 4.5); wish `CHANGELOG.md`.
**wish tests:** `ImguiRendererTest.TableRowBackgroundColorFillsTheRow`
(the row color is drawn when set and absent otherwise; existing renderer
tests stay green).


**Goal:** a standalone `HistoryWindow` lists the history, highlights the
current row, grays redo rows and jumps on click.

**Deliverables:**
- `src/editor/history_window.hpp/.cpp`: `history_window` form registered as
  `"HistoryWindow"` (DESIGN 4.1-4.4): toolbar (Undo, Redo, step count,
  Clear History with confirmation), stamped `Selectable` rows with icon,
  label, tooltip, current-row selection, disabled text color for redo
  rows, save rows (tinted `background_color` band, accent icon and text,
  fainter and gray above current, click jumps to the point), `Opened`/"Initial state" and "... N older steps" rows, toolbar
  Collapse and per-row "Collapse Older History" context item with
  confirmation, saved/unsaved status, rebuild on
  `on_editor_history_changed` when the serial changed, scroll-to-current.
- `src/editor/editor_icons.cpp`: any missing icons from DESIGN 4.2.
- Server registration next to `register_log_window()`.

**Tests (`src/editor/tests/test_history_window.cpp`):**
`HistoryWindowTest.EmptyShowsOnlyInitialStateSelected`;
`HistoryWindowTest.RowsNewestFirst`;
`HistoryWindowTest.ExactlyOneRowSelected`;
`HistoryWindowTest.RedoRowsUseDisabledColor` (and applied rows do not);
`HistoryWindowTest.ClickRowJumps` (undo depth after click);
`HistoryWindowTest.ClickRedoRowRedoes`;
`HistoryWindowTest.ClickInitialStateUndoesAll`;
`HistoryWindowTest.StaleClickIgnoredAndRebuilds` (execute between build
and click);
`HistoryWindowTest.GroupTooltipListsChildren`;
`HistoryWindowTest.OlderStepsRowWhenOverLimit`;
`HistoryWindowTest.ClicksIgnoredWhileGroupOpen`;
`HistoryWindowTest.ToolbarUndoRedoClear`;
`HistoryWindowTest.SaveRowAboveItsCommand`;
`HistoryWindowTest.SaveRowHasBackgroundBand` (command rows have none);
`HistoryWindowTest.SaveRowAboveCurrentIsGrayed`;
`HistoryWindowTest.ClickSaveRowJumpsToPoint`;
`HistoryWindowTest.OpenedBottomRow`;
`HistoryWindowTest.ContextCollapseKeepsSceneAndCutsHistory`;
`HistoryWindowTest.ToolbarCollapseKeepsCurrentCommand`;
`HistoryWindowTest.CollapseDisabledOnRedoRows`;
`HistoryWindowTest.StatusShowsSavedUnsaved`;
`HistoryWindowTest.RebuildsOnlyWhenSerialChanged`.

## Step 9: EditorShell integration [done]

**Goal:** the History panel is part of the default workspace.

**Deliverables:**
- `src/editor/editor_shell.hpp/.cpp`: `history_` panel
  (`make_panel<history_window>("HistoryWindow"_key, "history")`), a tab in
  the Inspector area (Inspector focused), Window > History item,
  `kEditorDockLayoutVersion` 3 -> 4.
- `spec/21_editor_ux/DESIGN.md` sections 3 and 3.2: add the panel and menu
  item.

**Tests (`test_editor_shell.cpp`):**
`EditorShellTest.HistoryPanelDockedWithInspector`;
`EditorShellTest.WindowMenuTogglesHistory`;
`EditorShellTest.LayoutVersionIsFour`;
`EditorShellTest.UndoMenuShowsDescriptiveLabel`.

## Step 10: MCP [done, deviated: the batch refusal is the existing editor-tool rule (`invalid_argument`, "cannot run inside a batch"); tests are `McpTest.*` in `test_mcp.cpp`]

**Goal:** AI agents can read the whole history, jump to any state or save
point, and collapse.

**Deliverables:**
- `src/mcp/tools_read.cpp`: `get_undo_history` returns `serial`,
  `position`, `first_index`, `in_group`, `entries[]` and `save_points[]`
  as in DESIGN 7, keeping the `undo`/`redo` lists.
- `src/mcp/tools_write.cpp` (+ registry): `jump_to_history {position |
  save_point, serial?}`, `collapse_history {before_index, serial?}`
  (described as destructive), `save_scene` records a point and returns it;
  errors `invalid_argument`/`not_found`/`conflict`/`busy`; both new tools
  refused inside `batch`.
- `docs/mcp.md`: document the tools.

**Tests (`src/mcp/tests/`):**
`McpUndoHistory.ReportsEntriesSavePointsAndPosition`;
`McpUndoHistory.EntriesOldestFirstWithAppliedFlag`;
`McpUndoHistory.IncludeChildren`;
`McpJumpToHistory.MovesToPosition`; `McpJumpToHistory.MovesToSavePoint`;
`McpJumpToHistory.UnknownSavePointNotFound`;
`McpJumpToHistory.OutOfRange`; `McpJumpToHistory.StaleSerialConflict`;
`McpJumpToHistory.BusyInBatch`;
`McpCollapseHistory.DiscardsOlder`; `McpCollapseHistory.RefusesRedoIndex`;
`McpSaveScene.ReturnsAndRecordsSavePoint`.

## Step 11: Visual check and documentation [done, deviated: driven over MCP (`genie --mcp_port` + `--screenshot`, editor mode, `sdl3_gl` offscreen) instead of `genie.Session` clicks, with the History tab focused by a temporary local edit; it found two bugs, both fixed with tests: the server's editor pump did not deliver the history channel (the panel never refreshed in the app), and the theme's selection highlight was too faint and hid the current-row band (the current row now has its own band, DESIGN 4.1). It also led to single-change MCP calls being labelled by their change (DESIGN 7). No wish automation gotcha to record]

**Goal:** the panel is verified in the running app and documented.

**Deliverables:**
- Automation check (native `sdl3_gl`): open the demo hub in the editor, make three edits
  (move an object with the gizmo, rename it), Save, add a component, Save
  As a second file, undo once; screenshot the History panel; confirm the
  current row is highlighted, the add-component row and the second save
  row are grayed above it, clicking the first save row restores the saved
  state, and Collapse on the rename row leaves two entries. Record any automation gotcha in
  `extern/wish/docs/automation.md` per wish's `CLAUDE.md`.
- `README.md`: one short paragraph for the History panel (link to this
  spec); `spec/09_editor/DESIGN.md` section 2: labels, snapshot, jump,
  channel; `spec/INDEX.md` row status.

**Tests:** the automation script's assertions above (tree contains
`HistoryWindow` rows in the expected order and selection state).

## Completion Criteria

- Every command type produces the DESIGN 5.2 label; no stacked command
  shows a generic label in the editor.
- The History panel lists the full history newest-first with exactly one
  highlighted current row and grayed, clickable redo rows; clicking any
  row or "Initial state" reaches the same scene state as the equivalent
  number of Ctrl+Z/Ctrl+Y presses.
- A stale click (history changed since the panel was built) changes
  nothing.
- Dragging an Inspector number or typing a name yields one history entry.
- Every Save, Save As and Open shows a save row; clicking it restores the
  scene state written to that file; a new action drops the save rows it
  makes unreachable.
- Collapse discards exactly the older entries without changing the scene.
- MCP exposes the full stack, save points and position, and can jump and
  collapse.
- All tests listed above pass; existing editor, MCP and prefab tests pass;
  `wasm` preset builds.
