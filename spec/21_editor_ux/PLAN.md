# 21_editor_ux — Implementation Plan

Implements [DESIGN.md](DESIGN.md). Read it first, plus
`spec/09_editor/DESIGN.md` for the command/selection/refresh model that
every step keeps. Follow the steps in order: each one leaves the editor
working and is small enough to review on its own. A step that needs a wish
or bison change (DESIGN §12) starts by proposing that change to the user.
Nothing in wish or bison is implemented before approval.

Every step that changes visible UI ends with a screenshot check on
`--renderer web_deferred` (CLAUDE.md's "Automation" section) and, where it
adds behavior, an automation test. The before screenshots are
`before_initial.png` and `before_selected.png` in this folder.

## Phase 1 — Workspace

### Step 1. Icon set and class icon attribute

**Status:** Done.

**Goal:** genie ships its own Material Symbols icons in every session
sandbox, and every engine class carries an icon and a category.

**Deliverables:**
- `resources/embedded/icons/icons.json`, the PNGs (DESIGN §9.4) and a
  `README.md` with the source and license; `tools/icons/fetch_icons.py`
  (DESIGN §9.1).
- `src/CMakeLists.txt`: embed the PNGs via `bin2header.cmake`.
- `genie::server::on_session_created()`: write them read-only to
  `<resource_dir>/genie/icons/`.
- `src/editor/editor_icons.{hpp,cpp}`: the `EditorIcon` attribute,
  `class_icon()` and `object_icon()` (DESIGN §9.3).
- An `EditorIcon` and a class `Category` on every component class and on
  `Object`.
- `asset_window` excludes `genie/`.

**Tests:**
- A session's sandbox contains `genie/icons/light.png`.
- `class_icon()` returns a subclass's own icon, inherits its parent's, and
  falls back to the default.
- `object_icon()` follows component priority, using a test class
  registered in the test.
- The Asset window lists no `genie/` file.

### Step 2. Viewport fill mode

**Status:** Done.

**Goal:** a `Viewport` with `width`/`height` ≤ 0 fills its window and
follows resizes, on every genie renderer.

**Deliverables:**
- `render_viewport()` (`src/imgui/genie_ui_renderer.cpp`) measures
  `GetContentRegionAvail()` and resizes its targets on change. Picking and
  the gizmo use the measured size.
- `spec/06_viewport/DESIGN.md` documents fill mode.

**Tests:**
- An automation test resizes the window and checks that the Viewport's
  rect follows it.
- Click-to-select still hits an object after a resize, under Forward and
  Deferred.

### Step 3. EditorShell with docked default layout

**Status:** Done.

**Goal:** one `EditorShell` instantiation produces a docked
Hierarchy | Scene | Inspector workspace with Assets and Navigation as
bottom tabs.

**Deliverables:**
- `src/editor/editor_shell.{hpp,cpp}`, registered as `"EditorShell"`:
  `DockSpaceViewport`, a `DockLayout` (version 1), a Scene window holding
  a fill-mode `Viewport`, and server-side instantiation of the four
  panels.
- Remove `pos_x`/`pos_y` from every panel layout.
- `transform_toolbar` is no longer opened as a window. Its layout becomes
  the Scene panel's overlay row (radio buttons for now; icons in step 5).
- `demo_client::build_ui()` instantiates only the shell.
- Retire `GenieDockSpace`/`GenieDemoWindow` and the
  `__genie_dockspace` container.
- `spec/09_editor/DESIGN.md` §8 points to this design.

**Tests:**
- `test_editor_shell.cpp`: the shell creates all panels; each panel
  window is unpositioned.
- Automation: the Hierarchy rect is left of the Scene rect, which is left
  of the Inspector rect, and the Assets and Navigation tabs share a node
  below the Scene.
- Bump `DockLayout.version` and check that the layout re-applies.

### Step 4. Menus, shortcuts, status, theme

**Status:** Done. No Help menu; Open/Save use the shell's own modal (DESIGN section 14).

**Goal:** a main menu bar with File, Edit, Create, View, Window and Help,
working shortcuts, a status label, and the dark theme.

**Deliverables:**
- The menus from DESIGN §3.2.
- `editor_manager::undo_description()`/`redo_description()`.
- `scene_manager::save()`/`load()` RMI methods, with Open/Save through
  `FileDialog`.
- Window ▸ panel toggles and Reset Layout.
- The `Shortcut` table from DESIGN §10.
- A trailing status `Label`.
- The dark theme and accent color.
- `duplicate_object_command` (DESIGN §5.4) for Edit ▸ Duplicate.

**Tests:**
- Undo and Redo through the menu restore a moved object.
- Ctrl+Z works while the Hierarchy has focus, and does not fire inside a
  text field.
- Save then Open round-trips the demo scene and clears undo.
- Duplicate creates a fresh-id clone; undo removes it.
- Reset Layout re-docks a dragged-out panel.

### Step 5. Main and Scene toolbars with icons

**Status:** Done. The toolbar is the dockspace header strip (W6), not a separate window; TransformToolbar stays standalone.

**Goal:** icon toolbars replace the radio buttons. Q/W/E/R switch tools
and F frames the selection.

**Deliverables:**
- The shell's fixed toolbar window (undo/redo, tools, Snap, Grid). If
  `DockSpaceViewport` cannot be inset, propose W6 first.
- The Scene panel's overlay row (DESIGN §4).
- `editor_manager` Frame Selected logic.
- Remove the Transform Tools window from the docs and README.

**Tests:**
- Clicking the Rotate icon sets `current_tool()`.
- Pressing W while the Scene panel has focus selects Move.
- F centers the camera on the selection's bounds (a pure-function unit
  test plus an automation check).

