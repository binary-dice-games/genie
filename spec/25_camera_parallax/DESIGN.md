# 25_camera_parallax — per-layer camera distance and parallax

## 1. Purpose / Scope

Give each `layer` a distance from the camera so that moving the camera (the
editor's Scene view pan/zoom, or the game's `camera_component`) moves each
layer by a different amount on screen, giving a 2D scene a sense of depth.
The editor's grid, snapping, gizmo and picking follow the same per-layer
projection, so objects are placed in the coordinates of the layer they live
on, and the grid shown is the one of the **active layer**.

In scope:

- A `"camera_distance"` field on `layer` and the per-layer view projection
  derived from it (section 4), plus a `"screen_space"` flag for layers that
  ignore the camera position (sky, HUD; section 3.4).
- Applying that projection everywhere a world position becomes a screen
  position, or back: culling, Forward and Deferred geometry, lighting,
  particles, text, overlays (grid, wireframe, selection outline, icons),
  gizmo, click-to-select, script pointer events.
- An editor **active layer**, selectable from the Hierarchy, that drives the
  grid, pan/zoom anchoring and where new objects are created; editing a
  layer's fields (including `"camera_distance"`) in the Inspector.

Out of scope:

- Physics, navigation and audio stay in each layer's own world coordinates,
  unprojected. Gameplay that interacts (collisions, pathfinding, spatial
  sound) is expected to live on distance-1 layers; parallax layers are
  decorative (section 6.8).
- Deriving G-buffer depth or draw order from distance (section 6.5).
- Camera rotation, perspective rotation, or a 3D camera.

Source files owned or changed:

| Path | Change |
|---|---|
| `src/math/view_2d.hpp` (new) | Header-only `view_2d` projection type (section 3.2). |
| `src/scene/layer.hpp/.cpp` | `"camera_distance"`/`"screen_space"` fields, `camera_distance()`/`parallax_scale()` accessors, `layer_to_view`/`view_to_layer` bison methods. |
| `src/imgui/genie_ui_renderer.cpp` | Every render/overlay/picking helper takes a `view_2d` instead of `(camera_x, camera_y, camera_zoom)`, and derives the per-layer view; `gizmo_view` is replaced by `view_2d`. |
| `src/editor/editor_manager.hpp/.cpp` | Active layer and layer selection state. |
| `src/editor/hierarchy_window.cpp`, `inspector_window.cpp`, `editor_shell.cpp` | Layer row selection, active-layer highlight, layer Inspector, grid label. |
| `src/editor/editor_command.hpp/.cpp` | `set_layer_field_command`. |

## 2. Design Goals

1. **One projection model.** A single formula (section 4) maps a layer's
   world coordinates to the screen for every consumer; no subsystem
   re-derives parallax on its own.
2. **Distance 1 is today's behavior.** A layer with the default distance
   renders, picks, snaps and lights exactly as before, so existing scenes
   and tests are unchanged.
3. **Same result in editor and game.** The Scene view camera and the Game
   view's `camera_component` go through the same per-layer projection.
4. **Place objects in the layer's own coordinates.** The grid, snapping and
   gizmo deltas for a layer are expressed in that layer's world units, so a
   grid cell is always `kGridSize` layer units and visibly grows for near
   layers and shrinks for far ones.
5. **Render-mode parity.** Forward and Deferred both apply it
   (`spec/01_core_architecture/DESIGN.md`, "Render-mode parity policy").
