# 21_editor_ux — Godot/Unity-style editor user experience

Builds on [../09_editor/DESIGN.md](../09_editor/DESIGN.md) (the editor's
windows, commands, selection and wish primitives) and
[../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md)
(client/server over bison RMI, every capability a bison field or method).
**Status: implemented** (PLAN.md steps 1-13). Where the implementation
differs from the first draft of this design, the sections below describe
what was built; section 14 lists the deviations.

This project changes how the editor *looks and is operated*. It does not
change the command/undo model, object addressing, or the event-driven
refresh flow described in 09; those stay authoritative.

## 1. Purpose and scope

The editor has the panels a Godot/Unity user expects (hierarchy,
inspector, scene view, assets, tools), but they are presented as six
floating, hard-positioned windows with several layout bugs. The goal is a
user experience as close as practical to Godot 4 and Unity 6: one docked
workspace, a real scene tree with type icons, a property inspector with
collapsible components and proper vector/color editors, an icon toolbar,
menus and keyboard shortcuts.

### 1.1 Current state (analysis)

Observed on the running app (`--renderer web_deferred`, screenshots
`before_initial.png` and `before_selected.png` in this folder) and in the
code:

| # | Area | Problem | Cause |
|---|---|---|---|
| A1 | Layout | Windows overlap: the demo window covers the Transform Tools and Assets windows. Nothing is docked. | Every editor form hardcodes `pos_x`/`pos_y`; a positioned `Window` never docks. The `GenieDockSpace` template has no `DockLayout`. |
| A2 | Layout | No main menu bar, no status bar, no undo/redo UI or shortcuts. Scene save/load exists in the engine (`scene::save`/`load`) but nothing reaches it. | Never built. |
| A3 | Scene view | The `Viewport` is fixed at 800x600 inside a larger window and does not follow the window size. Its window title is the demo's ("genie -- textured quads demo"). | `Viewport.width/height` are fixed ints; `render_viewport()` has no fill mode. |
| A4 | Tools | "Transform Tools" is a separate window of radio buttons; it is clipped at its default size, and its render-mode combo label sits to the right of the combo. | `transform_toolbar` is a standalone form; no icon buttons. |
| H1 | Hierarchy | The tree is faked: a 1-column `Table` with `"v "`/`"> "` text prefixes and indentation spaces; expand needs a double-click; there are no arrows, icons, or indent guides. | `TreeNode` had no click event when 09 was written (09 §3). wish's `TreeNode` now has `clicked`/`selected`/`icon`/`open_on_arrow`. |
| H2 | Hierarchy | No type icons, no right-click menu, no rename, duplicate, or search. The Create menu has one category ("General") and creates only top-level objects. | Not implemented. |
| H3 | Hierarchy | The layer row shows its raw key ("v L"); the scene itself is not shown. | Row model shows layers by key only. |
| I1 | Inspector | **Field rows overlap the next section**: Pose Component shows only "Scale"; Position, Rotation and Depth are drawn underneath the next component's header. Text inputs are clipped vertically. | The `VerticalLayout` gives each `ObjectInspector` a height of about one row, while its `Table` is taller (widget tree: table rect y 698-824, next sibling at y 729). Bug in the measure step of wish's `object_inspector`/`Table`. Stray numerically keyed `TableRow` children (`table.2`, `table.3`, ...) also appear alongside `row0..rowN`. |
| I2 | Inspector | `vec2` fields (position, scale) are one comma-separated text box ("-80.000000, -80.000000"); rotation is in radians. | `object_inspector` maps `std::vector<float>` to `InputText`. |
| I3 | Inspector | A color field shows four 0-255 integer boxes plus a stray swatch. | `ColorEdit` default flags. |
| I4 | Inspector | Every component has a full-width "Remove Component" button and its own "Select a field to see its description." line; components cannot be collapsed; there are no icons. | 09 §4 "no collapse": `CollapsingHeader` oscillated. wish has since made `CollapsingHeader.open` server-authoritative, which fixes that. |
| I5 | Inspector | "Selected: Genie" and "Class: Object" are separate lines; the name is edited in a table row. Add Component is an unlabeled, narrow combo plus an "Add" button. | Not designed as a header. |
| S1 | Assets | Tiles are a fixed 4 per row whatever the panel width, with tiny thumbnails, captions that run together, no folder navigation, and no type icons for non-image files. | `kTilesPerRow = 4`; wish has no wrapping layout. |
| N1 | Nav Mesh | The labels are on the right and truncated ("Jump Distan", "Agent Radiu"); it floats over the scene. | Raw ImGui label-right widgets; hard position. |
| T1 | Theme | Light theme, square buttons, no accent color. Godot and Unity default to dark. | wish default theme. |

### 1.2 In scope

- A single `EditorShell` form owning the menu bar, toolbar, dockspace,
  default dock layout and every panel (§3).
- Scene view panel: a viewport that fills its panel, plus an overlay
  toolbar that replaces the Transform Tools window (§4).
- Hierarchy rebuilt on `TreeNode` (§5), Inspector restyled (§6), Assets
  panel with a folder tree and wrapping tiles (§7), Nav Mesh as a
  property-grid panel (§8).
- A genie icon set and per-class icons (§9), a dark editor theme, and
  keyboard shortcuts (§10).
- Play mode, as the last phase (§11).

### 1.3 Not in scope

- New engine features beyond what the UI needs. The exceptions are a
  duplicate command, a scene "running" flag for play mode, and the class
  icon attribute.
- Sibling reordering by dragging between rows (reparenting onto a row
  stays the only drag gesture), per-object visibility/lock toggles (objects
  have no such fields), multi-object editing in the Inspector (it shows the
  primary selection, as today), a Console/log panel, prefabs.
