# Sketch layers

Draw a hand-made sketch over a scene to show where things should go (a wall
here, the spawn point there, the enchanted forest in this corner) and let an
MCP agent read it. Design: [spec/32_sketch_layer/DESIGN.md](../spec/32_sketch_layer/DESIGN.md).

## Drawing

Press **K** (or *View > Sketch Mode*, or any tool button in the **Sketch**
panel). The first time, a sketch called "Sketch" is created for you.

| Key | Tool | |
|---|---|---|
| `V` | Select | click, shift-click, rubber-band; drag to move; arrows nudge (Shift = 10x); `Del`; `Ctrl+D` duplicate; `Ctrl+G` group; `[` `]` back/forward (`Ctrl` = to back/front) |
| `H` | Hand | pan (middle-drag or `Space`-drag always pans) |
| `P` | Pen | freehand; closing the stroke makes an area |
| `L` / `A` | Line / Arrow | drag, or click points and double-click to finish |
| `R` / `O` | Rectangle / Ellipse | drag; `Shift` = square / circle |
| `G` | Polygon | click points, click the first to close (lakes, forests, no-go zones) |
| `C` | Cells | paint a shape cell by cell (below) |
| `T` | Text | click, then type the text in the panel |
| `S` | Symbol | pick one from the palette, click or drag to place |
| `X` | Eraser | drag across elements |

`Ctrl` snaps to the grid, `Esc` cancels the gesture (then clears the
selection). Every gesture is one undo step ("Sketch: draw rectangle").
Sketching is disabled while the game is playing.

**Colors.** Pick a swatch (stroke) or the pickers in the Style section. Stroke
color is the outline, line, ink, **text color** and symbol tint; fill color
paints areas (painting a fill on an unfilled area makes it solid). To write red
text: select the text and pick red.

**Cells tool.** Paint cells on a grid; the shape is whatever encloses them.
Brush (`1`-`5` for the size), rectangle, bucket fill (only for enclosed areas)
and erase (`Alt` or right-click while painting). Paint more cells or erase
cells to reshape it; an island in a lake is just unpainted cells. *Rounded
corners* softens the drawn outline only.

**Symbols.** The palette holds ~45 original level-design icons (trees, walls,
water, structures, spawn points, goals, chests, hazards, platforms ...). Placing
one fills in its name, role and tags, so a "Player spawn" icon already tells
the agent what it is. Add your own: drop SVG files in your project's
`sketch_library/` folder (optionally with a `manifest.json` like
`resources/sketch/library/manifest.json`); a project entry with the same id
replaces a built-in one. Supported SVG: paths, basic shapes, transforms, solid
colors, dashes; no text, filters, masks or gradients. Regenerate the built-in
set with `python tools/sketch_library/generate.py`.

**Meaning.** Select an element and fill in *Name* (what you call it), *Role*
(`spawn_point`, `zone`, `wall`...), *Tags*, *Description* and *Notes* in the
panel (press Enter to apply).

## Sketching from the side

Sketches work in every Scene view. Each sketch has a **View**, at the top of the
Sketch panel: *Ground* (drawn in the top or isometric view) or *Side* north,
east, south or west (drawn in a side view, where up is height). A new sketch
takes the view of the active Scene view, and an empty one takes the view you
first draw in.

- A sketch shows in every view except where it would be edge on: a ground sketch
  is hidden in the flat side views. The Scene view tells you when the active
  sketch cannot be drawn on from there.
- Changing the View of a finished sketch moves the drawing to the new sheet with
  the same coordinates; undo brings it back. To plan both the map and its
  heights, use two sketches.
- A side sketch stands in the depth row (or column) being edited. Change its
  *Depth* in the Inspector.

## Several sketches

A scene can hold any number of named sketches ("Map design", "Art notes",
"Game logic"). Use the panel's sketch list, **New** and **Delete**, or
*Create > Sketch Layer*. The **active** sketch is the one you edit; other
visible sketches are drawn faded like tracing paper (the *Other sketches*
slider, 0.1-1). Each sketch has its own Visible and Locked toggles (here and in
the Layers panel). A sketch layer holds sketch elements only, never objects.

## The Layers panel

The **Layers** panel lists the scene and its layers, back to front. Clicking a
layer makes it the active one: the **Hierarchy** below shows only its objects,
new objects go into it, and the Inspector shows its fields, including its
**Name** (names are unique, case insensitive). Selecting an object in the Scene
view switches to its layer. Clicking the scene row at the top shows the scene's
own fields.

The scene row's two buttons (or *Create > Layer* / *Sketch Layer*) add a layer. Drag a layer row onto
another to reorder, or an object from the Hierarchy onto a layer to move it
there. Right-click a layer for *Frame Layer*, *Rename* and *Delete Layer*
(undoable, with its objects); `Del` deletes the selected layer.

## What the agent can and cannot do

The agent can **read** sketches and cannot change them (the server refuses it,
including `undo`/`redo` across a sketch step):

- `list_sketches` (names, visible/locked/active), `get_sketch` (elements in
  world coordinates with name, role, tags, colors as hex plus a name like
  "red", exact geometry with `detail: geometry`), `get_sketch_element`
  (including the scene objects already inside an area), `sample_sketch_area`
  (candidate positions inside a closed shape), `get_sketch_image` (a PNG with
  numbered badges and a legend).
- `get_selection`: what you have selected (objects or sketch elements), the
  active layer and sketch, and where you are looking (`cursor_world`).

Refer to a sketch by name ("look at the Map design sketch") or just say "the
forest": the agent searches names and descriptions. See [mcp.md](mcp.md).
