# Editor UI performance report

Why the Performance panel shows "UI and editor" as the largest CPU cost, and
what to do about it.

**Status: implemented**, except UI-9; section 10 has the results and the
reasons. Sections 1 to 9 are the analysis as it was
written, before the changes: measured at commit `6c31c5c` (wish `d45825f`), with
the numbers for the proposed changes from the prototypes in `prototypes/`.

Priorities: **P1** makes the editor slow in scenes of a few hundred objects,
**P2** worth doing, **P3** when the file is open anyway. Effort: **S** under a
day, **M** a few days, for a person who knows the code. The Repo column says
where the change goes: `wish` is the `extern/wish` submodule.

## 1. Summary

The panel is right: the editor UI is most of the CPU time, and its cost grows
with the number of rows in the Hierarchy, visible or not. With 500 objects in
the active layer a frame takes 19.5 ms, 98% of it UI, which already misses
60 fps. Three causes explain nearly all of it, and none needs a redesign.

1. **Every frame, the layout pass measures widgets that are not shown** (UI-1),
   mainly the closed right-click menu of every Hierarchy row, 46 items each.
2. **Every row, tile and icon is drawn in full even when scrolled out of view**
   (UI-2, UI-3).
3. **Selecting an object rebuilds the whole Hierarchy** (UI-4), menus included.
   One click takes 0.37 s with 500 objects and 1.3 s with 2,000.

| Case | Now | With the prototypes |
|---|---|---|
| Frame, 10 objects | 1.26 ms | 0.80 ms |
| Frame, 100 objects | 2.75 ms | 0.96 ms |
| Frame, 500 objects | 19.5 ms | 1.40 ms |
| Frame, 2,000 objects | 78 ms | 2.94 ms |
| Frame, `hub` demo scene | 1.73 ms | 1.47 ms |
| Frame, Assets folder with 600 files | 8.6 ms | 1.0 ms |
| Frame, Log panel with 500 lines | 4.3 to 7.0 ms | 1.1 to 1.3 ms |
| Hierarchy refresh per click, 500 objects | 368 ms | 2.2 ms |
| Hierarchy refresh per click, 2,000 objects | 1,263 ms | 13.7 ms |

Start with UI-1, UI-2 and UI-4: small changes that give most of the gain.

In a small scene the UI is still the largest share after the fixes (75% with 10
objects) because there is little else to do. That is 0.6 ms and not a problem.
A built game does not run the editor panels at all (UI-10).

## 2. How this was measured

- The editor ran headless in a 4-core container without a GPU, `sdl3_gl`
  backend, RelWithDebInfo, 1600x900 window, default panel layout.
- `GALLIUM_NOOP=true` makes the software GL driver skip drawing pixels. Without
  it `ui_submit` takes about 15 ms of pixel work that a GPU would do. Only use
  it on a copy of a project: the editor saves the thumbnails it renders, and
  these are garbage in this mode.
- Frame numbers are the median `work` of the Performance panel's own data
  (`get_performance_stats`) in play mode. Repeated runs differ by about 10%;
  the Log case, which changes while it is measured, varies more.
- The test scenes hold N empty objects in one layer, out of view, so only the
  Hierarchy grows. A nested tree with collapsed branches shows fewer rows.
- "Now" and "with the prototypes" are the same binary with the changes switched
  off and on. Switched off, it matches the unmodified build.

**Not verified:** a real GPU, `sdl3_gpu` (the default backend), Windows, and
your machine and project. The widget code is shared by both backends, so the
causes hold for both; the milliseconds will differ.

## 3. Where the time goes

Profile of a frame with 500 objects (share of CPU samples):

| Part | Share | Finding |
|---|---|---|
| Measuring the widget tree (`measure_node`) | 63% | UI-1 |
| Finding the files of icons that are already loaded | 14.5% | UI-2 |
| Rest of drawing the widgets, mostly rows | about 17% | UI-3 |
| Everything else in the frame, scene included | about 5% | |

Adding the changes one after another, 500 objects, `ui_widgets` time:

| Changes | ms | UI draw calls |
|---|---|---|
| None | 19.3 | 686 |
| UI-1 | 9.1 | 686 |
| UI-1 + UI-2 | 2.6 | 686 |
| UI-1 + UI-2 + UI-3 | 0.9 | 211 |

There are two separate kinds of cost, and the panel shows only the first well:

- **Per frame**, on the render thread: counted as "UI and editor".
- **Per event** (a selection, an edit, a log line): panels rebuild their widgets
  on the event thread while holding the session lock. The render thread waits,
  and the wait is counted as "Other" or shows up as missing frames. With 2,000
  objects, a frame during clicking had 1,729 ms of "Other".

## 4. Findings: cost per frame

### UI-1: do not measure widgets that are not shown

P1, S, wish. `measure_node()`, `src/imgui/imgui_layout.cpp`.

For a class without its own measure function (TreeNode, Menu, ContextMenu,
CollapsingHeader, TabItem, Window and others) the function takes the size from
the previous frame, then still measures every descendant and throws the results
away. That includes closed menus, collapsed nodes and inactive tabs.

**Change:** remove that recursion. A nested layout that is really drawn measures
itself in `ensure_arranged()` when its size is not fresh, so nothing is lost.

**Effect:** 19.3 to 9.1 ms. **Checked:** the 175 tests in wish's
`test_imgui_layout`, `test_imgui_renderer`, `test_drag_drop` and
`test_children_order` pass with the change.

**Test to add:** a closed ContextMenu with 1,000 items is not measured, and a
layout inside a CollapsingHeader has the right size on its first open frame.

### UI-2: remember the path of an icon

P1, S, wish. `load_image_texture()`, `src/imgui/imgui_ui_renderer.cpp`.

For every icon on every frame, `file_service::resolve_or_fetch()` normalizes two
file paths, compares them and builds a string, only to look up a texture that is
already loaded.

**Change:** keep a map from (resource directory, source) to the resolved path,
inside the renderer.

**Risks:** store successful results only, because an image from a URL resolves
to empty until its download ends. Include the `allow_absolute_paths` and
`allow_url_fetch` settings in the key, since they are the sandbox check. The
prototype does neither. Texture reloading is unaffected: it goes by path.

**Effect:** 9.1 to 2.6 ms on top of UI-1.

### UI-3: skip rows and tiles that are scrolled out of view

P1, M, wish. `render_node()`, `render_table()` and `render_wrap_layout()`.

A Hierarchy of 500 rows shows about 25, but all are submitted with their icon,
button, tooltip, drag source and menu. Log and other tables, and the Assets grid,
do the same.

**Change:** when a TreeNode row, table row or tile is outside the clip rectangle
and its size is known from an earlier frame, only reserve its space.

| Where | Before | After |
|---|---|---|
| Hierarchy, 500 rows (after UI-1 and UI-2) | 2.6 ms | 0.9 ms |
| Assets, 600 tiles (all changes) | 7.9 ms | 0.6 ms |
| Log, 500 lines (table clipping alone) | 4.6 ms | 0.7 ms |

**Risks:**

- The last row of a table must always be drawn, because "scroll to the newest
  line" measures from it. The first prototype skipped it and
  `ScrollYTableSticksToTrueBottomAfterABatchOfNewRowsInOneFrame` failed; the
  version in `prototypes/` passes.
- Table columns that size to their content would only see the visible rows. Skip
  clipping for them, or keep the widest width seen.
- A row that is selected, being dragged or asked to scroll into view must still
  be drawn. The prototype covers the selected row only.
- The prototype skips closed and leaf rows. An open row with children is still
  drawn in full, so a deep open tree gains less until that is added.
- Automation cannot click a row that is not drawn; it must scroll there first.

### UI-5: remember that an optional field is absent

P2, S, wish. `cached_field()`, `src/ui/ui_element.hpp`.

Widgets cache a pointer to each field they read, but not the fact that it is
missing. `tooltip`, `drag_type`, `font_size`, `visible` and similar fields are
usually missing, so each is looked up again per widget per frame. Once the
changes above are in, these lookups are the largest single item left: about 15%
of all CPU samples.