- Undoing changes to the dock layout (ImGui's `imgui.ini` owns it).

### 1.4 Files owned or changed

- New: `src/editor/editor_shell.{hpp,cpp}`,
  `src/editor/editor_icons.{hpp,cpp}`, `src/editor/editor_ui_util.hpp`,
  `src/imgui/genie_theme.{hpp,cpp}`, `cmake/bundle2header.cmake`,
  `resources/embedded/icons/` (genie icon PNGs plus `icons.json`),
  `tools/icons/fetch_icons.py`, and the tests
  `src/editor/tests/test_{editor_shell,editor_icons,play_mode}.cpp`.
- Changed: `src/editor/{hierarchy_window,inspector_window,asset_window,
  nav_mesh_editor_window,transform_toolbar,editor_command,editor_manager}.*`,
  `src/imgui/genie_ui_renderer.cpp` (`Viewport` fill mode),
  `src/server/genie_server.*` (icon extraction, theme),
  `src/server/genie_registry.cpp`, class registration of every component
  and object class (`EditorIcon`, class `Category`), `app/app_client.cpp`.
- wish changes (§12), each proposed and approved before implementation.

## 2. Design goals

1. **One workspace.** Every editor panel docks into one dockspace with a
   sensible default arrangement on first run. The user can rearrange
   panels freely, and "Reset Layout" brings the default back.
2. **Familiar conventions.** Where Godot and Unity agree, follow them: the
   tree on the left, the inspector on the right, assets at the bottom, the
   scene in the center; Q/W/E/R tools, Ctrl+Z/Y, Del, Ctrl+D, F to frame,
   F2 to rename; collapsible components; X/Y vector fields; an icon for
   every object type and component.
3. **The model is unchanged.** Every mutation still goes through
   `editor_manager` commands, and every refresh still comes from
   `on_editor_*` events (09 §1–§2). This project only restyles and
   reorganizes UI built on that flow.
4. **Reflection, not hardcoding.** Icons, categories and display names
   come from class attributes. No panel lists component or object classes
   by name.
5. **Fix generic gaps in wish.** A missing or buggy widget behavior (I1,
   I2, H1, S1) is fixed in wish, where every app benefits, following
   CLAUDE.md's propose-then-approve process. It is not worked around in
   genie.
6. **Observable and testable.** Every new element keeps 09 §3's two
   registrations (wish id and dot-path), so `get_tree()`, `click()` and
   screenshots work for e2e tests on both automation paths.

## 3. EditorShell

`editor_shell` (`src/editor/editor_shell.{hpp,cpp}`, registered as
`"EditorShell"`) is a multi-window `wish::form`. The client instantiates it
once, setting a `"scene"` field, instead of instantiating each panel. It
owns:

```
DockSpaceViewport "genie_editor"            (id stable; holds imgui.ini state)
├─ MenuBar  File | Edit | Create | View | Window           [status label →]
├─ HorizontalLayout "toolbar" → header strip above the dock area (§3.2)
├─ Window "Scene"      → ScenePanel     (§4)
├─ Window "Layers"     → LayersWindow (09 §3)
├─ Window "Hierarchy"  → HierarchyWindow (§5)
├─ Window "Inspector"  → InspectorWindow (§6)
├─ Window "Assets"     → AssetWindow     (§7)
├─ Window "Navigation" → NavMeshEditorWindow (§8)
├─ Window "Log"        → LogWindow (spec/09_editor/DESIGN.md §6b)
├─ Window "Performance" → PerformanceWindow, hidden until opened (spec/38_performance_panel)
├─ Window "History"    → HistoryWindow (spec/29_undo_history/DESIGN.md §4)
├─ Window "Tiles"      → TilePaletteWindow (spec/30_tilemaps §6.2)
└─ DockLayout version N (kEditorDockLayoutVersion)
     DockSplit left 0.23 ─ DockSplit up 0.3 ─ DockArea "Layers"
                             DockArea "Hierarchy"
       DockSplit right 0.42 ─ DockArea "Inspector, Tiles, Sketch,
                              History" (Inspector focused)
         DockSplit down 0.45 ─ DockArea "Assets, Animation, Navigation,
                               Tileset, Log, Performance" (Assets focused)
           DockArea "Scene, Game" (Scene focused)
```

The default arrangement is Godot's/Unity's: the layers and, below them, the
active layer's hierarchy on the left, the
inspector on the right, assets and navigation as tabs at the bottom, and
the scene in the center (the remaining node). Tabs appear in the listed
order (wish sets each window's `DockOrder`; ImGui would otherwise order
them by creation).

### 3.1 Panels stay separate forms

`HierarchyWindow`, `InspectorWindow`, `AssetWindow` and
`NavMeshEditorWindow` keep their classes, event subscriptions and tests.
The shell instantiates them server-side and drops their `pos_x`/`pos_y`
(their layouts become unpositioned, so they dock). `DockArea.windows` names
each panel's form root key, which is how `DockLayout` matches windows to
nodes (wish `docs/dock-layout.md`). Each panel can still be instantiated
standalone, as tests do today. Without a shell around it, a panel is an
ordinary floating window.

*Why not merge the panels into one form:* 09's per-window tests,
subscriptions and rebuild logic would all have to move for no UX gain. The
shell is a composition root, not a rewrite.

The World panel (`WorldWindow`, [docs/worlds.md](../../docs/worlds.md)) is one
custom ImGui element, `WorldEditor` (`src/imgui/world_view.cpp`), because a
zoomable map has no wish widget; its layout operations are plain functions in
`world_commands.hpp`, tested without ImGui. It opens a scene through
`editor_manager::request_open_scene()`, a counter the shell handles outside
the render walk, after the unsaved-changes prompt. The shell also picks the
shown world when the edited scene's file changes (`follow_world()`).

### 3.2 Menus, toolbar, status

| Menu | Items (shortcut) |
|---|---|
| File | New Scene (Ctrl+N), Open Scene… (Ctrl+O), Save Scene (Ctrl+S), Save Scene As… (Ctrl+Shift+S), Exit |
| Edit | Undo *description* (Ctrl+Z), Redo *description* (Ctrl+Y, Ctrl+Shift+Z), Duplicate (Ctrl+D), Delete (Del), Rename (F2), Frame Selected (F) |
| Create | The same category-grouped class menu as the Hierarchy's "+" button (§5.3) |
| View | Grid (toggle), Snap (toggle), Tile Grid (toggle), Render Mode ▸ (Normal/Wireframe/Color/Normal Buffer/Lighting Only), Colliders (toggle), Gizmos ▸ Nav Overlay |
| Window | One checked item per panel (shows/hides it; a hidden panel's `Window.visible = false`), Reset Layout (bumps `DockSpaceViewport.layout_reset_request`) |

- Undo/Redo labels and enabled state come from `editor_manager`'s
  `undo_description()`/`redo_description()`, the top command's descriptive
  `label()` (spec/29_undo_history/DESIGN.md section 5). The shell refreshes
  them on `on_editor_scene_changed`; the status line shows ` *` while the
  scene differs from its file's newest save point.
- Open/Save As open the shell's own modal (a sandbox-relative path field,
  default `scenes/<scene>.scene`, over the list of `*.scene` files in the
  sandbox) and call `scene_manager::save(name, path)`/`load(path, name)`;
  Save reuses the last path. After a load, `editor_manager` clears both
  stacks and the selection, since undo across a scene swap is meaningless.
  An opened scene is loaded under its file's name (`village`, or `village_2`
  if another loaded scene has it), and the one it replaces is unloaded.
  New Scene replaces the scene with an empty one holding one layer, named
  `untitled` (numbered if a loaded scene or a file in `scenes/` has the name),
  so Save As never suggests another scene's file.
  Beside the list, the dialog shows the thumbnail and `.info` description
  (`spec/31_agent_metadata`) of the listed scene named in the path field;
  that entry alone is highlighted, and clicking it again keeps it selected.