6. **Reachable through bison.** The distance is a field and the projection
   helpers are bison methods, so clients and scripts get it with
   no new export (`spec/01_core_architecture/DESIGN.md`, "Architectural
   decisions").

## 3. Key Abstractions

### 3.1 `layer::"camera_distance"`

`float`, default `1.0`. Distance of the layer from the camera relative to
the **reference plane** (distance 1, where one world unit is `zoom`
pixels). `> 1` is farther (moves less, looks smaller), `< 1` is nearer
(moves more, looks bigger).

- `camera_distance()` returns the field clamped to `[kMinCameraDistance,
  +inf)`, `kMinCameraDistance = 0.01`; a non-positive or non-finite value
  is treated as the minimum (or `1.0` when NaN), never an error.
- `parallax_scale()` returns `1 / camera_distance()`.
- Both are read once per layer per frame by every pass, so `camera_distance()`
  uses the hot-field pointer cache like `visible()`
  (`spec/04_scene_graph/DESIGN.md`, `component.hpp`'s "Hot field pointer
  cache").
- Persisted by `scene::save()`; a scene saved before this field existed
  loads with every layer at `1.0`.

### 3.2 `view_2d`

A plain value type (`src/math/view_2d.hpp`, no ImGui or scene dependency, so
it is unit-testable in `genie_math_tests`) describing how one coordinate
space maps onto one viewport:

| Member | Meaning |
|---|---|
| `camera` (`vec2`) | Camera centre, in reference-plane coordinates. |
| `zoom` (`float`) | Pixels per world unit for this space. |
| `size` (`vec2`) | Viewport size in pixels. |
| `origin` (`vec2`) | Screen position of the viewport's top-left (0 for an offscreen target, the ImGui item min for overlays). |

Operations: `to_screen(world)`, `to_world(screen)`, `visible_rect()` (the
world rect the viewport covers, used for quad-tree culling),
`to_clip(world)` (NDC, the existing `to_clip()` convention in
`spec/07_rendering/DESIGN.md`, "Clip-space orientation"),
`for_scale(s)` which returns the same view with `zoom * s`, and
`fixed_to_camera()` which returns the same view with `camera = (0, 0)`.

The viewport's **base view** is built once per frame from the `Viewport`
node (`"camera_position"`, `"camera_zoom"`) or the resolved game camera. A
layer's view is `layer_view(base, lyr)`: `base.fixed_to_camera()` for a
screen-space layer, else `base.for_scale(lyr.parallax_scale())`. That one
function is the only place a layer's fields turn into a view. This replaces both
the loose `(camera_x, camera_y, camera_zoom)` parameter triples and the
private `gizmo_view` struct in `genie_ui_renderer.cpp`.

### 3.3 Editor active layer

`editor_manager` holds an optional active layer key (transient, not
undo-tracked, like `show_grid()`), plus a selected-layer state for the
Inspector.

- Clicking a layer row in the Layers panel selects that layer (clearing the
  object and asset selection, the same mutual exclusion asset selection
  already has) and makes it active.
- Selecting an object makes the object's owning layer active (the layer
  stays active when the selection is later cleared).
- With no active layer set, or after the active layer is removed, the
  active layer resolves to the first reference-plane layer (distance 1, not
  screen-space) in draw order, else the first layer. In a scene with no
  parallax layers that is the first layer, the fallback "Create" already
  used (`spec/21_editor_ux/DESIGN.md`); in a parallax scene it is the
  gameplay layer rather than a background that happens to sort first.
- Invariant: whenever an object is selected, the active layer is that
  object's layer, so the drawn grid and the gizmo's move snap always agree.

The Layers panel highlights the active layer's row and the Hierarchy lists that
layer's objects. "Create" with nothing
selected creates in the active layer.

### 3.4 `layer::"screen_space"`

`bool`, default `false`. A screen-space layer is fixed to the camera: its
content does not move when the camera moves, for a sky backdrop or a HUD.

- Its view is the base view with `camera = (0, 0)` and the base `zoom`;
  `"camera_distance"` is ignored. Layer point `(0, 0)` is the viewport
  centre.
- It keeps the camera's zoom, so in the game a backdrop covers the same
  fraction of the view at every window size (the zoom follows
  `"orthographic_size"` and the view height). In the Scene view it follows
  the editor zoom, as the game camera's zoom would.
- `parallax_scale()` returns `1` for it; the projection code asks the
  layer for its view rather than for a scale (section 3.2).

### 3.5 `layer::"haze"`

An rgba color, default transparent. Everything the layer draws is mixed towards
it, by its alpha: `rgb = mix(rgb, haze.rgb, haze.a)`. With the color of the sky,
far scenery fades into it as in real air (aerial perspective) and stays opaque.

- **Not a tint, not an opacity.** A tint multiplies, so it can only darken; an
  opacity shows the layers behind through the scenery.
- The coverage of an image is unchanged: nothing appears in its empty parts.
- It is mixed into the albedo, before the light, which dims the haze too: at
  night it does not glow. Emissive, normals and shadows are untouched.
- It travels with every vertex (`packed_vertex::haze`, 4 bytes), so tiles,
  sprites, particles and text have it, layers still share draw calls, and sprite
  shaders get it in `genie_finish()`. A complete `#version` shader has none.
- Set by hand. It does not follow `"camera_distance"`: the right color is the
  picture's, and a near layer may want one (a dark foreground).

## 4. Projection model

A point `p` in the coordinates of a layer with scale `s = 1 / d` appears at

```
screen = (p - camera) * zoom * s + size / 2 + origin
```

i.e. a pinhole camera looking at the reference plane: each layer is scaled
by `s` around the camera centre. Consequences:

- Moving the camera by `delta` moves a layer's content by `delta * zoom * s`
  pixels: half as much at distance 2, twice as much at distance 0.5.
- A layer's content looks `s` times its world size; a far background is
  authored at a larger world size to fill the view.
- All layers coincide at the camera centre, so "Frame Selected" centring an
  object at `p` sets `camera = p` whatever its layer (its zoom fit uses the
  object's on-screen size, `size * s`).
- `zoom` (editor zoom or `camera_component::"orthographic_size"`) is a focal
  length: it scales every layer uniformly and does not change the relative
  parallax between layers.

A screen-space layer instead uses `screen = p * zoom + size / 2 + origin`
(section 3.4).

The camera position is always a reference-plane position. The game camera
reads its owning object's world position as that, regardless of the
`camera_distance` of the camera object's own layer.

## 5. Data Flow

Per `render_viewport_forward()`/`render_viewport_deferred()` call:

1. Build the base `view_2d` (Viewport fields, or `resolve_game_camera()` in
   game view).
2. **Lights** (Deferred): for each light, take its layer's view and convert
   the light into reference-plane coordinates: position
   `camera + (p - camera) * s`, range `range * s` (a screen-space layer's
   light: position `camera + p`, range unchanged). The lighting uniforms
   keep the base camera/zoom, so the lighting shader's UV-to-world
   reconstruction yields reference-plane positions and needs **no shader
   change**. A light lights every layer where it visually overlaps them
   (screen-space 2D lighting, as today).
3. For each visible layer in `for_each_layer_ordered()` order: derive the
   layer view; cull with `lyr.query(layer_view.visible_rect())`; build quad
   vertices with `layer_view.to_screen()` (Forward) or `.to_clip()`
   (Deferred). Vertices are transformed on the CPU already, so per-layer
   views need no per-batch uniform and the Deferred path's cross-layer
   batching keeps working.
4. Particles: `append_particle_quads_*()` is already called per layer; it
   receives that layer's view.
5. Overlays after composite, each using the view of the layer the object
   belongs to: text, wireframe, selection outline, viewport icons, gizmo.
   The **grid** uses the active layer's view (section 6.3). The nav overlay
   uses the base view (distance 1; navigation is not projected).
6. Input: click-to-select and `publish_pointer_events()` convert the mouse
   position into each candidate layer's coordinates with that layer's
   `to_world()` before the existing per-layer quad-tree point query and
   alpha test; candidate ordering is unchanged
   (`spec/09_editor/DESIGN.md`, "Click-to-select and alpha-aware picking").

Editor camera interaction (`spec/09_editor/DESIGN.md`, "Camera pan/zoom"),
anchored to the **active layer**'s scale `s_a` (`1` when the active layer
is screen-space, since it cannot be panned):

- Pan: `camera -= mouse_delta / (zoom * s_a)`, so the active layer's content
  stays under the cursor while dragging.
- Wheel/drag zoom around the cursor keeps the active layer's point under the
  cursor fixed: `camera' = p_a - rel / (zoom' * s_a)`, with `p_a` that
  point in the active layer's coordinates.
- Gizmo: built with the selected object's layer view (= the active layer,
  section 3.3), so mouse deltas convert to that layer's units and handle
  sizes stay constant in pixels (`/ (zoom * s)`).

