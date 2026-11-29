# 28_undo_history — History panel and descriptive command labels

Builds on the editor's command model (`spec/09_editor/DESIGN.md` section 2)
and the docked workspace (`spec/21_editor_ux/DESIGN.md` sections 3 and 10).
Section numbers below refer to this document unless a path is given.

## 1. Purpose and scope

The editor already keeps an undo stack and a redo stack per session
(`editor_manager`), but the only way to see them is the Edit menu's
"Undo *X*" / "Redo *X*" labels, which show one entry each. And those
labels say little: most commands describe themselves as `"Set Field"`,
`"Call Method"` or `"Remove Object"`, so even the one visible entry does
not tell the user *what* will be undone.

This project adds:

1. A **History panel** (`HistoryWindow`) docked in the EditorShell that
   lists the whole undo/redo history as one stack: newest at the top, the
   current state highlighted, and the redoable commands above it grayed
   out. Clicking any row moves the scene to the state right after that
   command (undoing or redoing as many steps as needed), and a bottom
   "Initial state" row undoes everything.
2. **Descriptive command labels**: every command names the object,
   component, field and value it changes (`Move "Player" to (120, 48)`,
   `Set "Lamp" Light.Radius = 96`, `Add Rigidbody to "Crate"`), so both the
   panel and the existing Edit-menu/toolbar labels become readable.
3. **Edit merging**: consecutive edits of the same property in one gesture
   (dragging a number, typing a name) become one history entry, so the
   panel is not flooded by one row per frame or keystroke.
4. An `editor_manager` **history snapshot and jump API** the panel uses,
   also exposed to MCP (`get_undo_history` gains the current index,
   a new `jump_to_history` tool).

### 1.1 Not in scope

- Branching history (keeping redo entries after a new action). A new
  action still clears the redo stack (`spec/09_editor/DESIGN.md` section 2).
- Persisting history across sessions or scene loads (`clear_history()`
  keeps its meaning).
- Expanding a group's child commands inline as tree rows (a tooltip lists
  them, section 4.3); selection changes in history (selection stays
  untracked, `spec/09_editor/DESIGN.md` "Selection is not undo-tracked").
- A history size limit. The stacks stay unbounded; only the panel caps the
  rows it builds (section 4.4).

### 1.2 Files owned or changed

- New: `src/editor/history_window.{hpp,cpp}`,
  `src/editor/command_text.{hpp,cpp}`,
  `src/editor/tests/test_history_window.cpp`,
  `src/editor/tests/test_command_text.cpp`.
- Changed: `src/editor/editor_command.{hpp,cpp}`,
  `src/editor/prefab_commands.{hpp,cpp}`,
  `src/editor/editor_manager.{hpp,cpp}`,
  `src/editor/editor_shell.{hpp,cpp}` (panel, Window menu item, dock
  layout), `src/editor/inspector_window.cpp` (merge hints),
  `src/imgui/genie_ui_renderer.cpp` (gizmo labels only, through
  `call_method_command`), `src/mcp/tools_read.cpp`, `src/mcp/tools_write.cpp`,
  `docs/mcp.md`, `spec/09_editor/DESIGN.md`, `spec/21_editor_ux/DESIGN.md`.

## 2. History model

The panel shows one ordered list built from the two stacks:

```
index  row                                  state
  5    redo_stack[0]   (oldest redo)        grayed   <- top of the panel
  4    redo_stack[1]
  3    redo_stack[2]   (next redo)          grayed
  2    undo_stack[2]   (last applied)       CURRENT  <- highlighted
  1    undo_stack[1]
  0    undo_stack[0]
  -    "Initial state"                       (current when undo_depth == 0)
```

- **Position** is the undo depth the scene is at: `undo_depth()`. Row *i*
  (0-based from the bottom command) means "the state after command *i*",
  so jumping to row *i* means reaching undo depth *i + 1*; the "Initial
  state" row is depth 0.