- **Unsaved changes.** New Scene, Open Scene, Close Prefab and the
  window's close button show a Save / Don't Save / Cancel modal first when
  the scene differs from its file (play mode is stopped before judging).
  Save on a never-saved scene goes through Save As. The renderer only
  records the close (`set_confirm_close()`); the server's event pump hands
  it to the shell (`context::on_close_requested`), which quits when allowed.
  Game mode and OS-level quits (Ctrl+C) close at once.
  (wish's `FileDialog` is client-driven -- its client repopulates `files`
  on navigation -- so it does not fit a server-side form.)
- The **main toolbar** is a `HorizontalLayout` child of the
  `DockSpaceViewport`: wish renders such children as a header strip above
  the dock area (W6). It holds icon buttons for undo/redo, the transform
  tools (toggle look via `Button.checked`), the pivot menu, a Local/Global
  button (the gizmo's axes: the primary object's or the world's; scale
  cannot shear, so in Global a world axis scales the object's nearest local
  axis), Grid and Navigation overlay
  toggles, the tile tool toggle (`toggle_tile_tool`: brush on/off), and, centered between `Spring`s, Play/Pause/Step.
- Every menu shortcut is a `MenuItem.shortcut` with `shortcut_scope:
  "app"`, so it fires from any docked panel (W7).
- **Status text** is the `MenuBar`'s trailing right-aligned `Label`, a
  convention wish already supports: "3 selected · Moved 'Genie' ·
  Deferred".

### 3.3 Client and app wiring

The app's client (`app/app_client.cpp`) registers no dock or window
templates. In editor mode it instantiates `EditorShell` with the loaded
scene's name as `"scene"`; in game mode a `GameShell`.
The scene's `Viewport` lives in the shell's Scene panel, so the client
creates no UI of its own. `app/main.cpp`'s `__genie_dockspace` container
(see `docs/known-issues.md`) is replaced by the shell's
`DockSpaceViewport`. Non-editor apps (the bindings, a game build) do not
instantiate the shell and are unaffected.

The Animation panel (spec/37_animation_system/DESIGN.md section 7) is a tab
beside the Log and Assets panels (dock layout version 8), and the toolbar's
transform tools include Bone (`Y`).

## 4. Scene panel

The Scene window hosts a `ScenePanel` composition:

1. **Overlay toolbar row** (an inline `HorizontalLayout` above the
   viewport). On the left, a segmented group of icon-only toggle `Button`s
   for Pan, Move, Rotate and Scale, which replace
   `transform_toolbar`'s `RadioButton`s and highlight the active tool. Then
   a 2D/3D toggle `Button` and the view mode (Top, Side or Isometric:
   spec/55_side_view, spec/61_isometric_view), direction and Render Mode
   `MenuButton`s (each labelled with its current choice), "Frame
   Selected" and "Reset Camera". (The tool buttons and Snap to Grid, section
   4.2, live in the main toolbar.)
2. **The `Viewport`**, filling the rest of the panel.

- `Viewport` gains fill mode: `width`/`height` ≤ 0 means "fill the
  available content region". `render_viewport()` reads
  `ImGui::GetContentRegionAvail()` and resizes its render targets when the
  size changes (a resize is already handled for the G-buffer; it becomes
  per-frame-checked instead of fixed). The `Viewport`'s *logical* size used
  by picking and the gizmo is that measured size, stored in the
  renderer-side per-viewport state, not written back to the field.
- The shell implements the tool/view buttons itself (they are thin calls
  into `editor_manager`). `transform_toolbar` stays registered as a
  standalone window with its tests, but the shell does not open it.
- **Frame Selected (F)** sets `camera_position` to the selection's
  world-space bounds center and fits `camera_zoom` to its extent
  (`selection_world_bounds()`/`frame_camera()`, using the Viewport's
  published `__view_width/__view_height`). Any panel asks for it with
  `editor_manager::request_frame()` (a counter the shell compares on
  refresh), e.g. a Hierarchy double click. That is
  a pure function of mesh cells and `world_transform()`, the same inputs
  click-to-select uses (09 §5).
- Only the Scene panels show the edited scene; a separate "Game" view is play
  mode's concern (§11).

### 4.1 Several Scene windows

The shell owns `kMaxSceneViews` (4) Scene windows: `scene`, `scene2`, `scene3`
and `scene4`, each with a full bar and a `Viewport`. They are plain dockable
windows, not a grid element: the dock space already arranges, resizes and tabs
them. Scenes 2 to 4 start hidden and open from the Window menu; the default
layout gives them the other quarters of the centre, and a hidden window's area
takes no room.

- **State per view.** `editor_manager` keeps heading, pitch, 2D/3D, Hide Nearer
  Slices and render mode per view index; the `Viewport` field `"view"` names the
  index. Defaults are top, front, side and isometric. Camera position and
  zoom stay fields of each `Viewport`; a view opened for the first time copies
  the active one's. All of it is transient.
- **Active view.** The view last clicked or scrolled in (or whose bar was used).
  Menus, shortcuts, Frame Selected, drops and MCP's `scene` target act on it, and
  every accessor's `view` defaults to it. When it is closed an open one takes
  over. Selection, tool, brush and tile slices are shared.
- **Guides.** While a tile tool is active each view draws the block hovered in
  another view and, as strips across its own plane, the slices the other
  visible views paint on (`share_tile_guides()`). The views exchange them through
  `editor_manager`'s `tile_guides`, stamped with ImGui frame numbers so that a
  closed or tabbed-away view drops out without any notice. They show with the
  tile grid. Maps that take only floors of level 0 have none.
- **Ghosts.** The view under the pointer computes what a click would write and
  shares it as `editor_manager`'s `tile_preview` (cells, tiles and faces, not
  drawings), stamped like the guides; the others draw it with their own
  projection (`draw_shared_ghosts()`). They also outline it, since a face may be
  edge on there. This works for every map and does not follow the tile grid.