## 6. Design Decisions

### 6.1 Pinhole scale, not translation-only parallax

Chosen: each layer is scaled by `1/d` around the camera centre (section 4).
Rejected: the common "scroll factor" model (`screen = (p - camera * f) *
zoom`), which offsets layers but keeps their size. The requirement that the
grid of a nearer layer has bigger cells only makes sense if a layer's world
unit really is bigger on screen; with a scroll factor the grid would be the
same size on every layer, and the world positions of a parallax layer would
depend on where the camera was when the author placed them. The pinhole
model also makes every consumer a one-line change (a per-layer zoom), keeps
"Frame Selected" exact, and matches real depth.

### 6.2 Distance relative to a fixed reference plane

Chosen: `camera_distance` is a ratio, `1` = reference plane, no
camera-side parameter. Rejected: a camera "focal distance" / scene
"reference distance" so authors could use absolute units (gameplay at 100,
mountains at 400). It adds a second knob whose change silently rescales
every layer and has to be resolved before each projection; the ratio is
enough to express any setup. It can be added later as a scene field without
changing the layer field's meaning.

### 6.3 The grid is drawn for the active layer only

Chosen: the grid shows `kGridSize` cells in the active layer's units
(`kGridSize * zoom * s` pixels). Drawing every layer's grid at once would be
unreadable. When the on-screen cell is smaller than `kMinGridPixels` (4),
only every `2^k`-th line is drawn until the spacing is at least that; move
snapping still uses `kGridSize`, so snapped positions always lie on a line of
the full grid. The Layers panel highlights the active layer and shows its
parallax, so it is clear which grid is shown (the Scene bar's own label for it
was removed).

