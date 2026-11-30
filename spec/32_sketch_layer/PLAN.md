# 32_sketch_layer — implementation plan

> **Implementation status (see each step's tag).** Steps 1-11 are implemented
> and tested; step 12 (demo scene, spec notes) is partly done. Deviations are
> listed per step and in "Deviations" at the end.

Implements [DESIGN.md](DESIGN.md): the sketch layer, hand-drawn rendering,
SVG symbols and palette, sketch mode, and read-only agent access with
selection. Section references ("DESIGN 5.2") point into that document.

**Ordering and dependencies.** Steps 1-6 and 8-9 are independent of the MCP.
Step 1 needs spec 31's tag library (`src/metadata/tags`, spec 31 step 1); steps
7, 10 and 11 need spec 31's `protected` error code and image content items
([../31_agent_metadata/PLAN.md](../31_agent_metadata/PLAN.md) steps 6 and 7) and
step 10 its search (step 4). If spec 31 has not landed, implement those pieces
first (or define the `protected` code in step 7 and note it in spec 31).

Follow the steps in order. Update this plan before diverging from it and tag
each step's result when done (`[done]`, `[done, deviated: ...]`). Every step
keeps the native build and the `wasm` preset building and all existing tests
green. Until step 8 no editor UI changes; until step 5 nothing is drawn; a scene
without sketch layers behaves exactly as before throughout.

## Step 1: data model and persistence

**Status: [done, deviated: tag normalization lives in `sketch_tool.cpp` (spec 31's `src/metadata/tags` is not implemented yet); the layer subclass loads polymorphically, no fallback needed; layers are addressed by collection key, names unique per scene]**

**Status: [partial]** Done: `src/sketch/sketch_cells.*` (chunked cell mask, 16x16, round-trip
chunks) and `src/sketch/sketch_palette.*` (named swatches, nearest name, hex), both in the
new `genie_sketch` library with tests. Not done: the bison `SketchElement`/`SketchLayer`
classes, registration, serialization, name uniqueness, `active_sketch`, and the three
verifications below.

**Goal:** `SketchLayer` and `SketchElement` exist, save, load and clone
(DESIGN 3, 4).

**Deliverables:**
- `src/scene/sketch_element.hpp/.cpp`, `src/scene/sketch_layer.hpp/.cpp`:
  classes, fields, attributes (`Description`, `Enum`, `Multiline`), registration
  in `genie_registry`; id allocation (`next_id`), draw `order`, limits (DESIGN 3.4)
  on add and on load; metadata normalization through `src/metadata/tags`.
- Verify and record: derived layer class loads polymorphically from the scene's
  `"layers"` collection; vector-of-`vec2` fields round-trip; an unknown layer
  class in a file is skipped with a warning. Deviation fallbacks are in DESIGN
  3.3 and 4.
- `CellShape` fields: chunked 256-bit masks (`cells`), `cell_size`, `corners`,
  20000-cell limit, empty-chunk erasure.
- Layer refuses `objects` additions. Sketch layer names unique per scene
  (case-insensitive; rename/create enforce it); scene `active_sketch` field
  (written only when sketch layers exist); `color4` stroke/fill fields and the
  named palette table (`src/sketch/sketch_palette.*`: names, hex, nearest-name).

**Tests (`src/scene/tests`):** save/load round trip of every element kind and
field; a scene without sketch layers is byte-identical to before; over-limit file
loads truncated with a warning; ids never reused after delete; duplicate sketch name rejected; two sketch layers in
one scene round-trip with `active_sketch`; nearest-name mapping of palette and
off-palette colors; `clone_ptr()`
keeps elements; adding an object to a sketch layer is refused.

## Step 2: geometry queries

**Status: [done]**

**Status: [done]** `src/sketch/sketch_geometry.*` over a plain `sketch_shape` (the
bison element converts to it in step 1); `genie_sketch_tests` (32 tests) pass. Convention:
rotation is about `origin`; box kinds span local `[0, size]`.

**Goal:** all spatial answers in one pure library (DESIGN 5.1, 8).

**Deliverables:** `src/sketch/sketch_geometry.hpp/.cpp` (`genie_sketch` static
library, no wish/SDL): `bounds()`, `center()`, `area()`, `contains(point)`
(rectangle/ellipse/polygon/closed freehand, rotated), `distance_to(point)`,
`intersects(rect)`, polyline simplification (Douglas-Peucker, <= N points),
cell shapes: chunk lookup `contains`, `cell_count`, `area`, bounds, `contours()`
(boundary tracing into outer rings and holes, 4-connectivity, corner vertices
only), row runs, flood fill with the 20000-cell guard;
`sample_points(element, count, min_spacing, margin, seed)` (blue-noise,
deterministic), world-space vertex export.

**Tests:** rotated rectangle/ellipse containment, concave polygon containment, cell shape containment/area for an L shape, a ring
(hole) and two islands; contours of each (ring has one outer + one hole; corner-touching
cells give two contours); flood fill stops on an open area;
open shapes never "contain", simplification keeps endpoints and stays within
tolerance, sampling is inside, respects spacing/margin and is deterministic per
seed, returns fewer points (not an error) when the area is too small.

## Step 3: rough generator and primitives

**Status: [done]**

**Goal:** element to draw primitives with the hand-drawn look (DESIGN 5.1, 5.2).

**Deliverables:** `src/sketch/sketch_rough.*` (seeded double-stroke lines,
ellipses, hachure/cross-hatch clipped to polygons, Chaikin freehand, roughness
levels), `src/sketch/sketch_primitives.*` (primitive list: stroke polyline,
filled polygon with ear-clip triangulation, `CellShape` primitives (even-odd
hachure with holes, merged row rectangles for solid fill, `Rounded` corner
cutting), text run; dashes; per-element cache
keyed `(id, revision)`; view culling).

**Tests:** same element/seed gives identical output; different seeds differ;
`Architect` output equals the authored geometry; jitter stays within the
documented fraction of length; hatch lines lie inside the polygon; concave
polygon triangulation covers the area (sum of triangle areas equals polygon area).

## Step 4: SVG asset

**Status: [done, deviated: no `.svg` toolchain: symbols are read directly from `resources/sketch/library` and the project's `sketch_library/`]**

**Goal:** SVGs load and flatten into the same primitives (DESIGN 5.3).

**Deliverables:** vendor `extern/nanosvg` (zlib; add to the third-party
notes); `src/assets/svg_asset.*` (parse, supported subset, flatten curves to
polylines, colors/strokes/box, limits, warnings for unsupported features);
audit of existing toolchains for a pass-through, else an `"svg"` toolchain
(`src/toolchains/svg_toolchain.*`: validate subset and size, copy to
`resources/`); roughening of SVG polylines; placeholder primitive for a missing
or broken SVG; tint override.

**Tests:** each supported element type flattens to the expected bounds; transform
and `viewBox` handling; oversize/invalid files rejected with a clear error;
unsupported features warn and are skipped; tint replaces colors; toolchain bakes
and a second run is a no-op.

## Step 5: editor overlay rendering

**Status: [done, deviated: automation screenshot tests not added; verified through the CPU raster of the same primitives]**

**Goal:** sketch layers are visible in the Scene view on both backends (DESIGN
5.4).

**Deliverables:** overlay pass in `genie_ui_renderer` (after text overlay,
before gizmo) consuming `sketch_primitives`; layer `visible`/`opacity`;
onion-paper layering (DESIGN 5.5): inactive visible sketches drawn first at
`opacity * inactive_alpha` (editor setting, default 0.35), active sketch last,
inactive ones excluded from hit testing and handles;
*Show Sketch* toggle in `editor_manager` and View menu; excluded in game mode and
play mode; handwriting font bundled in `resources/sketch/` and used for `Text`
and labels; scene-driven test fixture with one of each element kind.

**Tests:** automation screenshots on `sdl3_gpu` and `sdl3_gl` (when
available) show the fixture, differ from a no-sketch screenshot only inside
the sketch's bounds, and are identical frame to frame; two visible sketches: the inactive one's pixels are the active-strength
pixels scaled by `inactive_alpha` and colors are preserved (a red element stays
red); `inactive_alpha` 1 disables the effect; hidden layer, hidden
toggle and play mode draw nothing; existing render-parity goldens unchanged.

## Step 6: commands and tool interaction

**Status: [done]**

**Goal:** every sketch edit is an undoable command and the tools work
(DESIGN 6.2, 6.4).

**Deliverables:** cell painting (`C` tool: brush 1-5, rectangle, bucket, erase,
shift-line; chunk-delta command, selection/creation rules, grid overlay and brush
preview), `src/editor/sketch_commands.*` (add, remove, modify fields,
reorder, group/ungroup, duplicate, recolor (selection, one step, seed kept);
sketch-layer commands: create, rename (unique), delete, duplicate, reorder, set
visible/locked; `active_sketch` switching as editor state; `is_sketch()`; labels per DESIGN 6.4; gesture
merging per spec 29); `src/editor/sketch_tool.*` interaction state machine
driven by pointer/key events (all tools, snapping, constraints, rubber-band,
handles, nudge, cancel, tool lock), hit testing via step 2; sketch selection
exclusive with object selection; `history_kind` for sketch commands. No UI chrome
yet beyond the tools being callable from `editor_manager`.

**Tests (`src/editor/tests`):** each tool's gesture produces the expected element;
one gesture is one undo step; undo/redo restores elements byte-for-byte; locked
layer refuses edits; selection exclusivity; eraser removes only hit elements;
Esc cancels without a history entry; one paint stroke is one step and undo restores
the exact chunks (and removes a shape created by that stroke); erasing the
last cell then leaving deletes the shape; bucket on an open area refused; a
stroke far from existing cells makes an island of the same element; recolor keeps seed and undoes in one
step; sketch rename collision rejected; switching active sketch adds no history
entry; clicks never pick inactive sketches; play mode refuses edits.

## Step 7: MCP enforcement

**Status: [done, deviated: `protected` is defined here (spec 31 not implemented)]**

**Goal:** the agent cannot change sketches, before any UI makes them common
(DESIGN 9).

**Deliverables:** `require_not_sketch()` in `src/mcp/tool_helpers`, called by
every mutating tool taking a layer/object/scene target; `undo`/`redo`/
`jump_to_history` guard using `is_sketch()`; `protected` error code if not
yet defined; `set_info` target rejection; `get_scene_hierarchy` sketch rows
(`kind`, `element_count`).

**Tests (`src/mcp/tests`):** each mutating tool refused on a sketch layer; `batch`
containing a refused step aborts atomically; `undo` refused when the top step is a
sketch command and allowed otherwise; `jump_to_history` across a sketch step
refused; `collapse_history` allowed; no registered tool name creates, edits or
deletes sketch content (asserted over the tool list).

## Step 8: Sketch mode UI

**Status: [done, deviated: text is edited in the panel, not inline on canvas; wish automation drawing test not added (tool covered through `sketch_tool` tests)]**

**Goal:** easy-to-use drawing (DESIGN 6.1, 6.3).

**Deliverables:** mode toggle (toolbar button, View menu, `K`), auto-created
"Sketch" layer, shortcut routing that shadows `Q/W/E/R` in sketch mode;
`src/editor/sketch_panel.*` with Tools, sketch list (rows with name, eye, lock, active marker, `+`, rename,
duplicate, delete, reorder, `Tab` to cycle; mirrored in the Hierarchy), Style
(named color swatches + picker for stroke and fill, text color = stroke, fill
style auto-applied when filling a `None`-fill area, width, stroke style,
roughness, opacity, `inactive_alpha` slider; Cells tool option row (brush size,
mode, cell size, corners); hidden-active warning chip), Selected (metadata editor with `name` focus on
creation) and Elements list with filter and click-to-frame; Hierarchy rows for
sketch layers (pencil icon, eye, lock) and Create > Sketch Layer; icons added to
the Material Symbols set; inline text editing.

**Tests:** wish automation: toggle mode, add a second sketch and switch active,
toggle its eye/lock (Hierarchy and panel stay in sync), change a text
element's color to red and a lake's fill to blue; draw a rectangle with the mouse, edit its
name, undo; shortcuts do not trigger transforms in sketch mode; the panel
reflects selection; Hierarchy lists the layer; leaving the mode restores the
previous tool.

## Step 9: symbol library and palette

**Status: [done]**

**Goal:** quick level sketching from icons (DESIGN 7).

**Deliverables:** `src/sketch/sketch_library.*` (manifest parsing, two roots,
override-by-id, default metadata copy, search); the ~40 original built-in SVGs
and `manifest.json` under `resources/sketch/library/`; Symbols section in the
panel (category chips, search, thumbnails via the shared primitives, recents,
tooltip), Symbol tool placement (click/drag), project `sketch_library/` support;
`docs/sketch.md` library authoring section.

**Tests:** library lint (every file parses within limits, ids unique, files
exist, categories non-empty); project entry overrides a built-in id; unmanifested
SVG appears with a derived name; placing "Player spawn" yields an element with
the library's `role`/`tags`; palette search ranks by name over description.

## Step 10: MCP read tools and selection

**Status: [done, deviated: `search_metadata`/`get_project_context` do not exist yet, so the sketch is not added to them]**

**Goal:** the agent reads the sketch and the selection (DESIGN 8).

**Deliverables:** `src/mcp/tools_sketch.cpp`: `list_sketches`, `get_sketch`, `get_sketch_element`
(`objects_inside`, `overlapping_elements`), `sample_sketch_area`,
`get_selection` (objects, sketch, active layer, mode, tool, viewport and
`cursor_world` from the Scene view, `selection_revision`); `get_editor_state`
gains `selection_revision`; name-addressing of sketches (case-insensitive, `not_found` with closest names),
`visible`/`locked`/`active` flags, `color`/`color_name` outputs and `color?`
filter; `search_metadata` `sketch` and `sketch_layer` kinds;
`get_project_context` sketch block; `src/sketch/sketch_json.*` for agent JSON;
instructions and `genie://guide` text; `docs/mcp.md` tool list.

**Tests:** two sketches addressed by name, wrong case and typo (`not_found`
suggests), hidden sketch still readable with `visible: false`, color filter by
name and hex; a cell shape reports exact contours, holes, area and `detail: cells` runs;
`objects_inside` and `sample_sketch_area` use the cells (no point lands in a
hole); filters (`region`, `near`, `tags`, `role`, `kinds`) and bounded
output; world-space coordinates for a rotated element; `objects_inside` for
objects in and out of a polygon; `sample_sketch_area` determinism and no scene
change; `get_selection` for object-only, element-only, empty and multi selection
and revision bump on change; `search_metadata` finds an element by description;
nothing in these tools changes `revision()` or the undo stack.

## Step 11: `get_sketch_image`

**Status: [done, deviated: the image uses `stb_truetype` glyphs and returns the PNG through an image content item; `get_asset_preview` (spec 31) is not implemented]**

**Goal:** the agent can see the sketch (DESIGN 8, D4).

**Deliverables:** `src/sketch/sketch_raster.*` (antialiased thick polyline,
polygon fill, dashes, glyphs with `stb_truetype` from the bundled font) over the
shared primitives; badges and legend; `get_sketch_image` (`sketch(es)`, `region`, `width`
caps, `labels`, `ids`; default composites visible sketches without onion fading) returning PNG through spec 31's image content item via the
existing `png_encode`; an `empty sketch` result that says so rather than an
error.

**Tests:** rasterizing the step-5 fixture matches a stored reference within a
tolerance; pixel at a known world point lands where `world_rect` /
`pixels_per_unit` predict; legend ids match `get_sketch`; width cap; deterministic
across runs; works with no window or renderer.

## Step 12: demo, docs, specs

**Status: [partial: docs, README and MCP docs done; demo scene and end-to-end demo test not done; notes in spec 22/31/09/03 not added]**

**Deliverables:** a demo scene with a sketch layer ("level plan": forest area,
lake, wall, spawn, goal, with names/roles) as the worked example and test
fixture; `docs/sketch.md` (workflow, shortcuts, library authoring, what the
agent can and cannot do); `docs/mcp.md`; `README.md` iteration line and docs
row; notes in `22_mcp_server`, `31_agent_metadata`, `09_editor`, `03_assets`
designs; `spec/INDEX.md` status; an end-to-end MCP test against the demo
(`get_project_context` mentions the sketch, `get_sketch_element` on the forest
reports its objects, `sample_sketch_area` points all lie inside it).

## Completion criteria

- All steps tagged; native and `wasm` builds green; all new and existing tests
  pass; existing render goldens and scene files unchanged.
- A user can paint an irregular lake with an island using the cell tool, then
  reshape it by adding and erasing cells.
- A user can enter sketch mode with one key, keep several named sketches in a
  scene (toggling visibility/lock, the inactive ones shown as faded onion layers),
  draw an area, name and tag it, color text red and a lake blue, drop
  palette symbols, undo each gesture, and save/reload the scene with the sketch
  intact.
- An agent session against the demo can: find "the enchanted forest" by name in the "Map design" sketch the user named,
  read its exact outline and contents, view the sketch as an image, scatter
  points inside the forest, create objects there, and report what the user has
  selected and where they are looking.
- No MCP call (including `batch`, `undo`, `redo`) can create, modify, delete or
  revert sketch content.
- `DESIGN.md` updated for any deviation; `spec/INDEX.md` row says
  "Implemented".

## Deviations

- Spec 31 (agent metadata) is not implemented, so: tag normalization is a
  small local copy, `protected` was introduced here, and the sketch is not yet in
  `search_metadata` / `get_project_context`. When spec 31 lands those hook in.
- Sketch layers are identified by their `scene::"layers"` collection key, not by
  name: a rename changes the `"name"` field only (the key-name registry never
  changes a registered name), so selection, history and the active sketch stay
  valid. `layer_display_name()` is the one place a layer's current name is read.
- Added beyond the plan: Create > Layer / Sketch Layer, layer rename, delete and
  drag-reorder commands, the scene root as an Inspector target and an editable
  layer `Name` field (all undoable), and refusal of objects in sketch layers in
  `create_object`, `reparent_object` and prefab instantiation.