- **`kViewChannel`** announces changes made with keys in a viewport, so the
  shell's bars and the Tiles panel follow.
- **Render targets** are shared by pass shape (28), so each view uses its own
  range of target slots; equal-sized views would otherwise show one image.

### 4.2 Grid, snapping and slicing

- **One grid.** The Scene views' grid is the scene grid (spec/56_scene_grid),
  drawn on the edited plane (`make_edit_plane()` + `draw_plane_grid()`) in
  every pitch, 2D included, so what is drawn is what tiles and snapping use.
- **Snapping** (`editor_manager::snap_to_grid()`, or Ctrl held) places the
  dragged object's floor pivot, in world space: free floor moves at the nearest
  cell centre or corner, single-axis moves, side views and heights at the
  nearest half cell (a feet pivot then stands mid-tile too), tilemaps at
  corners. It starts once the mouse has moved, so a click moves nothing. In a
  group the primary object lands and the others keep their offsets.
- **Grid gizmo** (`grid_gizmo.cpp`), screen-anchored in each Scene view while
  the grid is on, a tile tool is selected or the grid is sliced: a knob per
  axis for `tile_slice(axis)`, a toggle and two handles for its `slice_range`
  (slices shown before and after), and the `slice_mode` (fade or hide). It
  replaced the Tiles panel's sliders and "Highlight slice", so it works with
  any tool and no tilemap. It takes the pointer before every other view tool.
  Each arm points where the view draws +X, +Y or +Z (taken by projection near
  the gizmo, so it follows heading, isometric and perspective), so the knob to
  drag is the one along the scene's own axis. An axis into the screen is drawn
  obliquely. All arms start at one origin: when the axis out of the view's plane
  would overlap another (height and +X or +Y both run up in `Top` looking east
  or south), it leans 45 degrees away. A view too small for it has none.
- **Slice cut** (`slice_cut`, `src/math/slice_cut.hpp`): the sliced axes'
  world bands, handed to the geometry walk (`geometry_frame::cut`), shadows,
  picking and overlays. It counts in the selected map's cells and levels when
  it has structure, else the scene grid's. Tilemaps are cut face by face,
  other objects whole, by their position and height; screen-space layers never.
  Game views and offscreen renders are never cut. State is shared by the views
  and transient.

## 5. Hierarchy

### 5.1 Tree model

The `Table`-backed row list (09 §3) is replaced by nested `TreeNode`s: the
objects of the active layer. The scene and the layers were the tree's top
levels until they moved to the Layers panel (09 §3, "Layers panel"):

```
 Layers                      Hierarchy
 🎬 Demo             + ✎      + [Search L]
   ≡ Back  [x0.5]              💡 Light
   ≡ L                       ▾ ▣ Character
   ✎ Plan  (3)                   ▣ Shadow
```

- Each node uses `open_on_arrow: true`. A label click selects (the
  `clicked` event) and the arrow toggles (`toggled`). Expand state stays in
  the server-side `collapsed_` set (09 §3), now updated from `toggled`
  rather than from a double-click.
- `icon` comes from `editor_icons::object_icon(obj)` (§9.3).
- `selected` mirrors `editor_manager::is_selected()`. wish's `TreeNode`
  already scrolls a node that becomes selected into view, so a selection
  made in the viewport reveals its row. On selection the hierarchy also
  removes every ancestor from `collapsed_` so the row exists to be
  revealed.
- `rows_` is kept as the DFS pre-order list of *addressable* nodes (same
  struct, plus the `TreeNode`'s wish id). Shift-range selection, the
  reparent descendant guard and multi-remove's ancestor skip keep using
  its contiguity property unchanged (09 §3).
- **Rebuild cost.** The tree is rebuilt only when what it shows changed, and
  its context menus are filled on demand (09 §3). Lazy child creation on
  `toggled` (wish's documented large-tree pattern) is a later optimization if
  profiling needs it.

### 5.2 Interaction (needs wish `TreeNode` additions, §12 W1)

| Gesture | Effect |
|---|---|
| Click label | `select()`. Layer and scene rows are in the Layers panel (09 §3). |
| Ctrl+click / Shift+click | `toggle_selection()` / range select. Needs `ctrl`/`shift` in `clicked`'s payload. |
| Double-click label | Frame the object in the Scene view (Unity). Needs `activated`. |
| Drag a node onto a node | Reparent (unchanged command and guards). Needs drag/drop on the node's own item. |
| Right-click | `ContextMenu` child of the node: Create Child ▸ (class menu), Rename (F2), Duplicate (Ctrl+D), Delete (Del), Frame (F). Needs `ContextMenu` attached to the node item. |
| F2 / Rename | `editor_manager::request_rename()`; the Inspector focuses its name field (`InputText.focus_request`, §6.1). There is no inline tree edit: an in-tree `InputText` is a separate interaction model wish's `TreeNode` lacks, and Unity's own F2 is equivalent in effect. |

### 5.3 Panel toolbar

A row above the tree holds:

- a `+` icon `MenuButton`: the create-by-class menu (09 §3's
  `populate_create_choices()`), with an icon per item and one `Menu` per
  class `Category`. It creates under the primary selection when one
  exists, and in the editor's active layer otherwise
  (spec/25_camera_parallax/DESIGN.md section 3.3).
- a search `InputText` (hint "Search <layer>") over that layer. A non-empty filter shows matching
  objects plus their ancestors, all expanded, and is applied in
  `refresh_from_scene()`.

The text "Remove" button is dropped in favor of Del and the context menu.

### 5.4 New command

`duplicate_object_command`: clones the subtree (the same clone
`remove_object_command` already makes for undo), assigns fresh ids through
`object::create()`'s id path for every cloned node, inserts the clone as
the next sibling with the name suffix " (1)", and selects it. Undo removes
the clone.

## 6. Inspector

### 6.1 Header

One row, Unity-style: the object's class icon, then a full-width name
`InputText` committing on Enter or deactivation (`set_field_command` on
`"name"`), then a ⋮ `MenuButton` (Duplicate, Delete, Copy ID). A second,
dimmed line shows `ClassDisplayName | #id`. This replaces the "Selected:" and
"Class:" lines; the object's own `name`/`id` fields are `Hidden`, so they
leave the field table. A registered object subclass's own fields get a
collapsible section named after the class. With multi-selection the
Inspector shows the primary selection (the status bar shows the count).

### 6.2 Component sections

Each component is a `CollapsingHeader` labeled with its icon and
`DisplayName`, open by default. The collapsed set is remembered per
component class in a server-side `std::set<key_t>`, so it survives the
rebuild on every commit. The header's `ContextMenu` child (right click, or
the header's own "more" button via `menu_button`, W8) offers Remove
Component.

The 09 §4 note "Component sections have no collapse/expand" is superseded:
wish's `CollapsingHeader` is now server-authoritative (`open` forced every
frame), which removes the oscillation that motivated it. Step 4 of the
plan verifies this with a regression test before the switch.

### 6.3 Property rows

These come from wish's `object_inspector`, fixed and extended in wish
(§12 W2–W4):

- **I1 fix.** An `ObjectInspector` measures as its full table height, so
  sections never overlap. The stray numerically keyed `TableRow`s are
  removed. Rows size to the tallest cell (no clipped inputs).
- **Label column.** Fixed at ~40% of the width and resizable, with labels
  left-aligned and ellipsized and the full name in a tooltip. The
  per-section "Select a field to see its description." line goes away;
  field descriptions become hover tooltips on the label (Godot/Unity
  behavior).
- **Vectors.** `std::vector<float>` of size 2–4 without `ColorField`
  renders as a `DragFloatN` with colored X/Y/Z/W axis tags (red/green/
  blue/gray, as both engines use), one `changed` per committed drag, and
  the same component count.
- **Angles.** A field tagged with the wish attribute `wish::Angle`
  (`object_inspector.hpp`; a wish-side subclass of `bison::attribute`, so
  no bison change) is displayed and edited in degrees and stored in
  radians.
  `pose_component::"rotation"` gets it.
- **Colors.** `ColorField` renders as a full-width swatch with no inputs
  (`NoInputs`), opening the picker on click.
- **Ordering.** Fields follow the `Order` attribute. Pose gets
  Position < Rotation < Scale < Depth (today it shows Scale first).
- **Asset references** (`DropTarget` fields) keep the drag-and-drop
  reference button (09 §4). A picker listing compatible loaded assets is
  not implemented (section 14).
- The mesh's hand-built sprite shader rows (shader params and textures,
  spec/42_sprite_surface/DESIGN.md) use the same row style.

