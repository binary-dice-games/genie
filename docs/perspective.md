# Ground perspective

A fake perspective for top-down scenes, [isometric](#isometric-view) ones included (Don't Starve style): the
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

**Ground Depth** is for upright sprites that run away from the viewer, such as a door in
a wall from north to south. Set it to the object's length on the ground (32 for a door
two cells of 16 long), and the picture slants like the wall. The Floor Pivot is the
middle of that length. Draw the picture as seen without perspective: its near end at the
bottom, then its top. It looks as if set in the wall when it is as high as the wall: the
picture then begins half the depth plus the wall's height above the pivot.

Only the **Game view** (and play mode) is tilted. The editor's Scene view stays
orthographic so picking, gizmos and grids keep working. Screen-space layers
(the HUD) are never tilted.

## Floor pivot and layers

Upright objects and tiles are billboards facing the screen: they never lean,
so their verticals stay vertical.

The camera's **Perspective Lean** (0 to 1, default 0) applies only to raised
tilemap geometry (level floors and walls): 1 is a camera looking down, where
the higher a point is, the larger it is drawn about the middle of the screen
(walls on the left lean left, on the right lean right); 0 keeps verticals
parallel to the screen's y axis.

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
no gaps, and floor beside or below a wall meets it.

**Stamps stack.** On a tile sprite sorted per tile, a piece of a stamp (a house sliced into
pieces) with another piece of the same stamp directly below it is stacked in
height: the column stands on the stamp's bottom row, so the house is one rigid
standing object. A piece with nothing under it, and any tile that is not part
of a stamp, stands on its own cell, so a wall running away from the camera is
still a row of separate boxes. This applies to un-mirrored maps.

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

## Directional sprites

Upright art drawn from several sides is chosen by the engine: it shows the side
each view sees, in every heading and pitch, also when two views show one scene.

1. **Name the images by where they face on the screen**: `tree-down`,
   `tree-right`, `tree-up`, `tree-left`, and for eight directions also
   `down-right`, `up-right`, `up-left`, `down-left`. Sixteen add the ones
   between: `down-by-right` (between `down` and `down-right`), `right-by-down`,
   `right-by-up`, `up-by-right`, `up-by-left`, `left-by-up`, `left-by-down`,
   `down-by-left`. Animations likewise: `knight_color_walk-right_03.png`. All
   directions of an animation need the same frame numbers. Files named another
   way need a [name pattern](animation.md#names-of-the-source-files).
2. **Use the name they share**: `"image": "props.atlas#tree"`,
   `"animation": "walk"`. In the Assets panel such a set is one entry; drag it
   onto the sprite. Naming one image (`tree-down`) shows that one in every view.
3. **Turn the object, not the image**: `pose.facing` (`South` by default,
   sixteen compass points down to `SouthSouthEast`) is where it looks in the
   world. `pose.face(x, y)` takes the direction of movement, in as many steps as
   the art has: sixteen, or else eight. Children turn with their parent. A selected
   directional object shows its facing as an arrow in the Scene view.

```python
x, y = genie.camera.view_to_world(stick.x, stick.y)
self.object.pose.face(x, y)             # keeps the facing for (0, 0)
self.object.anim.animation = 'walk'     # no need to know the view
```

Directions that were not drawn show the nearest one that was; four are enough
for every view. Art drawn for one side only can be mirrored, which the atlas's
`.meta` asks for (also needed for a clip whose own name ends in a direction):

```json
"directions": [{"image": "knight_walk", "mirror": true}]
```

`"Flat"` sprites and screen-space layers do not turn. Colliders, occluders and
sprite points follow the object's facing, never the camera. A
[tile sprite](tilemaps.md#tile-sprites) does the same with pages. Design:
[spec/64_directional_sprites/DESIGN.md](../spec/64_directional_sprites/DESIGN.md).

## Walls on both axes

A tilemap holds the side faces of grid blocks as well as floor
tiles, so walls running east-west and north-south both stand and join at
corners. See
[tilemaps.md](tilemaps.md#walls-ramps-and-levels) and
`scenes/view_directions.scene` (T turns the view).

## Isometric view

A camera with **View Pitch** `Isometric` ("Ground" category) looks at the
scene along the diagonal of its cells, with the ground foreshortened to half its
depth: every square cell is drawn as a diamond twice as wide as high. It is a
way of looking, not a kind of map: the same tilemap, tileset and art work in
every pitch, and terrain painting, walls, ramps, levels, collision, navigation,
lights and shadows do not change. See `scenes/tilemap_isometric.scene` (T
turns the view).

- With View Direction `North`, world +x runs down and to the right and +y down
  and to the left; the other directions turn the map a quarter at a time.
- The two walls of a block that face the viewer show (its south and east faces
  looking `North`), and floors of upper levels.
- Heights are not foreshortened, and upright sprites stay upright at their full
  size, so characters need no other art than for a top-down view (diagonal
  walking directions look better). [Directional sprites](#directional-sprites)
  show `down-left` for an object facing `South`, or `down` without diagonal art.
- Tile images are the square ones: the view turns and squashes them. Art
  already drawn as diamonds can be used too
  ([ground drawn as diamonds](tilemaps.md#ground-drawn-as-diamonds)).
- Everything painted as *floor* lies in the ground: a house stamp drawn
  standing up for a top-down view becomes a slanted picture of a house. Make
  houses, trees and the like [buildings](tilemaps.md#buildings): boxes of cells
  drawn with one upright picture.
- Perspective works on top of it.
- In the editor, the Scene view's view mode menu (labelled **Top** at first)
  picks the pitch. All tile tools work there; the `Wall` surface paints the front face
  on the half of the cell the pointer is over.

A script sees `genie.camera.pitch == 'Isometric'`. `view_to_world` turns a
stick direction as in any other view, in ground units: the same speed on the
ground looks half as fast up and down the screen as across it. To convert a
*screen offset* (a text parented to the camera), double its y first.

### Isometric art on whole pixels

Pre-rendered isometric art is drawn pixel for pixel when two settings agree with it:

- The scene's **Isometric Cell Width** (Inspector, scene): the width of one cell's
  diamond in pixels, a multiple of 4, the same as the tileset's `isometric_width`. It
  replaces the scene's Cell Size: 128 gives cells of 90.51 units, whose diamonds are
  exactly 128 x 64 pixels. Scripts convert with `world_to_cell()` and
  `cell_to_world()`.
- The camera's **Pixel Snap**: a whole zoom, and the camera on whole pixels.

One world unit stays one pixel, so sprites and text are as sharp. Top and side views of
such a scene are not on whole pixels.

## Steady pixel art

Point-sampled pixel art flickers on tilted ground. Set the project's
`render.texture_filter`, or the layer's **Texture Filter**, to `PixelArt`, and
give the ground's atlas `"mipmaps": 3`; see
[Texture filtering](texture_filtering.md). The demo project does both.

## Limits

- Shadow softness does not widen toward the camera.
- Picking in a tilted layer tests every visible object of the layer (only
  while pointer listeners exist), so very large layers cost more.
- Cameras turn only in quarter turns (View Direction); free rotation is not
  supported.
- Sprites much wider than a cell that stand in the corner of two walls of an
  isometric view may be drawn in front of or behind the wrong one: no order is
  right for a flat card that crosses both.

## Side view

A camera with **View Pitch** `Side` looks at the scene grid
horizontally. Perspective then shows block tops below the horizon (the
camera's **Horizon**, in levels), bottoms above it and sides off the screen
centre. See [tilemaps.md](tilemaps.md#side-view-platformers).
