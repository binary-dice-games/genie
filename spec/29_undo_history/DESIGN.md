# 29_undo_history — History panel, save points and descriptive command labels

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
4. **Save points**: every save (Save, Save As, MCP `save_scene`) marks the
   position it saved as a stable point, shown as a `Saved "level1.scene"`
   row. Each Save As adds its own row, so the user can roll back to any
   state that was written to a file. Opening a file marks the initial
   state the same way.
5. **Collapse**: discard every history entry older than a chosen row, so
   the user can drop actions they no longer want to keep.
6. An `editor_manager` **history snapshot, jump, save-point and collapse
   API** the panel uses, all exposed to AI agents over MCP: read the whole
   stack (entries, save points, current position), jump to any state,
   collapse.

Persisting the history to a file in the project, so it survives a
restart, was investigated (section 10). It is feasible but is left to a
follow-up project; section 10 records the analysis and the recommended
design.

### 1.1 Not in scope

- Branching history (keeping redo entries after a new action). A new
  action still clears the redo stack (`spec/09_editor/DESIGN.md` section 2).
- Persisting history across runs (investigated in section 10, deferred).
  Opening or creating a scene still clears the history.
- Expanding a group's child commands inline as tree rows (a tooltip lists
  them, section 4.3); selection changes in history (selection stays
  untracked, `spec/09_editor/DESIGN.md` "Selection is not undo-tracked").
- A history size limit. The stacks stay unbounded; only the panel caps the
  rows it builds (section 4.4).

### 1.2 Files owned or changed

- New: `src/editor/history_window.{hpp,cpp}`,
  `src/editor/command_text.{hpp,cpp}`, `src/editor/history_kind.hpp`,
  `src/editor/tests/test_history_window.cpp`,
  `src/editor/tests/test_command_text.cpp`,
  `src/editor/tests/test_undo_history.cpp`.
- Changed: `src/editor/editor_command.{hpp,cpp}`,
  `src/editor/prefab_commands.{hpp,cpp}`,
  `src/editor/editor_manager.{hpp,cpp}`,
  `src/editor/editor_shell.{hpp,cpp}` (panel, Window menu item, dock
  layout), `src/editor/inspector_window.cpp` (merge hints),
  `src/imgui/genie_ui_renderer.cpp` (gizmo labels only, through
  `call_method_command`), `src/editor/prefab_mode.cpp` (save point on
  prefab save), `src/mcp/tools_read.cpp`, `src/mcp/tools_write.cpp`,
  `docs/mcp.md`, `spec/09_editor/DESIGN.md`, `spec/21_editor_ux/DESIGN.md`.
- wish (submodule `extern/wish`): `TableRow.background_color`
  (section 4.5).

## 2. History model

The panel shows one ordered list built from the two stacks:

```
index  row                                  state
  5    redo_stack[0]   (oldest redo)        grayed   <- top of the panel
       Saved "level1_b.scene"   (pos 5)     grayed
  4    redo_stack[1]
  3    redo_stack[2]   (next redo)          grayed
  2    undo_stack[2]   (last applied)       CURRENT  <- highlighted
       Saved "level1.scene"     (pos 2)              <- stable point
  1    undo_stack[1]
  0    undo_stack[0]
  -    Opened "level1.scene"    (pos 0)     (current when undo_depth == 0)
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

A **save point** `{position, path, scene, time}` records that the state
at `position` was written to `path`. It is drawn as its own row directly
above the command row at that position (above "Initial state" for
position 0). Several save points can share a position (Save As to two
files without editing in between); repeating a save of the same path at
the same position updates the existing point's time instead of adding a
row. Save points are history annotations, not commands: they never change
the scene, are never undone, and `undo_depth()` ignores them.

A save point is a stable point only while the history can still reach its
state, so it is dropped together with the entries that lead to it:

- A new `execute()` clears the redo stack, so every save point with
  `position > undo_depth()` (before the push) is dropped. The files stay
  on disk; only the history can no longer reach them.
- A collapse (section 3.5) drops the save points below the cut.
- The play-mode stop that drops play-time entries drops their save points.
- `clear_history()` drops all of them.

*Why rows, not a badge on the command row:* the request asks that each
saved file shows in the history, and two saves at one position name two
files. A row also gives the click target "go back to what I saved", which
is what the user is looking for when rolling back.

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

struct save_point {
  size_t position = 0;                  ///< History position that was saved.
  std::string path;                     ///< Resource-relative file written.
  bison::key_t scene;                   ///< Scene that was saved.
  std::chrono::system_clock::time_point time;
  bool opened = false;                  ///< Recorded by an open, not a save.
};

struct history_snapshot {
  std::vector<history_entry> entries;   ///< index 0 = oldest applied command,
                                        ///< then the redo stack, next redo first.
  std::vector<save_point> save_points;  ///< Ordered by position, then time.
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

/// @brief Monotonic counter bumped by every change to either stack or to
///        the save points: execute, undo, redo, end_group, abort_group,
///        clear_history, mark_saved, collapse, and the play-mode stop that
///        drops play-time edits.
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

### 3.4 Save points

```cpp
/// @brief Record that the current position of @p scene was written to
///        @p path (section 2). Call after the file was written.
void mark_saved(bison::key_t scene, std::string path, bool opened = false);