**Change:** cache "absent" together with a counter that changes when a field is
added to the object. If the counter has to live in bison's `dynamic`, that is a
bison change and needs approval first; a dirty flag set by `ui_element`'s own
write paths may avoid it.

### UI-6: smaller per-frame waste

P3, S each, wish. Found by reading the code, not measured one by one.

- `render_combo()` splits its item list into strings every frame, even closed.
  Split it when the popup opens; the closed state needs only one item.
- `parse_hex_color()` copies the string and calls `stoul` for every colored
  label and row. Parse without a copy.
- `render_tree_node()` clips every label that has a row button, which costs one
  draw call per row. Clip only labels that do not fit. Tried with UI-3 active:
  no change in draw calls or time, so do it only if the file is open.
- The arrange functions allocate a vector per layout per frame.

## 5. Findings: cost per event

### UI-4: do not rebuild the Hierarchy when the selection changes

P1, S, genie. `hierarchy_window::refresh_from_scene()`,
`src/editor/hierarchy_window.cpp`.

The panel already avoids rebuilding when nothing it shows changed, but the
selection is part of that comparison. So each click deletes and recreates every
row with its button and menu.

| Objects | Hierarchy refresh per click | With the change |
|---|---|---|
| 10 | 7.7 ms | not measured |
| 100 | 78 ms | not measured |
| 500 | 368 ms | 2.2 ms |
| 2,000 | 1,263 ms | 13.7 ms |

The first frame after a rebuild is slow too (about 90 ms with 500 objects)
because no new widget has its fields cached.

**Change:** leave the selection out of `tree_signature()` and set `"selected"` on
the rows whose state changed. Expanding a collapsed parent still rebuilds,
because collapsed rows stay in the signature.

**Checked:** same picture as before with a selected object. genie's own
Hierarchy tests were not run on the prototype; run them, and add one that
checks a selection change keeps the same row widgets.

**Next step:** the 13.7 ms left at 2,000 objects is spent collecting all rows and
building the comparison string. A selection event can skip both.

### UI-7: build a row's right-click menu when it is opened

P2, M, wish and genie. `hierarchy_window::build_context_menu()`.

Each row carries its own full menu, including "Create Child" with every class:
46 items per row, about 23,000 for 500 objects. UI-1 and UI-4 stop this from
costing time per frame and per click, but opening a scene, adding or deleting an
object, and typing in the search box still rebuild all of it. With empty menus,
the slowest Hierarchy refresh with 500 objects fell from 164 ms to 12.5 ms.

**Change:** one shared menu filled for the row that was right-clicked. wish needs
an event for "menu about to open", or a ContextMenu that several rows can refer
to by name. The Assets tiles can use the same mechanism.

### UI-8: append to the Log instead of rebuilding it

P1 when scripts print every frame, else P2; S, genie. `log_window::refresh()`,
`src/editor/log_window.cpp`.

Whenever a line arrives, up to 10 times a second, all 500 rows (2,500 widgets)
are deleted and recreated. That took a median of 24 to 33 ms per refresh with the
session lock held, so the lock is busy for a quarter to a third of the time and
the render thread has to wait for it. This happens even when the panel is hidden.

**Change:** remove the rows that fell off the top and add the new ones; rebuild
only when the filter changes. Do nothing while the panel is hidden, and catch up
when it is shown.

### UI-9: keep the Inspector's widgets when only values changed

P2, M, genie. `inspector_window::refresh_from_selection()`,
`src/editor/inspector_window.cpp`.

Each scene change or selection recreates every section and the Add Component
menu. With one small component this takes 1.5 to 3 ms. In the unmodified editor
with 100 or more objects it took 24 to 35 ms, probably because the Hierarchy
rebuild beside it leaves memory fragmented; with UI-4 it is back to 1.2 ms.

