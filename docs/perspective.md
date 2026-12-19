# Ground perspective

A fake perspective for top-down and isometric scenes (Don't Starve style): the
ground tilts away from the camera, so far objects are smaller, floor tiles
become trapezoids, and things standing on the floor stay upright. Design:
[spec/49_fake_perspective/DESIGN.md](../spec/49_fake_perspective/DESIGN.md).

## Using it

1. Select the scene's **Camera Component** and raise **Perspective** (try
   `0.3`). `0` is the normal orthographic view. The scale is `1 + value` at
   the bottom of the view and `1 - value` at the top, whatever the zoom.
2. Mark what lies in the ground and what stands on it with **Ground
   Orientation** (Inspector, "Ground" category), on sprites, tilemaps, text and particle emitters (all of an emitter's
particles share it):

| Ground Orientation | Meaning | Under perspective |
|---|---|---|
| `Flat` | Part of the ground: rug, puddle, floor tiles (the tilemap default). | Foreshortened and shrunk with distance. |
| `Upright` | Stands on the ground: tree, character, wall tiles (the sprite default). | A billboard standing at its origin (the feet), scaled by the ground scale there. |

Only the **Game view** (and play mode) is tilted. The editor's Scene view stays
orthographic so picking, gizmos and grids keep working. Screen-space layers
(the HUD) are never tilted.

## Floor pivot and layers

Upright things lean, by the camera's **Perspective Lean** (0 to 1, default
0): 1 is a camera looking down, 0 keeps verticals parallel to the screen's y
axis (Don't Starve style). Upright things lean: the higher a point is above its floor, the closer to the
camera it is, so it is drawn larger about the middle of the screen (tops of
walls on the left lean left, on the right lean right).

On a **tilemap** the Floor Pivot shifts the floor of every upright tile. For a
stack of boxes, put the upper boxes in their own tilemap, move it up one box
and give it the opposite Floor Pivot so it shares the bottom box's floor. See
`scenes/tilemap_perspective.scene` (flat floor map, upright wall map, stack).

An upright object stands on its **Floor Pivot** (pose `sort_offset`, relative
to the object's origin). Perspective scaling, sorting, picking and shadows all
use that point, so separate objects sharing a floor position (a torch flame
above its stick) stay together. Give the flame the stick's floor offset.

Each layer has a **Perspective** flag (Parallax category, on by default).
Turn it off for layers that must stay flat on screen. Screen-space layers
(HUD) are never tilted. Flat sprites, tiles and text use perspective-correct
texture interpolation, so large ground textures stay undistorted.

## Shadows

Shadows work as usual ([shadows.md](shadows.md)): ground shadows lie in the
ground and are warped with it; shadows on walls and characters follow their
billboards.

## Mouse input and ray casts

Pointer events (`on_click`, `on_pointer_enter`, ...) hit exactly what is drawn:
the floor tile you see, the upright sprite's visible pixels. Their `x`/`y` is
the ground point under the pointer. Scripts convert and cast with
`genie.camera`:

```python
x, y = genie.camera.screen_to_world(sx, sy)      # ground point under a pixel
sx, sy = genie.camera.world_to_screen(x, y)
p = genie.camera.pointer_world()                 # under the mouse, None outside
hit = genie.camera.pointer_cast(scene, me.x, me.y, ignore=me)  # player -> mouse
if hit and hit.hit: ...                          # as genie.physics.ray_cast
```

The conversions are the exact inverse of the drawn projection, so a mouse
aimed shot hits what the cursor visibly points at on the ground.

## Tilemaps

Keep floor and walls on separate objects (as for shadows): floor on a
tilemap, walls on a tile sprite with Sort Per Tile on
([tilemaps.md](tilemaps.md#tile-sprites)). Each wall tile stands on the **bottom edge of its cell**, so
a wall's feet land exactly on the floor tile's bottom line, a row of walls has
no gaps, and floor beside or below a wall meets it. Isometric and hex maps work
the same way; the whole ground plane is tilted. An upright isometric tile
touches its diagonal neighbours only at corners, so under strong perspective a
sub-pixel mismatch there is possible.

**Stamps stack.** On a tile sprite sorted per tile, a piece of a stamp (a house sliced into
pieces) with another piece of the same stamp directly below it is stacked in
height: the column stands on the stamp's bottom row, so the house is one rigid
standing object. A piece with nothing under it, and any tile that is not part
of a stamp, stands on its own cell, so a wall running away from the camera is
still a row of separate boxes. This applies to orthogonal, un-mirrored maps.

## View directions

The camera's **View Direction** ("Ground" category) turns the whole view a
quarter at a time: `North` (default) puts world -y up on screen, `East` +x,
`South` +y, `West` -x. Flat things turn with the ground; upright things stay
standing. In the editor, the Scene view has its own direction (the **N E S W**
control in the toolbar, or `,` and `.`), and a compass shows it when turned.
Scripts read `genie.camera.direction`, and convert input so that "up" stays up:

```python
x, y = genie.camera.view_to_world(stick.x, stick.y)
self.object.get_component('CameraComponent').view_direction = 'East'
```

Things placed in the world for the screen (texts parented to the camera) turn
with it; put HUDs on a screen-space layer, or convert their offsets with
`view_to_world`.

## Walls on both axes

A **volume tilemap** holds the side faces of grid blocks as well as floor
tiles, so walls running east-west and north-south both stand and join at
corners. See
[tilemaps.md](tilemaps.md#volume-tilemaps-and-walls) and
`scenes/view_directions.scene` (T turns the view).

## Limits

- Shadow softness does not widen toward the camera.
- Picking in a tilted layer tests every visible object of the layer (only
  while pointer listeners exist), so very large layers cost more.
- Cameras turn only in quarter turns (View Direction); free rotation is not
  supported.

## Side view

On a volume scene a camera with **View Pitch** `Side` looks at the grid
horizontally. Perspective then shows block tops below the horizon (the
camera's **Horizon**, in levels), bottoms above it and sides off the screen
centre. See [tilemaps.md](tilemaps.md#side-view-platformers).