/// @brief Whether the current position equals the newest save point of
///        @p path, i.e. @p scene has no unsaved changes against that file.
bool is_saved(bison::key_t scene, const std::string& path) const;
```

Callers: `editor_shell::save_scene()` (Save and Save As) after a
successful `scene_manager::save()`; `editor_shell::open_scene()` after its
`clear_history()` (`opened = true`, drawn as `Opened "level1.scene"` in
place of "Initial state"); `save_prefab_scene()` in prefab edit mode; and
MCP `save_scene`. A failed save records nothing. Saves while playing are
recorded like any other and dropped with the play-time entries on Stop.

`is_saved()` lets the EditorShell show an unsaved marker (`*`) after the
scene name in its status label; the History panel shows the same state in
its toolbar (section 4.1).

*Why not a command:* making a save undoable would mean undoing a save
deletes or restores a file, which no editor does, and it would add a no-op
step to every Ctrl+Z. A save point only annotates a position.

*Limitation:* a save point means "the scene's state at that position",
which holds for scene edits. Commands that write other files (material and
prefab commands, `set_asset_field_command`) are not part of the scene file,
so jumping to a save point restores the scene as saved and those files as
the history last left them, the same as pressing Ctrl+Z that many times.

### 3.5 Collapse

```cpp
/// @brief Discard every history entry older than entry @p index
///        (entries [0, index) of the snapshot); entry @p index and newer
///        stay, and the state before entry @p index becomes the new
///        initial state.
/// @param expected_serial  As for jump_to().
/// @return Number of entries discarded; 0 (no-op) if the serial is stale,
///         a group is open, @p index == 0, or @p index > undo_depth()
///         (only applied entries can be cut below; see below).
size_t collapse_before(size_t index, uint64_t expected_serial);
```

- Only the bottom of the undo stack is erased; the scene is not touched,
  so no scene event and no `revision()` bump (the serial and
  `on_editor_history_changed` are). The current position shifts down by
  the number of entries discarded, and so does every save point.
- Save points below the new base are dropped. A save point exactly at the
  new base (position `index` before the shift) moves onto the new
  "Initial state" row, so the file the user saved there stays a reachable
  stable point.
- `index > undo_depth()` is refused: cutting into the redo entries would
  discard applied commands *and* leave redo entries whose starting state no
  longer exists.
- Discarded commands are destroyed (releasing their clones), which is the
  memory a long editing session gets back.

*Why "older than the chosen row" keeps the chosen row:* the request says
anything older than the selected action is discarded, so the selected
action itself stays undoable. The common case, "keep only what I have
now", is the toolbar's Collapse on the current row
(`collapse_before(position - 1)`, section 4.3): the last applied command
stays undoable, everything older goes.

## 4. History panel (`HistoryWindow`)

### 4.1 Layout

A `wish::form` registered as `"HistoryWindow"` in the `"genie"` namespace,
built like `log_window` (JSON layout, rows stamped at runtime), and docked
by the EditorShell:

```
Window "History"
├─ toolbar (HBox): [Undo] [Redo] [Collapse] [Clear]  "12 steps  -  unsaved"
├─ confirm (HBox, hidden): "Discard the 3 older steps? ..." [Discard] [Cancel]
└─ table (Table, 3 columns, ScrollY, fills the panel)
   ├─ TableRow  [icon] Move "Player" to (120, 48)                 grayed
   ├─ TableRow  [icon] Set "Lamp" Light.Radius = 96               CURRENT
   ├─ TableRow  [save] Saved "level1.scene"             14:02     tinted band
   ├─ TableRow  [icon] Add Rigidbody to "Crate"
   └─ TableRow  [open] Opened "level1.scene"            13:40     tinted band