- **Current** is the row at depth `undo_depth()`: the last applied command,
  or "Initial state" when nothing is applied. Exactly one row is current.
- **Redoable** rows are those above the current one. They are grayed out
  but stay clickable: clicking one redoes up to and including it.
- **Undone-to** rows below the current one look normal: they are applied.

*Why newest on top:* the request (and the stack metaphor) puts redoable
commands "on top of" the current one. Photoshop lists oldest-first; Unity's
Undo History lists newest-first. Newest-first also keeps the most relevant
rows at the top of a short panel without auto-scrolling.

An **open command group** (`begin_group()` until `end_group()`, used by MCP
batches and object templates) is not on either stack yet. The snapshot
reports `in_group = true`; the panel shows the stacks as they are and
disables jumping until the group closes (section 3.2).

## 3. `editor_manager` API

### 3.1 Snapshot

```cpp
struct history_entry {
  std::string description;              ///< Full label (section 5).
  history_kind kind;                    ///< Icon category (section 4.2).
  std::vector<std::string> children;    ///< Group children's labels, oldest
                                        ///< first, at most kMaxGroupChildren.
  size_t child_count = 0;               ///< All children (0: not a group).
};

struct history_snapshot {
  std::vector<history_entry> entries;   ///< index 0 = oldest applied command,
                                        ///< then the redo stack, next redo first.
  size_t position = 0;                  ///< undo_depth(): entries [0, position) are applied.
  size_t first_index = 0;               ///< index of entries[0] when the snapshot was
                                        ///< limited (older entries omitted).
  uint64_t serial = 0;                  ///< history_serial() the snapshot was taken at.
  bool in_group = false;
};

/// @brief Both stacks as one list; at most @p limit entries, keeping the
///        ones nearest the current position (all redo entries first, then
///        the newest undo entries).
history_snapshot history(size_t limit) const;

/// @brief Monotonic counter bumped by every change to either stack:
///        execute, undo, redo, end_group, abort_group, clear_history, and
///        the play-mode stop that drops play-time edits.
uint64_t history_serial() const;
```

`history()` takes the undo and redo stacks' read locks together (undo
first, the order every writer uses), so `position` and `entries` always
agree. `history_kind` and the child list come from new virtuals on
`editor_command` (section 5.1).

*Why a separate serial, not `revision()`:* `revision()` counts scene
changes and MCP clients rely on that meaning (`spec/22_mcp_server`). Stack
changes that leave the scene untouched (`end_group()`, `clear_history()`)
must still refresh the panel, so they bump only `history_serial()`.

### 3.2 Jump

```cpp
/// @brief Undo or redo until undo_depth() == @p target_position.
/// @param expected_serial  history_serial() the caller's view was built
///        from; if it no longer matches, nothing happens.
/// @return false (no-op) if the serial is stale, a group is open,
///         @p target_position > undo_depth() + redo_depth(), or the
///         position is already current.
bool jump_to(context& ctx, size_t target_position, uint64_t expected_serial);
```

- Runs the same per-command `undo()`/`redo()` steps as Ctrl+Z/Ctrl+Y, in
  order (undo newest first; redo next-redo first), so every command's
  contract (re-resolve its target, prefab override marks, quad-tree dirty
  marks) holds unchanged. `revision()` is bumped once per step, as if the
  user had pressed the shortcut that many times.
- Publishes **one** `on_editor_scene_changed` and one
  `on_editor_history_changed` at the end, not one per step, so panels
  rebuild once.
- Locked layers are not checked, the same as plain undo/redo
  (`spec/09_editor/DESIGN.md` section 3, "Layer visibility and lock").
- In play mode it behaves like the shortcuts do today: nothing stops it
  from moving past the point where play started, and Stop still drops the
  entries recorded while playing (section 3.3).

*Why `expected_serial`:* the panel's rows are built when an event drains,
but an MCP tool call (or another panel) may change the stacks before the
user's click is dispatched. Without the check, the click would land on a
different command than the row the user saw. A stale click is ignored and
the panel rebuilds from the fresh snapshot.