### 6.4 Add Component

A full-width "Add Component" button (icon `add`) at the bottom opens a
`MenuButton` popup grouped by component class `Category`, with an icon per
item. It replaces the unlabeled `Combo` and "Add" button. Classes already
attached are disabled rather than hidden, so the user sees why they cannot
add them. A search box inside the popup (Unity) is a later enhancement: it
needs a text field inside a `MenuButton` popup, which wish does not have.

## 7. Assets panel

- **Two panes** in a `Splitter`. On the left, a folder tree of `TreeNode`s
  over `resource_dir` (excluding the wish and genie icon folders). On the
  right, a breadcrumb `HorizontalLayout` (one flat `Button` per path
  segment), a search field, a tile-size slider, and the tile view of the
  current folder.
- **Tiles** wrap to the panel width through a wish `WrapLayout` (§12 W5),
  replacing `kTilesPerRow`. Each tile is a childful `Selectable`
  (thumbnail or type icon, plus a caption ellipsized to the tile width,
  with the full path in a tooltip) that keeps its drag source (09 §6).
  Non-image files show their type icon (§9.2) instead of an extension
  button.
- A single click on a folder tile, a tree node or a breadcrumb navigates.
  (Opening a `.scene` from its tile is left to File > Open, section 14.)
- Atlases still expand into per-image tiles (09 §6), shown as a virtual
  folder `demo.atlas/`.

## 8. Navigation panel

`NavMeshEditorWindow` drops its raw label-right widgets for a two-column
property grid (an `ObjectInspector` over the scene's `nav_*` fields where
possible, otherwise hand-built rows in the same style). Fields are grouped
into Bake and Test Path sections (`CollapsingHeader`), with Bake and Find
Path as full-width primary buttons. It docks as a tab beside Assets. "Pick
in viewport" for the test path stays out of scope (09 §5).

## 9. Icons

### 9.1 Source and style