```

- The list is a `Table` (the only scrolling list container wish has, as in
  the Log panel) with columns icon (`Image`), label and time. Each row is
  a `TableRow` whose click (`row_selected`, with its index) jumps; rows
  carry a `ContextMenu` child for "Collapse Older History". Icons are
  `genie_icon()`/`wish_icon()` (`spec/21_editor_ux/DESIGN.md` section 9).
  The current row is marked by a neutral band (`kCurrentRowColor`,
  `#4E5768`), clearly stronger than the genie theme's faint gray selection
  color and distinct from the blue save bands; exactly one row has it
  (plus a `"current": true` marker field for tests and automation). It is
  not `TableRow.selected`: ImGui's selection highlight is opaque and would
  cover the band.
- Redoable rows draw their icon (`Image.tint`) and text (`Label.text_color`)
  in the theme's disabled text color (`kRedoTextColor`, `#787E88`), without
  being disabled, so they stay clickable and keep their tooltip.
- A row's tooltip holds the full label (labels are capped, section 5.3),
  and for a group the child labels, one per line, plus "... and N more"
  when `child_count > kMaxGroupChildren` (10).
- **Save rows are highlighted** so stable points are easy to find in a
  long stack. Each one is drawn as a tinted band across the full row width
  (the theme accent at low alpha, `kSaveRowTint`, through the new wish
  `TableRow.background_color`, section 4.5), with the `save` icon and
  its text in the accent color: `Saved "level1.scene"` plus a short local
  time (`14:02`). The tooltip holds the full path, the time and "Saved" or
  "Opened". Command rows have no background, so the bands read as markers
  between them, like bookmarks. A save row above the current position
  (reachable only by redo) keeps a fainter band and gray text, matching
  the redo rows around it.
- When the current position has a save point, the current *command* row
  is still the selected one; the save band right below it shows the state
  is saved.
- The toolbar's Undo/Redo buttons call `editor_manager::undo()`/`redo()`
  and mirror the toolbar's enabled state; Collapse and Clear are described
  in section 4.3. The status text is the step count
  (`undo_depth() + redo_depth()`) followed by "saved" or "unsaved" against
  the newest save point (the file last saved or opened; omitted when there
  is none). The EditorShell's status line shows the same as a trailing
  ` *` for its own scene file (`is_saved()`).
- The bottom row is `Opened "<file>"` when the history starts at an opened
  file, otherwise "Initial state" (new scene, after a collapse with no save
  point at the base, after MCP `load_scene`).

Docking: the panel is a tab in the Inspector's area, Inspector focused
(`area({"inspector", "history"}, "inspector")` in
`editor_shell.cpp`), and has a Window > History menu item
(`wish_icon("history")`). The layout version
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
| `create` | create/duplicate object, create scene/material, instantiate prefab | wish `add` |
| `remove` | remove object, remove component | wish `delete` |
| `component` | add component | genie `component` |
| `move` / `rotate` / `scale` | gizmo and MCP `call_method_command` on a pose setter | genie `move` / `rotate` / `scale` |
| `hierarchy` | reparent, reorder | wish `tree` |
| `property` | set field, set layer field, set asset field, material shader/image, other `set_<field>` methods | wish `edit` |
| `prefab` | create/apply/revert/unpack prefab | genie `prefab` |
| `group` | `group_command`; MCP batches (label starts with "AI:") show wish `terminal` | wish `package` |
| `other` | any other method call | wish `settings` |

Save rows use wish `save`, an opened file wish `folder_open`, "Initial
state" wish `history`. Every icon already exists in wish's or genie's set,
so none were added. The kinds are in `src/editor/history_kind.hpp` so
`editor_manager.hpp` needs no command header.

### 4.3 Interaction

| Action | Effect |
|---|---|
| Click a command row | `jump_to(ctx, index + 1, serial)` |
| Click a save row | `jump_to(ctx, point.position, serial)`: roll back (or forward) to what was saved |
| Click "Initial state" / "Opened" | `jump_to(ctx, 0, serial)` |
| Click the current row | nothing |
| Right-click an applied row > "Collapse Older History" | confirm, then `collapse_before(index, serial)` |
| Toolbar Collapse | confirm, then `collapse_before(position - 1, serial)`: keep only the current (last applied) command and the redo entries; disabled when `position < 2` |
| Toolbar Clear | confirm, then `clear_history()` |
| Hover a row | tooltip: full label, group children, save time |
| Ctrl+Z / Ctrl+Y anywhere | unchanged; the panel follows via the event |

