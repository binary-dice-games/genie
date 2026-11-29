# 28_undo_history — implementation plan

Implements [DESIGN.md](DESIGN.md): descriptive command labels, the
`editor_manager` history snapshot/jump API, edit merging, the History
panel and the MCP additions. Section references ("DESIGN 5.2") point into
that document. Follow the steps in order. Update this plan before
diverging from it, and tag each step with its result when done (`[done]`,
`[done, deviated: ...]`).

Every step keeps the native build, the `wasm` preset and all existing
tests green. Existing tests that assert today's generic labels (e.g.
`"Set Field"`) are updated in the step that changes that label.

## Step 1: Value and name formatting helpers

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

## Step 2: Descriptive labels on every command

**Goal:** every command on the stacks describes what it did in the
formats of DESIGN 5.2, captured once before it first runs.

**Deliverables:**
- `src/editor/editor_command.hpp/.cpp`: `history_kind` enum;
  `description()` (non-virtual), `describe(ctx)`, `capture_label(ctx)`,
  `kind()`, `child_descriptions()`/`child_count()`,
  `generic_description()` (DESIGN 5.1); a `describe()` and `kind()`
  override for every command; `group_command` children accessors.
- `src/editor/prefab_commands.hpp/.cpp`: same for the prefab commands.
- `src/editor/editor_manager.cpp`: `execute()` calls `capture_label()`
  before `redo()`; the locked-layer warning uses `describe(ctx)`.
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

## Step 3: History snapshot, serial and channel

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

## Step 4: Jump to a history position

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

## Step 5: Merging consecutive edits

**Goal:** one gesture on one property is one history entry.

**Deliverables:**
- `src/editor/editor_command.hpp/.cpp`: `try_merge()` for
  `set_field_command`, `set_layer_field_command`,
  `set_asset_field_command` and pose-setter `call_method_command`
  (DESIGN 6).
- `src/editor/editor_manager.hpp/.cpp`: `execute(ctx, cmd, merge_id = 0)`;
  merge into the top of the undo stack when ids match and no group is
  open; remember the last merge id and clear it on undo/redo/jump/any
  non-merging execute.
- `src/editor/inspector_window.cpp`: one merge id per widget activation
  (and per name-box focus); new id on selection change.
- `spec/09_editor/DESIGN.md` section 2: note the merge rule and that
  Ctrl+Z undoes a whole drag.

**Tests:**
`EditorMerge.SameFieldSameIdMerges` (one entry; undo restores the
pre-gesture value; redo the last value); `EditorMerge.ZeroIdNeverMerges`;
`EditorMerge.DifferentIdDoesNotMerge`; `EditorMerge.DifferentFieldOrTargetDoesNotMerge`;
`EditorMerge.UndoBetweenBreaksMerging`; `EditorMerge.LabelTakesNewValue`;
`EditorMerge.NotInsideGroup`;
`InspectorWindowTest.DragOnNumberIsOneHistoryEntry` (several `"changed"`
events on one field widget, then another field: two entries);
`InspectorWindowTest.TypingNameIsOneRename`.

## Step 6: History panel

**Goal:** a standalone `HistoryWindow` lists the history, highlights the
current row, grays redo rows and jumps on click.

**Deliverables:**
- `src/editor/history_window.hpp/.cpp`: `history_window` form registered as
  `"HistoryWindow"` (DESIGN 4.1-4.4): toolbar (Undo, Redo, step count,
  Clear History with confirmation), stamped `Selectable` rows with icon,
  label, tooltip, current-row selection, disabled text color for redo
  rows, "Initial state" and "... N older steps" rows, rebuild on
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
`HistoryWindowTest.RebuildsOnlyWhenSerialChanged`.

## Step 7: EditorShell integration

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

## Step 8: MCP

**Goal:** agents see the position and can jump in history.

**Deliverables:**
- `src/mcp/tools_read.cpp`: `get_undo_history` adds `position` and
  `serial` (DESIGN 7).
- `src/mcp/tools_write.cpp` (+ registry): `jump_to_history {position,
  serial?}` with `invalid_argument`/`conflict`/`busy` errors.
- `docs/mcp.md`: document both.

**Tests (`src/mcp/tests/`):**
`McpUndoHistory.ReportsPositionAndSerial`;
`McpJumpToHistory.MovesToPosition`; `McpJumpToHistory.OutOfRange`;
`McpJumpToHistory.StaleSerialConflict`; `McpJumpToHistory.BusyInGroup`.

## Step 9: Visual check and documentation

**Goal:** the panel is verified in the running app and documented.

**Deliverables:**
- Automation check (native `sdl3_gl` via `genie.Session`, or
  `web_deferred`): open the demo hub in the editor, make three edits
  (move an object with the gizmo, rename it, add a component), undo once;
  screenshot the History panel; confirm the current row is highlighted,
  the add-component row is grayed above it, and clicking "Initial state"
  restores the scene. Record any automation gotcha in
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
- `get_undo_history` reports the position; `jump_to_history` works and
  reports its errors.
- All tests listed above pass; existing editor, MCP and prefab tests pass;
  `wasm` preset builds.