### 6.4 The active layer follows the selection

Chosen: selecting an object makes its layer active, and a layer can be made
active directly from the Layers panel. Rejected: an independent active-layer
dropdown, which could disagree with the selected object's layer and make
the grid and the gizmo's snap disagree (section 3.3 invariant). Picking
still considers all visible layers; restricting clicks to the active layer
(Godot's "lock") is not part of this design.

### 6.5 Distance does not change draw order or depth

Chosen: `"order"` still sorts layers (Forward compositing) and
`pose_component::"depth"` (since removed, spec/56_scene_grid) still drove the Deferred depth test, exactly as
today (`spec/07_rendering/DESIGN.md`). Rejected: deriving depth or order
from distance. Depth must stay in roughly `[0, 1]` with no normalization
(the "no world-space near/far depth normalization" known limit), so adding a
distance term would push existing content out of range, and sorting by
distance would override authors' explicit `"order"`. The author keeps
distance, order and depth consistent; a later editor hint can flag a layer
that is farther but drawn in front.

### 6.6 Lighting in reference-plane space

Chosen: lights are projected into the reference plane on the CPU (section 5
step 2), leaving the three hand-maintained lighting shaders and the
`gpu_lighting_uniforms` layout untouched. Rejected: storing a per-pixel
layer scale in the G-buffer so the shader could reconstruct each pixel's
own layer coordinates; it needs a new G-buffer channel and changes to all
three shader ports for no visible difference in 2D lighting.

### 6.7 Screen-space layers keep the camera zoom

Chosen: a screen-space layer ignores the camera position but keeps its zoom
(section 3.4). Rejected: one layer unit = one pixel. A backdrop authored in
pixels would leave borders on a bigger window and would not match the
Game view's `"orthographic_size"`; keeping the zoom makes it scale with the
game's view like everything else. Rejected: approximating it with a very
large `"camera_distance"`, which shrinks the content to a point.

### 6.8 Physics, navigation and audio are not projected

Parallax is a view transform. Rigid bodies, triggers, nav grids and audio
sources keep their layer-local world coordinates; bodies on layers with
different distances would collide where they do not appear to touch. This
is documented, not prevented. Projecting physics would mean one simulation
per distance, which nothing requires.

## 7. Public API Contract

### 7.1 `Layer` fields

| Key | Type | Default | Notes |
|---|---|---|---|
| `"camera_distance"` | `float` | `1.0` | Relative distance from the camera; clamped on read to `>= 0.01` (section 3.1). Persisted. |
| `"screen_space"` | `bool` | `false` | Layer fixed to the camera position; ignores `"camera_distance"` (section 3.4). Persisted. |
| `"haze"` | rgba | `(1, 1, 1, 0)` | The color the layer is mixed towards, by its alpha (section 3.5). Persisted. |

### 7.2 `Layer` methods (bison, `Scriptable`)

| Key | Params | Returns | Behavior |
|---|---|---|---|
| `"parallax_scale"` | none | `float` | `1 / camera_distance()`; `1` for a screen-space layer. |
| `"layer_to_view"` | `point` (`vec2`), `camera_position` (`vec2`) | `vec2` | `camera + (point - camera) * s` (screen-space: `camera + point`): where a layer point appears on the reference plane. |
| `"view_to_layer"` | `point` (`vec2`), `camera_position` (`vec2`) | `vec2` | Inverse of `layer_to_view`; e.g. a script converting a reference-plane mouse position into the layer to spawn an object there. |

Both conversions are pure: they need no viewport and do not depend on zoom.
They are reachable over RMI, from scripts (`spec/23_scripting/DESIGN.md`)
and through the C ABI's generic method call; no new C export.

### 7.3 Editor (`editor_manager`, server-side)

- `set_active_layer(key_t scene, key_t layer)`, `active_layer() ->
  std::optional<key_t>` (resolved per section 3.3).
- `select_layer(key_t scene, key_t layer)`, `selected_layer() ->
  std::optional<key_t>`; publishes the same selection-changed event object
  and asset selection use, so the Inspector rebuilds.
- `set_layer_field_command(scene, layer, field_key, old, new)`: undoable
  layer field write used by the layer Inspector (`"camera_distance"`,
  `"screen_space"`, `"order"`, `"visible"`). `"order"` edits call `scene::refresh_layers_order()`
  in `apply()`/`undo()`.

### 7.4 Unchanged

`Viewport` fields, `camera_component` fields, the C ABI and the MCP tool set
are unchanged. The MCP server does not get layer-field editing in this
project.

## 8. Constraints and Invariants

- With every layer at distance 1, rendering output, picking, snapping and
  lighting are bit-for-bit what they were (the existing render regression
  tests, e.g. `tests/test_demo_lighting.cpp`, must pass unmodified).
- Exactly one projection implementation (`view_2d`); no helper keeps its
  own copy of the world-to-screen formula.
- `camera_distance()` never returns a value that makes `parallax_scale()`
  infinite or NaN.
- Render code reads layer fields under the session rlock it already holds;
  editor writes go through `editor_manager` commands under the dispatch
  wlock (`spec/05_server/DESIGN.md`). The active layer is `editor_manager`
  state behind its existing `bison::synchronized` members, read by the
  render thread like `show_grid()`.
- An active layer key that no longer exists (layer removed, scene
  replaced) is never dereferenced; it falls back per section 3.3.
- Header-only `view_2d` uses only `float` math in `genie_math`, nothing
  platform-specific (Linux, MSYS2, MSVC).

## 9. Integration Boundaries

Depends on:

- `spec/04_scene_graph/DESIGN.md` — `layer` fields, the hot field cache,
  save/load; its `layer` section gets the new field.
- `spec/06_viewport/DESIGN.md` — `"camera_position"`/`"camera_zoom"` are
  reinterpreted as the reference-plane camera; the field contract itself is
  unchanged.
- `spec/07_rendering/DESIGN.md` — culling, geometry, lighting, particle and
  text passes; its sections gain a note on per-layer views.
- `spec/09_editor/DESIGN.md` and `spec/21_editor_ux/DESIGN.md` — grid,
  gizmo, picking, pan/zoom, Hierarchy, Inspector, Create fallback.
- `spec/21_editor_ux/DESIGN.md`'s camera component and Game view.
- `spec/23_scripting/DESIGN.md` — `Layer` is `Scriptable`, so the new field
  and methods are exposed automatically.

No wish or bison change is needed: the Inspector's layer view and the
Hierarchy's layer selection use existing widgets and genie-side event
handling.

Depended on by: nothing yet. Physics, navigation and audio deliberately do
not consume the projection (section 6.8).