"Select an action, then Collapse" works in two ways: click the row (it
becomes current) and press the toolbar Collapse, or right-click the row,
which collapses below it without moving the scene. The confirmation is an
inline bar under the toolbar naming the count ("Discard the 37 older steps?
This cannot be undone." [Discard] [Cancel]); any history change hides it.
A save row's context menu collapses below its position, so the saved state
becomes the new initial state.
"Collapse Older History" is disabled on redo rows (section 3.5) and on the
bottom row.

*Why click still jumps instead of selecting:* jumping is the common action
and the one the request names first; a separate selection would make it
two clicks and add a second highlight next to the current one. The context
menu covers collapsing at a row without moving to it.

While `in_group` is true every row's click and the Collapse/Clear actions
are ignored and the panel shows "Applying..." in place of the status
text. A jump never changes the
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

### 4.5 wish change: `TableRow.background_color`

No wish widget could paint a row background (`TableRow` has only its
selected/hover highlight, `Selectable` the same), so wish gets one
optional field:

- `TableRow.background_color` (`"#RRGGBBAA"`, default empty), with
  `background_color_light`/`background_color_dark` variants resolved like
  `Label.text_color_light`/`_dark`. When set, the renderer fills the row
  with it (`TableSetBgColor(RowBg1)`): over the table's alternating stripe,
  under the selection and hover highlight.
- Empty keeps today's rendering exactly.

*Why a background, not only a colored label:* in a few hundred rows,
color in the text alone is easy to miss; a band changes the row's shape,
which the eye picks out while scrolling. The field is generic (any list
can mark rows), so it belongs in wish rather than a genie-only widget.

*Deviation:* the first version of this design put the field on
`Selectable`, for a list of Selectables. A scrolling list needs a `Table`
(section 4.1), so the field moved to `TableRow`.

## 5. Descriptive labels

### 5.1 `editor_command` additions

```cpp
class editor_command {
 public:
  /// Existing, unchanged: short generic text ("Set Field"). Used as the
  /// fallback label.
  virtual std::string description() const = 0;

  /// Builds the descriptive label (section 5.2) from the current state.
  /// Called before the command mutates anything. Default: description().
  virtual std::string describe(context& ctx) const;

  /// The label captured by capture_label(), else description().
  std::string label() const;

  /// Caches describe(ctx) as the label (first call only).
  void capture_label(context& ctx);

  /// Icon category for the History panel (section 4.2). Default: other.
  virtual history_kind kind() const;

  /// Child commands' labels, oldest first (groups only). Default: none.
  virtual std::vector<std::string> child_labels(size_t limit) const;
  virtual size_t child_count() const;

  /// Merge support (section 6). Default: never merges.
  virtual bool try_merge(editor_command& next);

 protected:
  std::string label_;
};
```

`editor_manager::execute()` calls `cmd->capture_label(ctx)` right before
`cmd->redo(ctx)`, so every command on either stack has a label that
describes the state before it ran (a removed object's name, a field's
target). The locked-layer refusal message uses `describe(ctx)` too.
Commands run directly (some unit tests) fall back to `description()`.
`undo_description()`, `redo_description()` and the `*_descriptions()`
lists return labels, so the Edit menu, toolbar and MCP improve with no
change of their own. `group_command`'s label is its group label.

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
  per property edit: wish emits `"changed"` while dragging or typing but
  no gesture start/end event for these widgets, so the Inspector passes one
  constant id (`kInspectorMergeId`) for its field, layer-field,
  material-field and name edits, and the gesture lasts "until something
  else happens" (another property, any other command, undo/redo, a jump, a
  save). Two separate drags of the same field with nothing in between
  therefore become one entry; `DragFloatN` (vectors, colors) already
  commits once per drag. Anything else passes 0 (never merges). An `undo()`/`redo()`/`jump_to()` or any other `execute()` in
  between also ends merging, because the top of the stack is then a
  different command. So does a save: a command never merges when a save
  point sits at the current position, otherwise the saved state would
  silently change under its save row.
- A merge bumps `revision()` and `history_serial()` like an execute (the
  scene and the top label changed).