The same source as wish's built-in icons: Google
[Material Symbols](https://fonts.google.com/icons) (Apache-2.0), style
Outlined, weight 400, fill 0, optical size 48, rasterized white on
transparent at 64x64 so wish tints them to the text color
(`extern/wish/resources/README.md`). This keeps genie's icons visually
identical to wish's. genie uses a wish icon (`res/icons/<name>.png`)
whenever one fits, and ships only the ones wish lacks.

- `tools/icons/fetch_icons.py` reads `resources/embedded/icons/icons.json`
  (genie file name → Material Symbols name). For each entry it downloads
  `https://fonts.gstatic.com/s/i/short-term/release/materialsymbolsoutlined/<name>/default/48px.svg`,
  sets the fill to white, and rasterizes it to 64x64 PNG (`cairosvg`). It
  is run by hand when the set changes; the PNGs are committed. A build
  needs no network or SVG toolchain.
- The license and source are recorded in
  `resources/embedded/icons/README.md`.

### 9.2 Delivery

The PNGs are embedded in the genie binary (`bin2header.cmake`, as the
`web_deferred` assets are) and written read-only into every session's
sandbox at `genie/icons/<file>.png` by `genie::server::on_session_created()`.
From there every renderer resolves them like any sandbox file, through
`file_service::resolve_path()`: native SDL3, `web_deferred` and wasm alike.
`asset_window` excludes `genie/` exactly as it excludes wish's `res/`.
No wish change is needed.

### 9.3 Class icons by reflection

A genie-side attribute (no bison change, since a bison `attribute` is
open for subclassing):

```cpp
namespace bdg::genie { class EditorIcon : public bison::attribute { … std::string path_; }; }
// registration: (*proto)[dynamic::CLASS].addAttribute(attr<EditorIcon>("genie/icons/light.png"));
```

- `editor_icons::class_icon(key_t ns, key_t klass)` walks the `PARENT`
  chain for the first `EditorIcon` and falls back to `res/icons/file.png`.
  Menus (Create, Add Component) and Inspector headers use it.
- `editor_icons::object_icon(const object&)` picks an icon for a
  hierarchy row. It uses the object's own class icon if that is not the
  base `Object`. Otherwise it uses the highest-priority attached
  component's icon, in priority order Light > Camera > ParticleEmitter >
  Text > Video > AnimatedSprite > Audio > Rigidbody/Trigger > Mesh, and
  "empty" when there are none. The priority is a per-class integer on the
  same attribute (`EditorIcon(path, priority)`), so no class names appear
  in the editor (goal 4).
- Every component class also gets a class-level `Category` (Rendering,
  Physics, Audio, Animation, Effects, Navigation, Input, General), which
  groups Add Component.

### 9.4 Icon map

| Use | File | Material Symbol | From |
|---|---|---|---|
| Scene | `scene.png` | `movie` | genie |
| Layer | `layers.png` | `layers` | genie |
| Empty object | `object.png` | `check_box_outline_blank` | genie |
| Pose | `pose.png` | `open_with` | genie |
| Mesh / sprite | `sprite.png` | `image` | wish `image.png` |
| Light | `light.png` | `lightbulb` | genie |
| Text | `text.png` | `text_fields` | genie |
| Audio source / listener | `audio_source.png` / `listener.png` | `volume_up` / `hearing` | genie |
| Rigidbody | `rigidbody.png` | `sports_basketball` | genie |
| Trigger | `trigger.png` | `select_all` | genie |
| Animated sprite | `animation.png` | `animation` | genie |
| Video | `video.png` | `videocam` | genie |
| Particle emitter / attractor / force field | `particles.png` / `attractor.png` / `wind.png` | `grain` / `adjust` / `air` | genie |
| Nav terrain / blocking | `terrain.png` / `block.png` | `landscape` / `block` | genie |
| Tileset / tilemap / tile tools | `tileset.png` / `tilemap.png` / `tile_brush.png`, `tile_rect.png`, `tile_fill.png`, `tile_erase.png`, `tile_pick.png` | Material Symbols (see `icons.json`) | genie |
| Tile face selector (volume maps) | `tile_face_floor.png`, `_wall`, `_sides`, `_top` | genie's own dashed cubes (`tools/icons/draw_tile_face_icons.py`) | genie |
| Pan / Move / Rotate / Scale | `pan.png` / `move.png` / `rotate.png` / `scale.png` | `pan_tool` / `open_with` / `rotate_right` / `open_in_full` | genie |
| Grid / Snap | `grid.png` / `snap.png` | `grid_on` / genie's own magnet over a grid (`tools/icons/draw_snap_icon.py`) | genie |
| Frame selected / reset camera | `frame.png` / `center.png` | `center_focus_strong` / `filter_center_focus` | genie |
| Play / Pause / Step | — / — / `step.png` | — / — / `skip_next` | wish `play`/`pause`, genie |
| Shader / atlas / font asset | `shader.png` / `atlas.png` / `font.png` | `gradient` / `grid_view` / `font_download` | genie |
| Undo / Redo / Add / Delete / Search / More / Save / Folder | — | — | wish |
| Create > UI widgets | `ui_*.png` (Text and Image reuse `text.png`, `sprite.png`) | genie's own drawings (`tools/icons/draw_ui_icons.py`) | genie |

The registration step finalizes the exact list. Unused entries are not
shipped.

## 10. Theme and shortcuts

- **Theme.** `genie_theme.{hpp,cpp}` registers a `"genie"` theme with
  wish (dark slate panels, a blue accent for selection, active tool and
  focused tab, frame padding 6x4, item spacing 6x4, rounding 3), and the
  `genie` app makes it the server's default theme
  (`server::set_default_theme`). A user's later theme change is respected.
- **Docking without Shift.** genie's three renderers set
  `io.ConfigDockingWithShift = false`: dragging a panel's tab docks it, as
  in Godot and Unity.
- **Shortcuts.** Bound with `MenuItem.shortcut`, `Button.shortcut` or
  `Shortcut` elements at `scope: "app"`, so they fire from any docked
  panel. Bare-letter tool keys (Q/W/E/R, F) follow wish's rule that bare
  keys never fire while a text field is being edited, which is the
  behavior both engines have.

| Key | Action | Key | Action |
|---|---|---|---|
| Q | Pan tool | Ctrl+Z | Undo |
| W | Move tool | Ctrl+Y, Ctrl+Shift+Z | Redo |
| E | Rotate tool | Ctrl+D | Duplicate |
| R | Scale tool | Del | Delete selection |
| F | Frame selected | F2 | Rename |
| Ctrl+S / Ctrl+O / Ctrl+N | Save / Open / New scene | Ctrl+P / Ctrl+Shift+P | Play-Stop / Pause (§11) |

## 11. Play mode

- `genie::context::simulation` (`running` by default, `paused`, `stopped`)
  plus `pending_steps` and `simulation_clock_reset` atomics. The render
  thread's `update_session()` (`src/server/session_tick.cpp`), the one place
  every manager is ticked, advances input, coroutines, animation,
  particles, video, physics and navigation only while `running` or for one
  pending Step frame; audio always ticks. Apps without the shell never
  leave `running`, so games and bindings are unaffected.
- **Clocks.** The tick-driven managers step by wall-clock time. Each
  (`physics_manager`, `animation_manager`, `particle_manager`,
  `coroutine_manager`) gains `reset_clock(preroll)`: a generation counter
  applied lazily by the next tick, so the time spent paused is never
  simulated in one jump, and a Step frame measures exactly ~1/60 s
  (preroll) even for a world created after the reset.
- `editor_manager::play()` (from edit mode) saves every loaded scene to
  `<resource_dir>/genie/play/<n>.scene` and records the undo depth;
  `stop()` reloads them under their names, deletes the files, truncates
  the undo stack back to that depth and clears redo (play-time edits are
  discarded, as in Unity), and drops selection entries that no longer
  resolve. `pause()` freezes; `step()` (from edit mode it first plays)
  pauses and queues one frame. `enter_edit_mode()` is the shell's start
  state.
- An editor session (`genie::server::set_editor_mode()`) is `stopped` from
  its creation, not from the shell's: the app loads the scene first, and
  frames drawn in between could run its scripts on the scene being edited.
- No scene file is written during a play session (File > Save / Save As are
  disabled, MCP `save_scene` refuses; prefabs refuse too): the live scene
  holds play-created objects and script-set values, and
  `genie.scene.load()` may even have put another scene under its name.
- UI: centered Play/Pause/Step toolbar buttons (Play checked while playing
  or paused, its tooltip switching to Stop), Edit menu items, Ctrl+P
  (Play/Stop), Ctrl+Shift+P (Pause), Ctrl+Alt+P (Step), and the Scene tab
  titled "Scene - Playing"/"Scene - Paused".
- Managers key their per-scene state by scene name, so a scene replaced by
  `stop()` (like File > Open) is picked up on the next tick.

## 12. Integration boundaries: wish changes

Each item follows CLAUDE.md's propose-then-approve process. The plan
proposes each one in the step that needs it, and does not implement it
before approval.

| # | wish change (implemented) | Needed by |
|---|---|---|
| W1 | `TreeNode`: `clicked` payload `{ctrl, shift}`; `activated` on double click; `double_click_toggles`; drag/drop and tooltip on the node's own row; a `ContextMenu` child opening on the row. | §5 |
| W2 | `ObjectInspector` measures and arranges as the vertical layout it renders as (the I1 overlap). | §6.3 |
| W3 | `ObjectInspector` presentation: `label_ratio`, description tooltips on names, `ColorField` as a `NoInputs` swatch, `DragFloatN` for 2-4 component vectors, `wish::Angle`. | §6.3 |
| W4 | New `DragFloatN` widget (axis tags, one commit per drag unless `live`); `DragFloat.width`. | §6.3 |
| W5 | `WrapLayout` (a `VerticalLayout` child is a tile stacked in a plain group). | §7 |
| W6 | `DockSpaceViewport` header strip: non-`Window`/`DockLayout` children render above the dockspace. | §3.2 |
| W7 | `Button.checked`/`enabled`; `MenuItem.shortcut_scope`. | §3.2 |
| W8 | `CollapsingHeader` `icon`, `ContextMenu` child, `menu_button`; `InputText.focus_request`; `ColorEdit` wide `NoInputs` swatch. | §6 |

No bison change was needed.

Everything else uses existing wish features: `DockLayout`,
`layout_reset_request`, `Window.visible`/`focus_request`, `MenuBar`'s
trailing label, `MenuButton`/`MenuItem.icon`, `Button.icon`, `Shortcut`,
`ContextMenu`, `CollapsingHeader`, `Splitter`, `Selectable` with children,
and `FileDialog`.

Changed earlier designs (updated): `spec/09_editor/DESIGN.md` §3 (tree
model), §4 (header and collapsible sections), §6 (Assets panel) and §8
(wiring through the shell); `spec/06_viewport/DESIGN.md` (fill mode).

## 13. Constraints and invariants

- **Session locking (09 §3, wish CLAUDE.md).** The shell creates its
  panels and every stamped element under the dispatch write lock (in
  `on_init()` or event handlers), never from a render function. The shell
  destructor follows 09 §3's dispatch-aware unsubscribe pattern.
- **Stamped elements** use `ui_element_ptr::create()` (09 §3) and both
  automation registrations.
- **Backend parity.** Viewport fill, Frame Selected and the overlay
  toolbar behave identically on both genie renderers (`sdl3_gpu`,
  `sdl3_gl`), plus wasm.
- **The dock layout version** is bumped whenever the default arrangement
  or a panel's root key changes, or users keep a stale `imgui.ini`
  arrangement.
- **Icons never block.** A missing icon file renders as no icon (wish's
  fail-soft image loading). It is never an error.
- **No class names in editor code** for icons or categories (goal 4).
  Tests register a test class with its own `EditorIcon`/`Category` and
  assert that it appears.

## 14. Deviations from the first draft

- No separate toolbar `Window`: the toolbar is the dockspace's header
  strip (W6). No Help menu.
- Open/Save use the shell's own modal, not wish's `FileDialog` (client
  driven, see §3.2).
- `Angle` is a wish attribute, not a bison one.
- Not implemented: the asset-reference picker (§6.3), Reset to Defaults
  and component reordering (§6.2), the search box inside Add Component,
  opening a `.scene` from its Assets tile, a zoom readout in the Scene bar,
  a separate snap toggle (snapping stays on Ctrl), the multi-object
  Inspector header, and a tinted Scene border for play mode (the Scene tab
  title shows the state instead).

## 15. Camera, Game view, GameShell, templates, reordering

- **Selection.** `find_object_at_point()` also hit-tests every visible
  `text_component` box (solid, no alpha test); `render_selection_outline()`
  draws the oriented bounds (mesh and/or text box through `world_transform()`)
  of every selected object in both render modes, hidden while playing.
- **Text.** `text_component` has `"font_size"` (world units, 0 = the font's own
  size). `render_text_overlay()` lays text out unrotated at box size x object
  scale x zoom, wraps at the box width (newlines break) and rotates the glyph
  vertices about the box centre, so rotation turns the text instead of
  resizing it. A rotated box is not clipped on its height.
- **Zoom.** Mouse wheel over the Scene view zooms toward the cursor with any
  tool (the right-drag zoom of the Pan tool remains).
- **Create templates.** `src/editor/object_templates.*`: recipes (object class
  + components + field values) parsed with bison's `from_json`; field values
  convert by the registered field type (enum labels, `"#RRGGBB[AA]"` colours,
  key names). A project's `editor/object_templates.json` (beside its
  `genie.project`, so per project and not baked) replaces the built-in
  set; registered `Object` subclasses still get a plain entry. The Edit/
  Create menu, the Hierarchy `+` button and its context menu share
  `object_create_choices()`. One create = one undo group.