## Phase 2 — Panels

### Step 6. wish: TreeNode additions (W1)

**Status:** Done (wish W1).

**Goal:** wish's `TreeNode` supports modifier clicks, double-click,
drag/drop on the node row, and a context menu.

**Deliverables:**
- A proposal to the user, then the wish change, its wish tests, wish docs
  and wish CHANGELOG, and a submodule bump in genie.

**Tests (in wish):**
- `clicked` carries `ctrl`/`shift`.
- `activated` fires on double-click, never together with `clicked`.
- A drag from a node drops onto another node.
- A right-click opens the `ContextMenu` child, and the child takes no row.

### Step 7. Hierarchy on TreeNode

**Status:** Done.

**Goal:** the Hierarchy is a real tree with icons, a scene root, a
context menu, search and a `+` create menu (DESIGN §5).

**Deliverables:**
- `hierarchy_window` builds nested `TreeNode`s.
- `rows_` stays the DFS list, so range-select, the reparent guard and
  multi-remove are unchanged.
- Reveal-on-select, the context menu, the search filter, and the `+`
  `MenuButton` with icons that creates under the selection.
- Update `spec/09_editor/DESIGN.md` §3.

**Tests:**
- Adapt `test_hierarchy_window.cpp`: selection, ctrl and shift
  selection, reparent drop, the descendant-drop guard, collapse via
  `toggled`, and a test class appearing under its category with its icon.
- New: the filter shows ancestors; selecting a deep object in the
  viewport expands its ancestors.
- Automation screenshot.

### Step 8. wish: object_inspector fixes and widgets (W2–W4)

**Status:** Done (wish W2-W4). `Angle` is a wish attribute, so no bison change.

**Goal:** property rows never overlap, vectors and angles get proper
editors, colors are swatches, and descriptions are tooltips.

**Deliverables:**
- Proposals, then the wish changes (W2, W3, W4 `DragFloatN`) and the bison
  change (`Angle`) with their tests and docs.
- A submodule bump.
- genie: `Order` on pose fields, `Angle` on rotation.

**Tests:**
- In wish: an `ObjectInspector` inside a `VerticalLayout` gets its full
  table height, and the next sibling's rect starts below it; a vec2 field
  renders a `DragFloatN` and commits a two-element value; an `Angle` field
  shows 90 for π/2 and commits π/2.
- In genie: automation of the demo's Pose section shows all four rows
  above the next header (the I1 regression).