### 3.3 New channel

`"on_editor_history_changed"_key` (payload-free) is sent after every
`history_serial()` bump, enqueue-only like the other editor channels
(`spec/09_editor/DESIGN.md` "Event delivery is enqueue-only").
`execute()`/`undo()`/`redo()` keep sending `on_editor_scene_changed` too;
subscribers of either channel need no changes. `clear_history()` and the
play-mode stop path now also send it (today they send nothing or only the
scene event).

## 4. History panel (`HistoryWindow`)

### 4.1 Layout

A `wish::form` registered as `"HistoryWindow"` in the `"genie"` namespace,
built like `log_window` (JSON layout, rows stamped at runtime), and docked
by the EditorShell:

```
Window "History"
├─ toolbar (HBox): [Undo] [Redo]   "12 steps"          [Clear History]
└─ list (ScrollChild, fills the panel)
   ├─ row  (Selectable, full width)  [icon] Move "Player" to (120, 48)      grayed
   ├─ row                            [icon] Set "Lamp" Light.Radius = 96     CURRENT
   ├─ row                            [icon] Add Rigidbody to "Crate"
   └─ row                            [icon] Initial state
```

- Each row is a `Selectable` (wish) with a leading icon (`genie_icon()` /
  `wish_icon()`, `spec/21_editor_ux/DESIGN.md` section 9) and the label.
  The current row has `selected = true` (the theme's accent highlight);
  only it is selected.
- Redoable rows draw their icon and text in the theme's disabled text
  color (`text_color` set from the `"genie"` theme's `TextDisabled`),
  without being disabled, so they stay clickable and keep their tooltip.
- A row's tooltip holds the full label (labels are capped, section 5.3),
  and for a group the child labels, one per line, plus "... and N more"
  when `child_count > kMaxGroupChildren` (10).
- The toolbar's Undo/Redo buttons call `editor_manager::undo()`/`redo()`
  and mirror the toolbar's enabled state; "Clear History" asks for
  confirmation (wish `MessageBox`), then calls `clear_history()`. The
  step count is `undo_depth() + redo_depth()`.
- The "Initial state" label is "Initial state" for a scene loaded from a
  file or created empty; the EditorShell does not track which, so the text
  is fixed.

Docking: the panel is a tab in the Inspector's area, Inspector focused
(`area({"inspector", "history"}, "inspector")` in
`editor_shell.cpp`), and has a Window > History menu item
(`genie_icon("history")`). The layout version
(`kEditorDockLayoutVersion`) goes from 3 to 4 so existing users get the
new tab (wish `docs/dock-layout.md`, "Versioning and re-applying").

*Why the Inspector area:* the list is tall and narrow like the Inspector;
the bottom area (Assets/Navigation/Log) is wide and short. Unity users
open History as a floating window; tabbing it keeps the default layout
free of overlap (21's goal 1).

### 4.2 Icons by kind

`history_kind` is a small closed enum; each command reports one:

| Kind | Commands | Icon |
|---|---|---|
| `create` | create/duplicate object, create scene/material, instantiate prefab | `add` |
| `remove` | remove object, remove component | `delete` |
| `component` | add component | `extension` |
| `transform` | move/rotate/scale (gizmo `call_method_command` on a pose setter) | `open_with` / `rotate_right` / `fit_screen` |
| `hierarchy` | reparent, reorder | `account_tree` |
| `property` | set field, set layer field, set asset field, material shader/image | `edit` |
| `prefab` | create/apply/revert/unpack prefab | `deployed_code` |
| `group` | `group_command` (MCP batches show `smart_toy` when the label starts with "AI:") | `stacks` |
| `other` | any other method call | `bolt` |

Missing icons are added to genie's Material Symbols set
(`src/editor/editor_icons.cpp`, `spec/21_editor_ux/DESIGN.md` section 9.2).

### 4.3 Interaction

| Action | Effect |
|---|---|
| Click a command row | `jump_to(ctx, index + 1, serial)` |
| Click "Initial state" | `jump_to(ctx, 0, serial)` |
| Click the current row | nothing |
| Hover a row | tooltip: full label, group children |
| Ctrl+Z / Ctrl+Y anywhere | unchanged; the panel follows via the event |

While `in_group` is true every row's click is ignored and the panel shows
"Applying..." in place of the step count. A jump never changes the
selection; objects that no longer exist simply stop resolving, as after a
plain undo.

### 4.4 Refresh and size

The panel subscribes to `on_editor_history_changed` and rebuilds its rows
when `history_serial()` differs from the serial it last built from (the
log panel's "skip when unchanged" pattern, `spec/09_editor/DESIGN.md`
section 6b). It builds at most `kMaxRows` (500) entries from
`history(kMaxRows)`; when entries were omitted, a non-clickable
"... N older steps" row sits just above "Initial state", and the "Initial
state" row is then also non-clickable (jumping past rows the user cannot
see is still possible with repeated Ctrl+Z).

On rebuild the panel keeps its scroll position unless the current row left
the visible range, then scrolls it into view (`ScrollChild.scroll_to`, or
the wish equivalent used by the Hierarchy's frame-selected).

*Why rebuild whole rows:* histories are short (tens to hundreds of rows);
diffing rows adds state for no visible gain, and the Log panel already
rebuilds 500 rows this way at 10 Hz.

## 5. Descriptive labels

### 5.1 `editor_command` additions

```cpp
class editor_command {
 public:
  /// Existing: the label. Now returns the label captured by
  /// capture_label(), or the generic text (today's) if none was captured.
  std::string description() const;

  /// Builds the descriptive label (section 5.2) from the current state.
  /// Called before the command mutates anything. Default: generic text.
  virtual std::string describe(context& ctx) const;

  /// Caches describe(ctx) as the label (first call only).
  void capture_label(context& ctx);

  /// Icon category for the History panel (section 4.2). Default: other.
  virtual history_kind kind() const { return history_kind::other; }

  /// Child commands' labels, oldest first (groups only). Default: none.
  virtual std::vector<std::string> child_descriptions(size_t limit) const { return {}; }
  virtual size_t child_count() const { return 0; }

  /// Merge support (section 6). Default: never merges.
  virtual bool try_merge(const editor_command& next) { return false; }

 protected:
  /// Generic label used before capture (today's description() text).
  virtual std::string generic_description() const = 0;

 private:
  std::string label_;
};
```

`editor_manager::execute()` calls `cmd->capture_label(ctx)` right before
`cmd->redo(ctx)`, so every command on either stack has a label that
describes the state before it ran (a removed object's name, a field's
target). The locked-layer refusal message uses `describe(ctx)` too.
Commands run directly (some unit tests) keep the generic text. Each
subclass's current `description()` override becomes
`generic_description()`; `group_command` returns its label from both.

*Why capture once, before the first run:* constructors do not have the
context, so they only know ids. Re-resolving names each time the panel
rebuilds would cost a lookup per row and would change labels as objects
get renamed, which makes history harder to follow (Photoshop and Unity
keep the original label too). A removed object's name must be read before
it is removed anyway. Capturing in `execute()` instead of in each
`redo()` keeps the twenty `redo()` bodies unchanged.

### 5.2 Label formats

Names come from the object's `"name"` field (fallback: its collection key),
component and asset classes from their `DisplayName` class attribute
(`class_display_name()`, `editor_icons.cpp`) with a trailing " Component"
dropped, and fields from their `DisplayName` field attribute (fallback: the
key humanized, `move_speed` -> `Move Speed`).

| Command | Label |
|---|---|
| `create_object_command` | `Create "Enemy"`; non-plain class: `Create Light "Lamp"`; nested: `Create "Eye" under "Enemy"` |
| `remove_object_command` | `Delete "Enemy"` |
| `duplicate_object_command` | `Duplicate "Enemy"` |
| `reparent_object_command` | `Move "Eye" under "Head"`; to a layer root: `Move "Eye" to layer "Background"`; same parent with an order: `Reorder "Eye"` |
| `add_component_command` | `Add Rigidbody to "Crate"` |
| `remove_component_command` | `Remove Rigidbody from "Crate"` |
| `set_field_command` | `Set "Lamp" Light.Radius = 96`; object field: `Set "Lamp" Depth = 2`; `"name"`: `Rename "Lamp" to "Torch"`; `"visible"` bool: `Hide "Lamp"` / `Show "Lamp"` |
| `set_layer_field_command` | `Set layer "World" Camera Distance = 2`; `"visible"`: `Hide/Show layer "World"`; `"locked"`: `Lock/Unlock layer "World"` |
| `set_asset_field_command` | `Set material "hero.mat" Roughness = 0.5` (nested field names its own key, not the container) |
| `set_material_shader_command` | `Set material "hero.mat" shader to "lit"` |
| `set_material_image_command` | `Set material "hero.mat" image to "hero_idle"` |
| `call_method_command` on a pose setter | `Move "Player" to (120, 48)`, `Rotate "Player" to 45 deg`, `Scale "Player" to (2, 2)` |
| `call_method_command`, other `set_<field>` | as `set_field_command` |
| `call_method_command`, other | `Call Animation.play on "Hero"` |
| `group_command` | its label (`AI: two objects`, `Create Torch`), unchanged |
| `create_scene_command` / `create_material_command` | `Create scene "level2"` / `Create material "hero.mat"` |
| `instantiate_prefab_command` | `Instantiate prefab "tree.prefab"` |
| `create/apply/revert/unpack_prefab_command` | `Create prefab "tree.prefab" from "Tree"`, `Apply overrides of "Tree"`, `Revert overrides of "Tree"`, `Unpack "Tree"` (`Unpack "Tree" completely`) |

Asset paths show their file name only (`materials/hero.mat` -> `hero.mat`);
the tooltip holds the full label, which uses the full path.

The Edit menu and toolbar keep their current wording (`&Undo <label>`,
`Undo <label> (Ctrl+Z)`) and so improve with no change.

### 5.3 Value formatting (`command_text.hpp`)

```cpp
/// @brief Short display text of one field value; never throws.
std::string format_value(const bison::field& f);
/// @brief "move_speed" -> "Move Speed".
std::string humanize_key(std::string_view key);
/// @brief Cuts @p s to @p max chars with "..." (UTF-8 safe).
std::string ellipsize(std::string s, size_t max);
```

- Floats: up to 3 decimals, trailing zeros trimmed (`96`, `0.5`, `1.333`).
- `vec2`/vectors of up to 4 numbers: `(120, 48)`; colors the same
  (`(1, 0.5, 0, 1)`).
- Bools: `on` / `off`; integers as is; keys: their registered name.
- Strings: quoted, ellipsized to 32 chars; atlas references show the image
  name (`atlas.png#hero_idle` -> `"hero_idle"`).
- Objects/arrays: `{...}`; empty or unknown: `-`.
- Whole labels are ellipsized to `kMaxLabel` (96) chars; the tooltip gets
  the uncut text.

The helpers live apart from `editor_command.cpp` so the panel, MCP and
tests share one formatter and its tests stay small.

## 6. Merging consecutive edits

A drag on an Inspector number, a color-picker drag and typing in the name
box send one edit per frame or keystroke today, which would fill the panel
with near-identical rows. `editor_manager::execute()` therefore offers the
new command to the top of the undo stack first:

```cpp
// in execute(), after cmd->redo(ctx), when not in a group:
if (!undo->empty() && merge_allowed && undo->back()->try_merge(*cmd)) {
  // cmd is dropped; the stacked command now redoes to cmd's value.
}
```

- `try_merge()` succeeds only for the **same command type, target and
  field** (`set_field_command`: object id, component class, field key;
  `set_layer_field_command`, `set_asset_field_command`,
  `call_method_command` with the same pose setter likewise). The kept
  command keeps its original *old* value and takes the new command's *new*
  value and label, so one undo returns to the value before the gesture.
- **Gesture boundary:** callers tag commands with a merge id
  (`execute(ctx, std::move(cmd), merge_id)`); merging needs equal non-zero
  ids. The Inspector uses one id per widget activation: it starts a new id
  when a widget becomes active (wish emits `"changed"` while dragging and
  the widget's activation ends the drag) and when the selection changes;
  the name box uses one id per focus. Anything else passes 0 (never
  merges). An `undo()`/`redo()`/`jump_to()` or any other `execute()` in
  between also ends merging, because the top of the stack is then a
  different command.
- A merge bumps `revision()` and `history_serial()` like an execute (the
  scene and the top label changed).

*Why an explicit merge id, not a time window:* a time window (Unity groups
by frame, Godot's `MERGE_ENDS` by action) would make tests timing-
dependent and would merge two quick, separate edits of the same field. The
widget already knows where a gesture starts; passing that down is
deterministic.

*Consequence:* Ctrl+Z after a slider drag now undoes the whole drag instead
of one frame of it. That is the behavior both reference editors have and
is recorded as a change in `spec/09_editor/DESIGN.md` section 2.

The transform gizmo already pushes one command per drag
(`spec/09_editor/DESIGN.md` section 5) and is unaffected.

## 7. MCP

- `get_undo_history` returns, in addition to today's `undo`/`redo` label
  lists, `position` (undo depth) and `serial`. The label lists use the new
  descriptive labels; their shape is unchanged.
- New write tool `jump_to_history {position, serial?}`: calls `jump_to()`
  (with the current serial when none is given) outside any group (it is
  not itself undoable: it moves through history). Returns the same fields
  as `undo`/`redo` (`revision`, `undo_label`, `redo_label`) plus
  `position`. Errors: `invalid_argument` (out of range), `conflict` (stale
  serial), `busy` (group open).

`docs/mcp.md` lists the tool.

## 8. Constraints and invariants

- Every history change goes through `editor_manager`; the panel never
  touches the stacks or commands directly, and never keeps a pointer to a
  command (the snapshot copies labels).
- `jump_to()` is equivalent to the same number of `undo()`/`redo()` calls
  for the scene state; only event and revision bookkeeping differ.
- Exactly one row is current; redoable rows are exactly the rows above it.
- Labels never change after a command's first run, except through a merge
  (section 6).
- The panel holds no session lock of its own: it runs in dispatch (session
  write lock held) or in its event handler, like the other panels
  (`CLAUDE.md` "Session threading model").

## 9. Testing

- `test_command_text.cpp`: `format_value`/`humanize_key`/`ellipsize`
  cases from section 5.3.
- `test_editor_manager.cpp`: each command's label (section 5.2 rows),
  label stable after rename, `history()` order/position/limit, serial bumps
  for each mutation, `jump_to()` back/forward/to 0/stale serial/group open,
  one event per jump, merge rules (same/different target, field, merge id;
  undo between breaks merging; merged undo restores the pre-gesture value).
- `test_history_window.cpp`: rows match the snapshot (count, order, the
  "Initial state" row), exactly one selected row, redo rows use the
  disabled color, clicking a row/"Initial state" jumps, a stale click is
  ignored and the panel rebuilds, group tooltip, "... N older steps" row.
- `test_editor_shell.cpp`: the panel exists, Window > History toggles it,
  layout version 4 places it with the Inspector.
- MCP tests: `get_undo_history` position/serial, `jump_to_history`
  success and each error.
- Automation (native SDL3 or `web_deferred`): screenshot of the panel
  after a few edits and one undo, showing the highlight and grayed rows.