**Change:** compare the object and its component list with what is shown, and
update values in place when they match. Build the Add Component menu on open
(UI-7). Measure again after UI-4 with an object that has many components: this
may not be worth it.

### UI-11: Assets panel scan

P3, M, genie. `asset_window::refresh_from_disk()` and `rebuild_view()`.

Reading the resource folder and rebuilding the grid takes about 30 ms for the
demo project and 73 ms with 600 more files, on the event thread. It runs when
thumbnails are ready and when files change. Scan off the lock and apply the
result, and find which folders have children in one pass instead of comparing all
folders with each other.

## 6. Findings: the Performance panel itself

### UI-10: tell the game's cost apart from the editor's

P2, S, genie. `src/perf/perf_advisor.cpp`, `src/editor/performance_window.cpp`.

The panel says "The game misses its frame budget. Start with the largest cost: UI
and editor". A built game does not pay for the Hierarchy, Inspector or Assets
panels, so this sends the reader to the wrong place.

**Change:** when "UI and editor" is the largest group in the editor, say that the
cost is the editor's and will not be in the game, name the largest group of the
game after it, and show the game's work without the editor next to the total.

### UI-12: the panel costs time while it is open

P3, S, genie. The panel took 0.65 ms per frame, almost as much as the rest of the
UI (0.8 ms), and UI-1 to UI-3 did not reduce it. It also updates all its sections
four times a second, even collapsed ones (read in the code, not measured).
Update only the open sections, and draw fewer plot points than frames when the
plot is narrower than the window of frames.

### UI-13: the wait for the session lock is not visible

P2, S, genie. Panel rebuilds are the worst stalls found here, yet they appear as
"Other". Add a counter or scope for time spent in panel refreshes on the event
thread, so that UI-4 and UI-8 can be seen and do not come back unnoticed.

## 7. Considered, not proposed

- **Drawing the editor less often** (a lower rate for panels while the game
  runs, or no redraw on mouse moves that change nothing). ImGui needs every
  visible window submitted each drawn frame, so this means caching draw lists.
  After UI-1 to UI-3 it would save under 1 ms per frame.
- **Moving the UI to another thread.** Same reason, and the session lock would
  have to change first.

## 8. Order of work

| Step | Findings | Repo | Why |
|---|---|---|---|
| 1 | UI-1, UI-2 | wish | 19.3 to 2.6 ms per frame at 500 objects, two small changes |
| 2 | UI-4 | genie | Removes the 0.4 to 1.3 s stall per click |
| 3 | UI-8, UI-3 | genie, wish | Log stutter; large lists and folders |
| 4 | UI-10, UI-13 | genie | The panel points at the right cause from then on |
| 5 | UI-7, UI-5, UI-9 | both | Scene opening and editing; what is left per frame |
| 6 | UI-6, UI-11, UI-12 | both | When the files are open |

Steps 1 and 3 need a wish commit and a submodule update.

A regression test that does not depend on timing: count the widgets measured and
drawn in a frame, and check that the count does not grow when a scene goes from
100 to 1,000 objects.

Also found: MCP `show_panel` on a hidden panel makes it visible but does not
bring it to the front; a second call does.

## 9. Reproducing the numbers

Work in a copy of the repository and of `projects/demo`.

```sh
git -C extern/wish apply ../../spec/68_editor_ui_performance/prototypes/01_wish_layout_icons_clipping.patch
git apply spec/68_editor_ui_performance/prototypes/02_hierarchy_selection.patch
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DWISH_ENABLE_AUTOMATION=ON \
    -DCMAKE_CXX_FLAGS=-I$PWD/spec/68_editor_ui_performance/prototypes
cmake --build build --target genie genie_asset_processor

python3 spec/68_editor_ui_performance/tools/editor_scenes.py <demo copy>
(cd <demo copy> && <repo>/build/tools/asset_processor/genie_asset_processor assets resources)
GALLIUM_NOOP=true EDT=1 WISH_EDP=0 python3 spec/68_editor_ui_performance/tools/measure_editor.py \
    --binary build/app/genie --project <demo copy> ed_500:play ed_500:reselect hub:play
```