### Step 9. Inspector restyle

**Status:** Done. Asset picker, Reset to Defaults and component reordering not implemented (DESIGN section 14).

**Goal:** a Unity-style header, collapsible component sections with ⋮
menus, the material drill-down as a nested header, and a categorized Add
Component menu (DESIGN §6).

**Deliverables:**
- `inspector_window` header row.
- `CollapsingHeader` sections with per-class collapsed state.
- The ⋮ `MenuButton` and `ContextMenu`.
- The asset-reference picker (with the expected class on `DropTarget`).
- The Add Component `MenuButton`.
- Update `spec/09_editor/DESIGN.md` §4 (supersede "no collapse").

**Tests:**
- First, a regression test that a `CollapsingHeader` rebuilt on every
  commit does not oscillate: no `toggled` storm across 30 frames.
- Collapse survives a field commit.
- Remove via the ⋮ menu is undoable.
- Add Component lists a test component under its category, with already
  attached classes disabled.
- Renaming in the header commits `set_field_command`.
- F2 focuses the name field.

### Step 10. wish: WrapLayout (W5) and the Assets panel

**Status:** Done (wish W5). Opening a .scene from its tile not implemented.

**Goal:** an Assets panel with a folder tree, breadcrumb, search, tile
size control, wrapping tiles and type icons (DESIGN §7).

**Deliverables:**
- A proposal, then the wish `WrapLayout` and a submodule bump.
- The `asset_window` two-pane rebuild, keeping the drag payloads.
- Update `spec/09_editor/DESIGN.md` §6.

**Tests:**
- In wish: children wrap at the available width.
- In genie: navigating into a folder lists only its files; an atlas shows
  as a virtual folder; a tile still drops onto a material image field;
  narrowing the panel reduces tiles per row.

### Step 11. Navigation panel

**Status:** Done.

**Goal:** the nav mesh bake/test panel is a property grid with Bake and
Test Path sections (DESIGN §8).

**Deliverables:**
- A `nav_mesh_editor_window` layout rewrite.

**Tests:**
- The existing bake and find-path tests pass.
- Automation: no label is truncated at the default dock width.

## Phase 3 — Play mode

### Step 12. Play mode design pass

**Status:** Done: DESIGN section 11 describes the implemented tick gating and snapshot format.

**Goal:** DESIGN §11 is detailed enough to implement: the exact manager
tick gating and the snapshot/restore format.

**Deliverables:**
- An updated DESIGN §11 and the affected subsystem `DESIGN.md` notes,
  reviewed with the user.

**Tests:** none (design only).

### Step 13. Play / Pause / Step / Stop

**Status:** Done.

**Goal:** Play runs the simulation; Stop restores the edit-time scene and
the selection.

**Deliverables:**
- The `editor_manager` play methods.
- Context running-state gating in each manager tick.
- Toolbar buttons and the Ctrl+P shortcut.
- The tinted Scene border.

**Tests:**
- Physics does not move a dynamic body in edit mode and does in play.
- Stop restores its position, and the selection by id.
- Step advances exactly one tick.
- An app without the shell is always running.

## Completion criteria

**Status:** met, except the items DESIGN section 14 lists as not
implemented. Full genie suite: 988 tests passing; wish's changed suites
(`test_imgui_renderer`, `test_keyboard`, `test_object_inspector`) passing.


- The demo starts with all panels docked in the default arrangement, with
  no overlap and nothing floating. Reset Layout restores it.
- Every issue in DESIGN §1.1 (A1–T1) is fixed, and each has a test or an
  automation check that would catch its regression.
- Hierarchy, menus, toolbars and Add Component show class icons from
  reflection; editor code names no component class.
- Every wish and bison change was approved before it landed, and was
  committed with its own tests, docs and changelog entry.
- `spec/09_editor/DESIGN.md`, `spec/06_viewport/DESIGN.md`, `README.md`
  and `docs/examples.md` describe the new UI. `spec/INDEX.md`'s row says
  "Implemented".
- The full genie test suite passes, and fresh screenshots replace the
  before screenshots in the README-level docs.