*Why an explicit merge id, not a time window:* a time window (Unity groups
by frame, Godot's `MERGE_ENDS` by action) would make tests timing-
dependent. The id keeps merging opt-in per caller (MCP, the gizmo and
scripts never merge); a widget activation event in wish would let the
Inspector start a new id per gesture later.

A merged rename reads from the name before the gesture to the latest one
(`Rename "A" to "Torch"`); other merged labels take the newest label,
whose target text is unchanged.

*Consequence:* Ctrl+Z after a slider drag now undoes the whole drag instead
of one frame of it. That is the behavior both reference editors have and
is recorded as a change in `spec/09_editor/DESIGN.md` section 2.

The transform gizmo already pushes one command per drag
(`spec/09_editor/DESIGN.md` section 5) and is unaffected.

## 7. MCP

AI agents get the same view and the same actions as the panel. Every tool
works on the session's `editor_manager`, like the existing tools
(`spec/22_mcp_server/DESIGN.md`).

| Tool | Kind | Arguments | Result |
|---|---|---|---|
| `get_undo_history` (extended) | read | `limit?` (default 50), `include_children?` | `serial`, `position`, `first_index`, `total`, `in_group`, `entries[]` `{index, label, kind, applied, children?, child_count}` oldest first, `save_points[]` `{position, path, scene, time, opened}`, plus today's `undo`/`redo` label lists (newest first, kept for compatibility) |
| `jump_to_history` (new) | write | `position` or `save_point` `{path}` (newest point of that file), `serial?` | `position`, `revision`, `undo_label`, `redo_label`, `saved` (`is_saved()`) |
| `collapse_history` (new) | write | `before_index`, `serial?` | `discarded`, `position`, `serial` |
| `save_scene` (changed) | write | unchanged | adds `save_point` to its result; records the point (section 3.4) |

- `serial` is optional on the write tools. When given and stale, the tool
  fails with `conflict` and the agent re-reads the history; when omitted
  the current serial is used (an agent that just read the history should
  pass it).
- `jump_to_history` and `collapse_history` are not undoable themselves
  (they move through or trim the history); like every editor-state tool
  they cannot run inside a `batch`, and fail with `busy` while a group is
  open; `invalid_argument` for an
  out-of-range position or index, `not_found` for an unknown save-point
  path.
- `collapse_history` is destructive and says so in its tool description,
  so clients that confirm destructive tools ask the user first.
- Labels in `entries` are the full, uncut labels (section 5.2); `kind` is
  the `history_kind` name.
- An edit tool call without an explicit `label` that made exactly one
  change is labelled by that change (`AI: Move "Torch" to (120, 48)`, with
  its kind), not by the tool name (`AI: Set transform`):
  `begin_group(label, single_child_prefix)`. With a `label`, or with
  several changes, the entry keeps `AI: <label>` and its kind `group`.

*Why one read tool, not separate stack/save-point tools:* the agent needs
the entries, the save points and the position together, from one serial,
to choose a target; split tools could disagree.

`docs/mcp.md` documents the tools.

## 8. Constraints and invariants

- Every history change goes through `editor_manager`; the panel never
  touches the stacks or commands directly, and never keeps a pointer to a
  command (the snapshot copies labels).
- `jump_to()` is equivalent to the same number of `undo()`/`redo()` calls
  for the scene state; only event and revision bookkeeping differ.
- Exactly one row is current; redoable rows are exactly the rows above it.
- Labels never change after a command's first run, except through a merge
  (section 6).
- Every save point's position is within `[0, undo_depth() + redo_depth()]`
  and jumping to it restores the scene state that was written to its file,
  as far as scene-local commands are concerned (section 3.4).
- A collapse never changes the scene.
- The panel holds no session lock of its own: it runs in dispatch (session
  write lock held) or in its event handler, like the other panels
  (`CLAUDE.md` "Session threading model").

## 9. Testing

- `test_command_text.cpp`: `format_value`/`humanize_key`/`ellipsize`
  cases from section 5.3.
- `test_undo_history.cpp`: each command's label (section 5.2 rows),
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
- `test_undo_history.cpp` (save points and collapse): save records a
  point; same path and position updates it; Save As adds a second point;
  a new action after undo drops points above; jumping to a point restores
  the saved field values; `is_saved()`; collapse shifts positions and save
  points, keeps a point at the base, refuses redo indices and stale
  serials, does not bump `revision()`.
- `test_history_window.cpp` (save rows and collapse): save rows placed
  above their position's command, grayed when above current, click jumps;
  "Opened" bottom row; context-menu collapse and toolbar collapse with
  confirmation; disabled on redo rows.
- `test_editor_shell.cpp`: Save, Save As and Open record points; a failed
  save records none; status shows the unsaved marker.
- MCP tests: `get_undo_history` entries/save points/position/serial;
  `jump_to_history` by position and by save point; `collapse_history`;
  `save_scene` result; each error.
- Automation (native `sdl3_gl`): screenshot of the panel
  after a few edits, a save, more edits, a Save As and one undo, showing
  the highlight, grayed rows and both save rows.

## 10. Investigation: persisting history between runs

**Question:** should the history be written to a file in the project, so
that closing and reopening the editor keeps the undo stack and save
points?

### 10.1 What it would take

- **Every command must serialize.** The command set is closed (about 20
  classes, `editor_command.hpp`, `prefab_commands.hpp`), and their state is
  ids (`object_ref` = scene name + stable object id, which scene files
  already persist), keys (hashes, stable across runs), `bison::dynamic`
  values and `dynamic_ptr` clones. bison's `stream_serializer`, which
  `scene::save()` already uses, can write all of it; the `field_codec`
  JSON codec (`.prefab` files) could too. Each command gets
  `serialize()`/a registered factory by type tag; labels are stored as
  text. This is the bulk of the work and a new contract every future
  command has to keep.
- **The history must match the file it is loaded against.** A history is
  only valid on the exact scene state it was recorded from. The file can
  change outside the editor (git checkout or merge, a teammate's commit, a
  script, the asset pipeline). So the history file stores a content hash
  of the scene file at its newest save point, and is only restored when
  the opened file's hash matches; otherwise it is discarded with a log
  message. The position restored is that save point's position: redo
  entries above it and older entries below both come back.
- **Only the save point is restorable.** Edits after the last save are not
  in the scene file, so a history written at exit would have to be written
  at save time (or also write the unsaved scene, which is a recovery/
  autosave feature, not history). Writing it on every save is the simple
  rule: the file always pairs with the saved scene.
- **Commands that touch other files** (material, prefab, asset-field and
  create-scene commands) break the "matches its file" check: their targets
  can change independently. Options: hash those files too and drop the
  history below the oldest mismatching command, or persist only
  scene-local commands and cut the persisted history at the newest
  non-local one (a forced collapse). The second is simpler and loses
  little, since those edits are rarer.
- **Multi-scene sessions.** The history is per session and MCP can edit
  several scenes in one history. A persisted history would be per scene
  file; it can be written only when every entry targets that scene, or be
  cut at the newest entry that targets another one.
- **Size.** Remove/duplicate commands hold full subtree clones, so a long
  session's history can be many times the scene's size. It needs a cap
  (entry count or bytes, oldest dropped first) on top of the user's
  Collapse.
- **Where.** Not next to the scene in `assets/` (scenes there are source
  assets, `asset_manager::write_back_copy()`, and would get committed), but
  in a per-project, VCS-ignored cache: `<project>/.genie/history/<scene
  path>.history`, created on demand, with a format version; an
  unreadable or newer-version file is discarded, never trusted. The file
  lives in the project sandbox and is read through the same path checks as
  any sandbox file (wish `file_service::resolve_path()`).

### 10.2 Value

- Users get undo across restarts and keep their save points, which the
  rollback-to-a-saved-file feature makes more valuable: "go back to what I
  had yesterday" works without version control.
- Collapse becomes more useful (it bounds the file).
- An AI agent's work from an earlier session stays inspectable through
  `get_undo_history`.

Unity and Godot do not persist undo history; Photoshop does not either.
Blender doesn't by default. Tools that do (some IDEs' local history) keep
file snapshots rather than command logs, because snapshots stay valid
whatever changes the file.

### 10.3 Recommendation

It makes sense, but as its own project (`spec/30_...`) after this one
ships, with these choices:

1. Write the history on every successful save to the scene's own path, in
   `<project>/.genie/history/`, with the scene file's content hash; restore
   it on open only when the hash matches, at that save point's position.
2. Persist scene-local commands only, for that one scene; cut the
   persisted history at the newest command that is not (a forced collapse,
   logged).
3. Cap it (default 200 entries or 32 MB, oldest dropped), and an editor
   setting turns it off.
4. Every command gets a serialization round-trip test; a command without
   one makes persisting cut the history there, so a new command can never
   corrupt a restore.

A cheaper alternative that delivers most of the "roll back to an earlier
save" value: keep the *save points* only, as a list of snapshot copies of
the saved files (`.genie/history/<scene>/<time>.scene`), restorable as
"Open this version". That needs no command serialization and survives any
outside change, at the cost of losing the individual steps between saves.
If the per-step history turns out too costly to keep correct, this is the
fallback.