Run once without measuring so that the thumbnails get cached. `WISH_EDP` is the
sum of the changes to switch on; 0 is the current behavior and 127 is what
section 1 reports.

| Value | Change |
|---|---|
| 1 | UI-1 |
| 2 | UI-2 |
| 4, 8, 32 | UI-3: tree rows, table rows, tiles |
| 16 | UI-6: label clipping |
| 64 | UI-4 |
| 128 | UI-7 estimate: menus stay empty, so they do not work |

The patches are for measuring, not for merging. The Log case used a script that
prints three lines per tick, the Assets case 600 small files in the root of
`resources/`.

With all changes on, screenshots of the editor with 500 objects are identical to
the current ones. In the `hub` scene a menu cursor in the game picture differs
between runs, with or without the changes; one run in three with the changes on
also differed in a single pixel of the Inspector, which was not explained.

## 10. Implementation and results

Measured like section 2, with the finished code. "Before" is section 1.

| Case | Before | After |
|---|---|---|
| Frame, 10 objects | 1.26 ms | 0.8 to 1.0 ms |
| Frame, 100 objects | 2.75 ms | 1.0 ms |
| Frame, 500 objects | 19.5 ms | 1.4 ms |
| Frame, 2,000 objects | 78 ms | 2.9 to 3.2 ms |
| Frame, `hub` demo scene | 1.73 ms | 1.5 to 1.8 ms |
| Frame, Assets folder with 600 files | 8.6 ms | 0.9 ms |
| Frame, Log panel with 500 lines | 4.3 to 7.0 ms | 1.1 ms |
| Performance panel, per frame while open | 0.63 ms | 0.35 ms |
| One click on an object, 500 / 2,000 objects | 368 / 1,263 ms (Hierarchy alone) | about 2 ms (all panels) |
| Log refresh, a script printing every tick at 60 fps | 24 to 33 ms | 1.7 ms |
| Assets panel, one Refresh, demo project | 36 ms | 2 ms |
| Assets panel, one Refresh, 600 files in the folder | 110 ms | 5 ms |

The two Refresh rows count the time under the session lock, which is what can
hold up a frame. The disk scan runs on a worker thread besides that.

Screenshots of the 500 object scene and of `hub` are identical to those of the
unmodified editor.

| Finding | Status |
|---|---|
| UI-1, UI-2, UI-3, UI-6 | Done in wish (`src/imgui/DESIGN.md`, "Clipping" and "Image paths"). Table rows are skipped in any table, not only one that scrolls by itself. |
| UI-4 | Done. A selection only marks rows. |
| UI-5 | Done, in bison. The explanation above is partly wrong: `Element` gives most of these fields a default, so they are found and cached. The optional ones that no class declares were looked up again on every read, 20% of a frame with 2,000 objects. bison's new `field_cache` remembers that a field is missing until the object may have gained it, and wish and genie use it for all their cached fields. bison's own lookup table is also two to three times as fast. |
| UI-7 | Done for the Hierarchy, with wish's new `ContextMenu.lazy`. |
| UI-8 | Done. New lines are appended; a hidden panel waits. |
| UI-9 | **Not done, not worth it.** All panels together take 2 ms per click, 2.8 ms with the components of `hub`. |
| UI-10, UI-12, UI-13 | Done. `editor_panels` covers every panel event, not only refreshes. |
| UI-11 | Done. The scan runs on a worker thread without the lock. Tiles and folders that are still listed keep their widgets, and a tile's menu is built when it is opened (`spec/09_editor/DESIGN.md` section 6). Entering a folder still creates its tiles: 16 ms on average over the folder with 600 files and `scenes`. |

`show_panel` and the Window menu now bring a panel to the front that was never
shown before.

**Not verified:** a real GPU, `sdl3_gpu` with a window, and Windows.

Section 8's regression tests are in wish's `tests/test_imgui_clip.cpp` (the
number of rows drawn does not depend on the length of a list) and in genie's
panel tests (selecting, and new log lines, keep the existing widgets).
