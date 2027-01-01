# 49_fake_perspective -- ground perspective for 2D scenes

Builds on [../25_camera_parallax/DESIGN.md](../25_camera_parallax/DESIGN.md)
(`view_2d`, the one world <-> screen projection),
[../28_unified_deferred_rendering/DESIGN.md](../28_unified_deferred_rendering/DESIGN.md)
(CPU-built clip-space geometry, painter's order),
[../30_tilemaps/DESIGN.md](../30_tilemaps/DESIGN.md) (tilemaps) and
[../33_2d_shadows/DESIGN.md](../33_2d_shadows/DESIGN.md) (the `Flat`/`Upright`
surface). Project-wide decisions:
[../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md).

## 1. Purpose / Scope

A 2D scene is drawn orthographically: a tree at the top of the screen is as
big as one at the bottom. This project adds a **fake perspective** (Don't
Starve, the "Perspective Mode" of Diablo 2's Direct3D renderer): the world
plane is tilted away from the camera, so

- **flat** objects (floor tiles, rugs, puddles) are part of the ground and are
  foreshortened and shrunk with distance: a square grid becomes a trapezoid
  grid converging on a vanishing point;
- **upright** objects (trees, characters, walls) stand on the ground as
  billboards: never foreshortened, but scaled by the ground scale at their
  feet, so far ones are smaller;
- objects keep their **draw order** (painter's order by world y is still
  correct) and **tilemap pieces still connect**, flat and upright alike.

The Diablo 2 article ([sudonull.com](https://sudonull.com/post/106957-3D-mode-in-Diablo-2/))
describes the effect and the sprite format but gives no projection math; it
only shows the pitfalls this design avoids: warped sprites cracking at their
seams (its "wrong orientation value" cracks) and wall sprites needing a
per-orientation warp. An isometric view is a pitch of its own, which this
perspective composes with ([61](../61_isometric_view/DESIGN.md)).

In scope: the projection in `view_2d`, the `CameraComponent` fields, drawing
sprites and tilemaps, the lighting pass's world reconstruction, **shadows**
(3.7), **exact picking and mouse-to-ground ray casting** in the Game view
(3.8), tests, docs. Out of scope (section 7): rotated cameras, a perspective
Scene view.

## 2. Key decision: one homography on the ground plane

The scene is the plane `z = 0` seen by a camera tilted away from it. For a
ground point at world `(x, y)`, with `t = y - camera.y` (down is positive, so
`t < 0` is farther away) and `h = size.y / (2 * zoom)` (half the view height in
world units):

```
w(t)   = 1 - s * t / h                    depth factor, 1 at the camera focus
screen = ( (x - camera.x) * zoom / w ,  t * zoom / w )  + size / 2 + origin
```

`s` is the camera's dimensionless `"perspective"` strength in `[0, 1)`. It is
relative to the view, so it does not change when the orthographic size or a
layer's parallax zoom does. At the screen's bottom edge the scale is `1 + s`,
at its top edge `1 - s` (`s = 0.3`: 1.3 and 0.7); `s` near 1 puts the horizon
at the top edge. `s = 0` is exactly the old orthographic mapping.

This is a true projective map of a plane, not a hack: straight lines stay
straight, rows converge on a vanishing point (the grid in the reference
image), and the vertical scale at a row equals its horizontal scale
times `1 / w` (the foreshortening: rows near the camera are taller). It has a
closed-form inverse (`w = 1 / (1 + s * t' / h)`), used by the lighting pass
and by culling.

**Upright points.** An upright object has a base point `B` on the ground (its
object origin, i.e. its pivot: the feet). A point at world offset `d = P - B`
from the base is drawn at

```
screen(P) = ground(B) + d * zoom / w(B.y)
```

A uniform scale of the object's own world-space shape about its feet by the
ground scale at its feet. Height is "screen up" as in the oblique convention of
spec 33 section 3.1; it is not foreshortened.

**Why the draw order is untouched.** `ground()` is monotonic in `y`, so sorting
by world y (spec 27) still draws far before near.

## 3. Key Abstractions

### 3.1 `view_2d`

`view_2d` gets `float perspective = 0` and these members:

- `to_screen`/`to_clip`/`to_world` apply the ground homography when
  `perspective != 0`: **every existing caller gets the ground mapping**
  (overlays, aux velocity, grid), and `perspective == 0` is bit-identical to
  before.
- `to_screen_upright(base, p)` / `to_clip_upright(base, p)`: section 2's
  upright mapping.
- `scale_at(world_y)`: `1 / w`, the ground scale at a row.
- `visible_rect()` returns the conservative world bounding box of the ground
  visible on screen, padded for upright overhang (near uprights are scaled up
  and tall ones reach into the view from below): the culling and quad-tree
  queries stay correct without per-object projection.
- `for_scale()` keeps `perspective` (a parallax layer is tilted like the rest);
  `fixed_to_camera()` clears it (screen-space layers, the HUD, never tilt).

Points at or beyond the horizon (`w <= epsilon`) clamp to a small `w`: nothing
there is visible while `s < 1`, so this only protects against NaN.

### 3.2 The camera

`CameraComponent` gets `"perspective"` (`float`, default 0, clamped to
`[0, 0.9]`). Only a **Game view** (a `"game_view"` Viewport rendering through
the active camera) is tilted. The editor's Scene view stays orthographic, so
picking, gizmos, grids and snapping keep working while authoring; this is a
deliberate scope cut, not an accident (section 7).

### 3.3 Flat and upright: `"ground_orientation"`

`SpriteComponent`, `TilemapComponent`, `TextComponent` and
`ParticleEmitterComponent` have one enum field,
`"ground_orientation"` (`Upright`/`Flat`; Inspector category "Ground"): does
the object stand on the ground or lie in it? Spec 33 introduced it for shadows
as `"shadow_surface"`; it was renamed because perspective reads the same fact,
and a second property would have to be kept in step with it. C++ reads it with
`flat_on_ground()`. Defaults: sprites, text and particles `Upright`, tilemaps
`Flat`. (spec/56_scene_grid section 3.5 later removed the field from
`TilemapComponent`: a tilemap is always flat and upright tiles are a
`TileSpriteComponent`.) Scenes saved with the old `"shadow_surface"` key must have it renamed (the demo's
`tilemap_shadows` scene was).

| Object | Under perspective |
|---|---|
| `Flat` sprite | Its four corners go through `ground()`; drawn as one quad with per-vertex `w` (3.5). |
| `Upright` sprite | Billboard about `B = world(origin)` (2). |
| `Flat` tilemap | Every tile's image rectangle goes through `ground()`. |
| `Upright` tilemap | Every tile is a billboard whose base is the **bottom edge of its cell** (3.4). |
| `Flat` text | Each glyph quad goes through `ground()` (text painted on the floor). |
| `Upright` text | Glyphs billboard about the text object's origin. |
| `Flat` particles | Each particle quad goes through `ground()`. |
| `Upright` particles | Each particle is a billboard about its own position. |

### 3.4 Tilemaps: why the pieces still connect

This is the hard part, and it reduces to one rule: **all drawing of one cell
row evaluates the same `w`**.

- A flat tile's corners are projected with the ground homography. Neighbours
  share corner coordinates, so they share projected vertices exactly: no cracks.
- An upright tile (a wall piece) is a billboard whose base point is the
  bottom-centre of its cell, `B = (cell.centre.x, cell.bottom.y)`. All tiles
  of a row share `B.y`, hence the same `w`, hence the same scale: the left
  edge of tile `i + 1` lands exactly on the right edge of tile `i` (the map
  `x -> (x - cx) * zoom / w` is linear in a row), so a wall row is seamless.
- A wall's bottom edge `(x, B.y)` projects to `x * zoom / w(B.y)` -- the same
  point the ground homography gives the floor tile's bottom edge in that row. So
  **a wall stands exactly on the bottom line of its cell**, and floor beside or
  below it meets it without a gap or overlap.
- The row above has a different `w`; its wall is drawn behind the row below
  (sorted per tile, spec 30 section 4.4), the way a real wall's far side is.

**Stamps: stacked in z or placed in y.** A tilemap cannot tell a tile above in
y from a tile above in height, but a stamp can: within one stamp, a piece with
another piece of the same stamp directly below it is stacked in z, and stands
where the pieces below stand (`tile_stack_rows()` / `tile_floor_y()` in
`tilemap_draw`); a piece with nothing under it stands on its own cell. A house
sliced into 4 x 4 pieces is therefore one rigid billboard on its bottom row
(one scale, no steps), while a lone wall run in y is still separate boxes.
Un-mirrored maps only; shadow receivers still use each piece's own
cell.

### 3.5 Flat quads: perspective-correct interpolation

The ground map is a projective transform, which a GPU interpolates exactly when
each vertex carries its homogeneous `w`. A flat quad (sprite, tile, glyph,
particle) therefore stays **one quad**: each vertex has its NDC position from
`view_2d::to_clip()` and its depth factor `d = view_2d::depth(y)` as clip `w`
(`geometry_vertex::w`; the vertex shader emits `(x * w, y * w, 0, w)`, so the
position is unchanged and every varying, uv above all, is interpolated
perspective-correctly). This is exact for any size or rotation, with no
subdivision. The first version cut flat quads into strips with affine uv per
triangle; on a large ground sprite that visibly bent the texture along the
triangle diagonals. Quads sharing a corner still share its projected vertex
(same function, same `w`), so tiles never crack. Upright quads are affine
(`w = 1`). The `w` rides in the third component of the existing normal-sign
vertex attribute, so no attribute or pipeline layout is added. The aux pass
(post-processing) copies each vertex's `w` (its previous-frame position goes
through the ground inverse), and ground shadow stamp and erase quads carry it
too (3.7).

Upright quads are rigid billboards: one scale all over, taken at the floor
they stand on, so their verticals stay vertical (`view_2d::to_screen_upright()`).
Converging them looked wrong: trees and houses near the screen's sides stopped
reading as upright.

`view_2d::lean` (camera field `"perspective_lean"`, default 0) applies only to
raised geometry, a tilemap's level floors and walls
(`view_2d::to_screen_raised()`): a point `z` world units above the floor is
nearer the camera, so its depth is `depth(base.y) - 2*lean*s*zoom/size.y * z`
and it is drawn larger about the screen's centre column
(`view_2d::depth_after_rise()`). The walls converge with the floors on top of
them, so they stay connected. Vertical extent stays in world units. The Scene
view's 3D mode uses the scene camera's lean, or 0 without a camera. A column of
wall tiles running away from the camera steps by about `2*g*cell` per tile
because each tile is a rigid billboard.

### 3.6 Lighting

The lighting pass reconstructs a pixel's world position from its screen
position. `uniforms.camera` gets the strength in its spare `w` component and
the shader applies the ground inverse. An upright pixel's ground base is found
in closed form from its stored height. See `lighting.frag.glsl`.

### 3.7 Shadows

Spec 33's shadow geometry is computed in ground-plane world units (a caster
card's height `z` is a world length; the shadow of a texel is a ground point),
so it needs no change; only the final world -> clip step does:

- **Ground shadows** go through `view_2d::to_clip()`, i.e. the ground
  homography: a shadow lies in the ground like a flat sprite. A long shadow
  crosses rows of different depth; its vertices carry the depth factor as clip `w` (as 3.5).
- **Shadows on an upright receiver** (a wall tile, a character) lie on its
  billboard: the card-plane points `(x', z')` map with
  `to_clip_upright(receiver feet, ...)`, exactly as the receiver was drawn.
- **Erase quads** (an upright cell hiding the floor shadow behind it) use the
  same billboard mapping as the cell's own quad, so the erased area matches the
  drawn wall.
- The mask is in screen space and the lighting pass samples it by screen uv,
  so the pass itself is unchanged. The blur radius uses the base zoom: the
  penumbra does not widen toward the camera.

The lighting pass's per-pixel "is the light behind this upright sprite" test
needs the ground base of an upright pixel; section 3.6's closed form gives it.

### 3.8 Picking and ray casting in the Game view

Picking (pointer events, `find_object_at_point()`) tests the *drawn* geometry,
so it is exact:

- A **flat** sprite or tile: the screen point goes through
  `view_2d::to_world()` (the ground inverse), then into the object's local
  space.
- An **upright** sprite: `view_2d::to_world_upright(feet, screen)` inverts the
  billboard about the object's origin, then the local rect and alpha are
  tested. An **upright tile** does the same about its own cell's bottom edge.
- An upright object is drawn away from its ground point, so the culling
  query of a tilted layer covers the ground around the pointer as far as the
  layer's largest box reaches (`layer::widest_extent()`), and twice that
  downwards, where the feet of a tall card are (spec/66 REN-9). Under
  perspective and from the side it is still the layer's whole
  `visible_rect()`. A flat tilemap looks up tiles at the ground point.
  Picking runs only while pointer listeners exist.
- Only the cells the caller accepts are tested. Transparency comes from a
  one-bit mask of each atlas page, in a cache of bounded size.
- A pointer event's `x`/`y` stay the **ground point under the pointer**
  (reference-plane coordinates, as before): what a click on the floor means.

For mouse-driven gameplay, `ui_manager` remembers the last Game view and
pointer (`game_view()`, `game_pointer()`, `screen_to_world()`,
`world_to_screen()`), exposed to scripts as `genie.camera`:
`screen_to_world(x, y)`, `world_to_screen(x, y)`, `pointer_world()` and
`pointer_cast(scene, from_x, from_y, ...)`. The last is a physics ray cast on
the ground from a world point to the ground point under the mouse
(`physics_manager::ray_cast()`); both ends are exact, so the result is the true
first collider between the player and the cursor. A ray from the camera
through the pixel hits the ground at exactly `screen_to_world()` (that is what
the homography's inverse is), which is why a ground-plane cast is the correct
ray cast for this 2D physics world.

### 3.9 Floor pivot and the per-layer flag

A **tilemap's** Floor Pivot shifts the base of every upright tile it draws, so a
stack of boxes is several tilemaps (or layers) sharing the bottom box's floor:
move the upper map up by one box and give it the opposite Floor Pivot. The demo
scene `tilemap_perspective` does this.

An upright object's *floor point* is its pose's `"sort_offset"` (object-local
offset from the origin to where it stands; Inspector label "Floor Pivot").
It is the billboard base, the sort point, the picking pivot, the ortho
backlight base and the shadow base, so a torch flame placed above its stick
shares the stick's floor and keeps its relative position at any depth.

A layer's `"perspective"` flag (default on) zeroes the camera tilt for that
layer's view (`layer_view()`). The lighting pass uses the camera's strength for
the whole frame, so layers with perspective off (HUD) should be screen-space
or unlit/emissive content.

### 3.10 Upright sprites that run away from the viewer: `"ground_depth"`

A billboard has one ground row, so a door in a wall from north to south stood
straight while its wall slanted. `SpriteComponent."ground_depth"` (world units,
default 0; `Upright` only) is the length of such an object on the ground, with the
floor point in its middle, where the occluder's footprint and the sort point are
too.

Art of a top view shows such a body from above at an angle: from the picture's
bottom up its near end, as high as the body, then its top, as long as the depth.
`receding_card` (`src/scene/receding_card.hpp`) reads the picture that way. Its
height is what the picture has above the near foot, less the depth. The sprite is
drawn as two quads, whose corners are projected like a wall's (a ground point and a
height, `to_clip_raised()`), so its edges run along the wall it stands in, `lean`
included. Without perspective both quads together are the billboard: the scene
view, and games without perspective, show no difference.

- **Art:** the picture needs the height of the wall, so its top lies `depth / 2 +
  wall height` above the pivot. A wall's near end usually hides the door's.
- **Shadows:** it casts that of a solid board along its depth, hides floor shadows,
  and receives none, as side walls. Picking inverts the same mapping.
- **Every view direction** shows the picture running away from it: give such an
  object directional art in a view that turns. Side and isometric views ignore the
  depth.

## 4. Public API

- `view_2d::perspective`, `scale_at()`, `to_screen_upright()`,
  `to_clip_upright()`; `to_screen/to_clip/to_world/visible_rect` honour it.
- `camera_component::perspective()`; field `"perspective"`.
- `view_2d::to_world_upright()`; `ui_manager::screen_to_world()` /
  `world_to_screen()` and the scripts' `genie.camera` (3.8).
- Authors set `"perspective"` on the camera and mark objects `Flat` or
  `Upright`, and give upright sprites that run away from the viewer a
  `"ground_depth"` (3.10). Nothing else.

## 5. Testing

Unit tests in `src/math/tests` (round trip, `s = 0` identity, scale at screen
edges, upright base equals ground point, row seam), `src/scene/tests` (camera
field), `src/imgui/tests/test_tilemap_render.cpp` (wall tiles and floor tiles
share their row's bottom line; adjacent tiles share vertices).

## 6. Decisions and alternatives

- **Homography on the view instead of a shader or 3D camera.** One mapping in
  one place (`view_2d`), no vertex-format or backend shader change, and the
  `0` default is the old pipeline.
- **Strength relative to the view, not world units**, so zoom and parallax do
  not retune it.
- **Reusing `ground_orientation`** over a new field (3.3).
- **Per-tile upright billboards** over warping upright tiles like Diablo 2:
  warping makes a wall image shear; billboards keep art undistorted and
  connect by the row rule.
- **A depth for single sprites** (3.10) over a door made of wall blocks in a map of
  its own: it keeps the art, its animation and the free position. Two quads over one
  trapezoid from foot to far top: with `lean` the near end stands outward, and one
  trapezoid would cut the corner.
- **Strips** over a `w` vertex attribute (3.5): no shader changes; the error is
  bounded by the strip count.

## 7. Limitations and future work

- Shadow softness (blur radius) is constant on screen, not scaled by depth.
- Picking under perspective or from the side scans all visible objects of the
  layer (3.8).
- **Scene view** stays orthographic; a "preview perspective" toggle is future
  work, and needs perspective-aware picking, gizmos and grid first.
- Per-tile height is not supported. Cameras turn only in quarter turns:
  view directions and walls along both grid axes are
  `spec/53_view_directions/DESIGN.md`, which extends `view_2d` with a
  heading.