- **Reordering.** Objects carry a hidden `"sibling_order"` (bison children are
  an unordered map); Hierarchy sorts by it. Dropping on a row's top/bottom
  quarter inserts as a sibling before/after, the middle nests.
  `reparent_object_command::set_sibling_order()` renumbers the new parent's
  children and restores the old values on undo. wish's `dropped` payload gained
  `"rel_y"` (0..1 position within the target row) for this. Children keep
  their local transform, so a moved subtree moves with its parent.
- **Async rebuild.** `asset_window::rebuild()` starts the asset processor on a
  detached worker that streams its output into the Log, advances the toolbar
  `ProgressBar` per baked asset under the session lock, then reloads assets on
  completion. One rebuild at a time; the window cuts the worker's back-pointer
  on destruction.
- **Camera and Game view.** `camera_component` (enabled, priority, size,
  clear flags/background, gamma, exposure, colour filter). A `Viewport` with
  `"game_view"` renders through the enabled camera with the highest priority
  (position from its object, zoom = view height / (2 x size)), applies
  gamma x exposure x filter through the composite tint and hides all editor
  overlays. Real post-processing (effect slots, HDR, internal resolution)
  is spec/34_post_processing; without effects the tint path is unchanged. Camera
  rotation is not applied yet. EditorShell docks a "Game" panel with the
  Scene view (dock layout version 3). The panel shows what the player would:
  its Viewport's `"reference_size"` is the project's resolution
  (`project::resolution()`: `video.*` of the manifest's settings, not config
  `video.*`, which sizes the editor's window), letterboxed, because a view
  shaped like the panel shows world outside the game's framing and UI. The panel's aspect
  menu (4:3, 16:9, 16:10...) picks another ratio at the project's height, or
  Free, which fills the panel; the choice is not saved. `"pixel_snap"` (pixel art): the zoom
  rounds down to an integer (at least 1) and the position snaps so integer
  world coordinates land on integer screen pixels, odd viewport sizes
  included (`camera_component::snap_to_pixels()`).
- **GameShell.** `src/editor/game_shell.*`, `--mode=game`: one full-window
  game Viewport (`edge_to_edge`: no theme padding), no editor panels; the scene
  simulates from the first frame. EditorShell's `"scene_path"` field names the
  file the scene came from, so File > Save writes back to it.

  *Layers (back to front).* The game `Window` is a plain undocked window
  (`NoDocking|NoMove|NoResize|NoBackground|NoBringToFrontOnFocus`) that the
  renderer sizes to the whole window each frame (`context::player_window`), so
  docking never resizes the game or its pixel-snapped zoom. In front of it is
  the `DockSpaceViewport` host with `passthru`: its empty central node is
  transparent and passes input to the game (the standard ImGui overlay
  pattern; ImGui orders `NoBringToFrontOnFocus` windows by creation, later ones
  further back, so the game window, created after the host, lies behind it).
  Then the panels (ordinary dockable windows: they float by default and dock
  into the host when dragged onto it) and the overlay menu bar window.

  *Panels.* F3 performance, F4 `debug_window` (view combo plus grid/
  navigation/collision checkboxes), F5 `log_window`. The Debug panel drives
  the editor's View-menu state; `editor_manager::game_debug_tools()` (set only
  while it is open) makes `genie_ui_renderer` honor that state in a game view
  -- the editor's own Game view still ignores it. Panels open at the top-left
  (Performance), top-right (Debug) and bottom-right (Log), from the game view
  size the renderer publishes. Config `perf|debug|log|overlay.key/.allow`
  rebind or disable the shortcuts.

  *Overlay (F12).* `input_manager` polls SDL directly, so a click or keystroke
  in a panel would also reach the game. While the overlay is open
  `input_manager::set_captured(true)` makes every device read as neutral (the
  mouse position still tracks): held actions end like a release and resume as
  fresh presses; the renderer also skips game-UI routing and script pointer
  events and draws a translucent black layer over the whole window. A `Window`
  (`bar`, hidden unless the overlay is open, so it takes no input) holds the
  `MenuBar`: Panels (Performance > Compact/Full, Debug, Log) and Game (Pause
  While Open = `simulation_state::paused` while open, Resume). The renderer
  sizes it to the window width and one menu bar's height (and lowers
  `WindowMinSize.y`, or ImGui would pad it). It must not use
  `NoBringToFrontOnFocus` (such a window is created behind the game).
  Closed, the panels keep showing but get `NoMouseInputs|NoNavInputs|
  NoNavFocus`. wish's own server overlay (`imgui_server_overlay.cpp`) is
  host-side ImGui code drawing all its pages inside one full-viewport window;
  the genie panels are separate wish forms, hence the dockspace instead.

- **Continuous redraw.** wish only draws while a session is dirty. `update_session()` keeps the session dirty while the simulation is `running` (play mode, `GameShell`), so viewports refresh without input; edit mode stays idle. The rate cap is `wish::server::set_max_fps()`, set from config `render.fps` (default 60).

The right dock area opens on the Inspector: its other tabs (Tiles, Sketch,
History) set `NoFocusOnAppearing`, because a window takes its tab when it
first appears and wish renders top-level windows in no fixed order.

## 16. Inspector, Assets and viewport conveniences

- **Inspector title row:** visibility (eye), lock and expand/collapse-all
  buttons. A locked Inspector keeps showing its object whatever is selected
  elsewhere. Multiline fields wrap.
- **Selected asset:** "Open Externally" hands the source file to the system's
  file association.
- **Assets panel:** "+" creates an asset (source, `.meta`, `.info`) in the
  current folder; a tile's context menu renames (with its `.meta`/`.info`;
  references are not rewritten) or deletes it (`src/editor/asset_files`).
- **Viewport:** right click without a drag opens the Create menu; the object
  goes under the selected one, else in the active layer.
- **Navigation panel:** its bake settings are the scene's own navigation
  properties, edited through the same undoable command.
- **DPI:** in editor mode the style, fonts, window and fixed layout widths
  follow the display scale (`src/imgui/ui_scale.hpp`; `GENIE_UI_SCALE`
  overrides it). The `editor.dpi_scaling` config key (default `true`) turns it
  off. Widgets built at runtime scale their own sizes (`ui_px`,
  `scale_ui_sizes`). A change of monitor applies on the next start.
- **Font:** both renderers start with wish's embedded Google Sans
  (`src/render/ui_font.hpp`), at `--font_size` times the display scale. It is
  read from the archive in the binary, not from a session's `res/` folder,
  because the renderer starts before any session exists.

## 16. Dropping assets to create objects

Dragging an Assets-panel tile onto the Scene view, the Hierarchy or the
Layers panel's scene row creates an object for it (`src/editor/asset_drop.*`).

- **One template per asset kind.** The kind is the tile's drag class. A
  template is one create-template entry (section 15) with the placeholders
  `{path}` (the asset's reference) and `{name}` (image name or file stem),
  substituted as JSON-escaped text before parsing. Built-in templates are
  compiled in, like the create templates; a project's
  `editor/asset_templates/<drag class>.json` replaces or adds one.
- **Prefabs** need no template: they become linked instances (spec/24).
- **Built-in kinds:** `AtlasImage`, `SoundAsset`, `VideoAsset`, `FontAsset`,
  `ScriptAsset`, `TilesetAsset`, `AnimationAsset`, `ShaderAsset`. A loose
  image file (`TextureAsset`) has none, because a sprite shows atlas images
  only; post effects belong to a camera's slots.
- **Asset fields** are set through the component's setter named by
  `AssetRef`, as the Inspector does. State that no field value expresses
  (a script slot) is a `"calls"` entry with an explicit undo method.
- **Placement.** The Scene view puts the object under the cursor, as a child
  of the selected object (the selection is kept). The Hierarchy places it on,
  before or after a row, or at the end of the shown layer below the rows, and
  selects it. One drop is one undo step, including a package link (spec/36).
- **Two drop types.** Hierarchy rows move objects and accept assets, so
  wish's `"drop_type"` takes a comma-separated list.
