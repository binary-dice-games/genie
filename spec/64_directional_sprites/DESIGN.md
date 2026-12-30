# 64_directional_sprites -- sprites that follow the view direction

Status: implemented. Implementation steps: [PLAN.md](PLAN.md).

Builds on [../53_view_directions/DESIGN.md](../53_view_directions/DESIGN.md)
(view headings), [../61_isometric_view/DESIGN.md](../61_isometric_view/DESIGN.md)
(diagonal headings), [../42_sprite_surface/DESIGN.md](../42_sprite_surface/DESIGN.md)
(sprite images and frames),
[../45_animated_tilemap/DESIGN.md](../45_animated_tilemap/DESIGN.md) and
[../56_scene_grid/DESIGN.md](../56_scene_grid/DESIGN.md) (tile sprite pages),
[../62_glb_import/DESIGN.md](../62_glb_import/DESIGN.md) (direction names),
[../65_import_pipeline/DESIGN.md](../65_import_pipeline/DESIGN.md) (re-imports).

## 1. Purpose and scope

An upright sprite shows the same image from every view direction, so a tree
seen from behind still shows its front, and games must pick art per view in
scripts. This project makes direction part of the engine's model:

- an object has a **facing**, a world direction, next to its position;
- art drawn for several directions is one **direction set** with one name;
- content names the set, and the renderer picks the member from facing and
  view, for every view of every frame.

Turning a view, in the game or the editor, then needs no work from content.

In scope: `SpriteComponent` images, `AnimatedSpriteComponent` animations and
`TileSpriteComponent` pages.

Not in scope: tiles painted on the scene grid (their faces already differ per
view), directional particles, generating missing art, facings between the
sixteen directions.

## 2. Model

### 2.1 Facing: where the object looks

`PoseComponent` has a `"facing"`, one of the sixteen compass points `South`
(default), `SouthSouthEast`, `SouthEast`, `EastSouthEast`, `East`, ...,
`SouthSouthWest`, numbered 0-15. South is world +y, east +x.

It is relative to the parent, and the numbers add up along the parent chain
(`object::world_facing()`), so a rider or a held lamp turns with its owner.
It is independent of `"rotation"`, which rolls an upright card.

`face(x, y)` picks the nearest of eight directions, or of sixteen if the object
or a child shows a set, or tile sprite page, that has art for one of those
between (`directions_shown()`). Art of four or eight directions is as far from
an in-between facing on both sides, so it would show one of them over a wider
angle than the other; snapping to eight keeps the sectors even (D7).

### 2.2 Direction set: what the art shows

Art is named by where it faces **on the screen** (the GLB importer's names):
`down`, `down-right`, `right`, `up-right`, `up`, `up-left`, `left`,
`down-left`, the even slots 0-14, and between them `down-by-right`,
`right-by-down`, `right-by-up`, `up-by-right`, `up-by-left`, `left-by-up`,
`left-by-down`, `down-by-left`, the odd ones 1-15: the straight direction first,
then the way it leans. (`up-up-left` would read as the clip `go-up` facing
`up-left`.) A set may have members for 4, 8, 16 or any other choice of them. The
direction follows a `-` at the end of the image,
animation or page name (frame numbers aside): `tree-down`,
`knight_walk-right_03`.

Two or more names that differ only in it form a set, named by what they share:
image `tree`, animation `walk` of `knight`.

- **Naming the set** (`"image": "props.atlas#tree"`, `"animation": "walk"`)
  makes the sprite directional.
- **Naming a member** (`tree-down`, `walk-right`) shows that image in every
  view, as today. No opt-out flag is needed, and existing content and scripts
  that choose art by view do not change.
- A real image, animation or page with the set's name wins over the set (the
  bake warns).

The longest direction name counts, so `go-up-left` is `go` facing `up-left`. A
clip that is itself called `go-up` needs a declaration in the atlas `.meta`,
which also turns mirroring on:

```json
"directions": [{"image": "cube_go-up"}, {"image": "hero_walk", "mirror": true}]
```

`"image"` is the set's name (`<base>` or `<base>_<animation>`); its members are
the names made of it, `-` and a direction, and they join no other set. One
member is enough for a declared set. Being
keyed by `"image"`, entries added by hand survive a re-import (65 section 7).

### 2.3 From facing and view to slot

```
turn = 4 * quarter_heading(heading) - (isometric ? 2 : 0)
slot = (world_facing + turn) & 15
```

| Facing | North | East | South | West | Isometric North |
|---|---|---|---|---|---|
| `South` | down | right | up | left | down-left |
| `East` | right | up | left | down | down-right |
| `SouthWest` | down-left | down-right | up-right | up-left | left |
| `SouthSouthEast` | down-by-right | right-by-up | up-by-left | left-by-down | down-by-left |

`Top` and `Side` views use the same turn. The isometric view looks an eighth to
the left (61 section 2). Flat sprites, which turn with the ground, and
screen-space layers use turn 0.

A mirrored sprite (a world transform of negative determinant) uses `(world_facing - turn) & 15`,
since its image faces the other way.

**Every slot of a set is filled at bake**, so drawing never meets a missing
direction:

1. With `"mirror"`, a missing direction takes its left-right opposite, drawn
   mirrored, and from then on counts as a member.
2. Any other takes the nearest member. Of two equally near, a straight
   direction (slot 0, 4, 8, 12) takes the one before it, any other the one
   after it.

That order undoes the isometric eighth: art of the four straight directions
gives four distinct images in an isometric view (`South` seen looking `North`
is `down`), and isometric art of the four diagonals does so in a top view.

### 2.4 Names in files

Everything after the toolchain uses the names above. What the source files are
called is up to the atlas's `.meta` (`src/toolchains/atlas_naming`):

```json
"name_pattern": ["{name}_{animation}_{direction}_{frame}[_{channel}]", "{name}[_{direction}]"],
"direction_names": ["S", "SE", "E", "NE", "N", "NW", "W", "SW"]
```

- `"name_pattern"` is one pattern or several, of which the first that fits a
  whole file name counts. `[...]` may be missing. Without `{name}` the base name
  is the atlas's output name, without `{animation}` a numbered file belongs to
  the animation `default`, and without `{channel}` a file is a colour image.
- `"direction_names"` are the 4, 8 or 16 names of the directions in files, from
  `down` on over `right`, `up` and `left`; `""` is one without a name. It works
  without a pattern too.
- `{direction}` says that a name is a direction, so such files always form a
  set, as if declared, also a single one or of a clip called `go-up`.
- Without the fields, `<name>_<channel>[_<animation>_<frame>]` applies as
  before.

`pivots`, `directions` and the other lists of the `.meta` use the engine's names
(`knight_walk-right_01`), so changing how files are called changes nothing else.
The tileset toolchain reads the same fields from its atlas's `.meta`.

## 3. One place that chooses

`shown_image()` (`src/scene/shown_image`) is the only code that turns a sprite
into an image. It takes the object, its sprite and either a view or the
simulation, and returns the atlas entry, whether it is mirrored, and the quad's
size and pivot.

| Asks | Turn | Users |
|---|---|---|
| A view | that view's | drawing, picking and its alpha test, shadow cards and receivers, isometric sort width, selection outlines, thumbnails, previews |
| The simulation | 0 | colliders, occluders, sprite points, vision, UI layout |

The result is never stored on a component: several views with different headings
draw one object in one frame. `"image"`, `"animation"` and `"page"` keep the
set's name, so saves, scripts and replication never see a view.

What `sync_image_pivots()` pushes into components, and therefore
`sprite_component::width()`, `height()` and `pivot()`, is the simulation's
image. View code takes size and pivot from `shown_image()`.

A mirrored slot flips u, the normal map's x (as a mirrored tile, 45
section 3.3) and the pivot's x.

## 4. The simulation does not depend on a view

Colliders, occluders, points and tile collision come from the image of the
object's facing at turn 0. Turning a camera changes no body, path or occluder.
Turning the **object** does.

The shapes still match the picture in every view. A shape drawn on each member
around the same body (a car 3 by 2 from one side, 2 by 3 from the other)
describes one footprint in the world, and turn 0 places it exactly as today.
Art whose footprints disagree is matched in the north view only; the
collider outline in the editor shows it.

- **Physics.** A `Sprite` body's shape is replaced on the same body, keeping its motion, when
  its facing changes to a member with another collider. As today, animation
  frames do not change it.
- **Occluders** are gathered per frame and need nothing new.
- **Sprite points** fire when the animation or frame *number* changes, not when
  only the facing does. The event's `"animation"` is the set's name.
- **Networking.** `"facing"` is `Replicated`, not interpolated. Host, client
  and prediction agree whatever each looks at.

## 5. Efficiency

Today a drawn sprite builds its image name as a string several times and
`atlas_asset::find_image()` copies the entry with its strings and vectors.
`animation_frame_names()` walks the whole atlas and builds a list of names per
animated object and tick, and each animated particle holds its frame as a
string. A direction lookup on top would add to that, so the lookup changes first,
for everything that shows an atlas image.

**Rule:** a name is resolved once, to a number. After that, finding the image of
the current animation, frame and direction is arithmetic.

### 5.1 Tables

The toolchain computes all of them, and the `.atlas` stores them as arrays of
numbers. Loading copies them: `atlas_asset` parses no names, sorts nothing and
groups no frames or directions.

| Table | Entry |
|---|---|
| Images | rectangle, page, pivot, size, points, shapes; the frames of an animation lie next to each other, in order |
| Sequences | `first` image and `count` of an animation; a still image is a sequence of one |
| Sets | first image and mirror bit of each of the sixteen slots, `count`, whether it is of animations, `directions` (16 if a member lies between two eighths, else 8), `same_box` (all slots share pixel size and drawn pivot, in every frame) and `same_collider` (`same_box`, and one drawn collider); sorted by name |
| Names | images sorted by name; sequences are sorted by name themselves. A lookup is a binary search and loading builds no map |

So the current image of anything is

```
first = directional ? sets[set].first[slot] : sequence.first
image = images[first + frame]
```

`frame` is a position in the sequence, not the number in the file name. All
members of a set have the same frame numbers (section 9), so one `frame` fits
every slot. Frame count and duration come from `count`.

`image(index)` returns a reference. `find_image()` and the lists of names stay
for the editor, tools and scripts.

### 5.2 Handles

A handle is `{atlas generation, sequence or set}`, kept by whoever shows
images; `generation()` changes on every load of the atlas. The frame is a
separate number, so playback never touches the handle.

| User | Resolves again when |
|---|---|
| Sprite, animated sprite | its image or animation name, the language's image or the atlas changes |
| Particle emitter | the same; each particle holds only its frame |
| Tileset tile | the tileset or the atlas loads; tiles hold a sequence |

Numbers never leave the running program: scenes, prefabs, tilesets and saves
store names, because a rebake that adds an image renumbers the atlas.

Fields can be written directly, without a setter, so a sprite's names are
compared with the resolved ones (`atlas_ref::update()`) wherever its image is
asked for with an asset manager at hand. That is one comparison in place,
without building, hashing or searching. Code without a manager (culling, the
sort order) uses what was resolved last.

### 5.3 Cost

- **Per view and frame.** `turn`, once.
- **Per animated object and tick.** Advancing a number.
- **Per sprite drawn.** The array reads above. Directional ones add the facing
  (a walk up the parents, as for the transform), an add and a mask.
- **Culling.** With `same_box` the bounds are the sprite's own; otherwise the
  union over the sixteen slots, computed when the frame changes. Turning a view
  or an object never updates the quad-tree.

Users that know no directions (particles, UI images, tileset tiles) show slot 0
of a set: `find_image()` with a set's name returns that slot's first image.

## 6. Tile sprites

A `TileSpriteComponent`'s directions are **pages** (`walk-down`,
`walk-right`, ...), so each may have its own layout. `"page": "walk"` names the
set, by the rules of section 2 without declarations or mirroring.

The component keeps a sixteen-slot page table, rebuilt when its list of pages
or `"page"` changes. A page is asked for by view heading
(`tilemap_component::shown_page()`), and wherever none is named the one at
turn 0 is meant (`active_page()`): simulation, painting and scripts. Each view
draws its own page; the culling index holds the chunks of
every page of the set. Collision and occluders use the page at turn 0. All
pages run on one clock, whose length is the longest page's, so a turn never
restarts or ends an animation.

Tiles and stamps are drawn as painted: a page made for one direction should
use tiles of that direction.

## 7. API and tools

| Surface | Addition |
|---|---|
| `PoseComponent` | `"facing"`; `face(x, y)`: the direction nearest to a world vector, unchanged for a zero one |
| Atlas `.meta` | `"directions"`, `"name_pattern"`, `"direction_names"` |
| `animation_names()`, Inspector dropdowns | sets first, then their members |
| Assets window | a set is one folder tile with its images inside; dragging it assigns the set (of still images: an animation is chosen by name) |
| Scene view | an arrow on the ground shows a selected directional object's facing |
| GLB importer | writes `"directions"`; prefabs use the set and a `South` facing |

```python
v = genie.camera.view_to_world(stick.x, stick.y)
body.set_linear_velocity(x=v.x, y=v.y)
self.object.pose.face(v.x, v.y)
self.object.anim.animation = 'walk' if moving else 'idle'
```

Turning while walking no longer changes `"animation"`, so the cycle does not
restart and no start event fires.

## 8. Design decisions

- **D1. Facing is data on the object, not a suffix in a name.** The art's name
  says what a picture shows, the pose says where the object looks. Rejected:
  deriving facing from the authored name. It has two meanings (`down` is south
  in a top view and south-east in an isometric one), scripts must build names
  to turn an object, children cannot follow, and each turn restarts the
  animation.
- **D2. A sprite is directional because it names a set.** Rejected: switching
  any image with enough direction-named siblings. The demo's
  `arrow-down`/`-left`/`-right` UI icons would turn with the camera, two-sided
  art could not be used, and scripts that already choose by view would turn
  twice.
- **D3. Sets are built at bake.** They depend only on the `.meta` and the
  images, and a filled table leaves no cases for the draw path.
- **D4. The simulation ignores the view.** Rejected: taking shapes from the
  image the game camera shows. For consistent art it gives the same footprint;
  for other art, turning a camera would push bodies apart and rebuild
  navigation, and clients would need the host's camera to predict.
- **D5. Resolved on use, not written to the component.** Writing it would break
  several views and leak the view into saves.
- **D6. Integer handles are part of this project.** The feature adds a lookup
  per sprite and view, and the present one is by copied string. Sequences and
  sets share one path, so stills, animations and directions are not three
  kinds of lookup.
- **D7. Always sixteen slots; `face()` looks at the art.** One slot count leaves
  one path for every set, and filling costs nothing when drawing. Rejected: a
  number of directions set by hand on the pose (one more thing to keep in step
  with the art), and always facing in sixteenths, which skews art of eight
  directions. A mover facing before its atlas is loaded snaps to eight until
  its next `face()`; a facing that is set directly is never changed.
- **D8. Patterns end at the toolchain.** They map file names to the one naming
  the engine has. Rejected: keeping the files' own direction names in the
  atlas, since tile sprite pages, `.meta` entries, the editor and scripts would
  all need the pattern.

## 9. Limits

- Sprite points treat height in the image as world -y, as today, so an effect
  spawned at one is on the drawn pixel only in a north view.
- GLB art baked with `--bake lit` keeps its sun fixed on the screen, so the
  light seems to turn with the camera. `ao` and `albedo` do not.
- A sprite mirrored by a negative scale that has only the four straight
  directions shows a neighbouring image in an isometric view. Use `"mirror"`.
- A set whose animations have different frame numbers is not made; the bake
  warns.
- A pattern cannot tell where a name ends and an animation begins if both hold
  its separator: each part takes the least, so `dark_knight_walk_S_01` is
  `dark` playing `knight_walk`. Use a separator the names do not have, or a
  pattern without `{name}`.

## 10. Integration boundaries

`src/math` (facing and slots), `src/baked/baked_atlas`,
`src/toolchains/texture_atlas_toolchain`, `src/toolchains/atlas_naming`,
`src/toolchains/tileset_toolchain`, `src/assets/atlas_asset`,
`src/scene` (pose, sprite, animated sprite, tile sprite, layer, sort order),
`src/animation`, `src/particle`, `src/assets/tileset_asset`, `src/physics`,
`src/imgui`, `src/editor`,
`tools/import/glb_import.py`, the demo's movers. No bison or wish change.

## 11. Testing

- Slots: every facing in every heading and pitch, against
  `view_2d::turn_vector()` of the facing's world vector; mirrored sprites;
  filling from 2, 4 straight, 4 diagonal, 8 and 16 members, with and without mirror.
- File names: patterns, direction names, malformed fields; an atlas and a tileset
  baked with them.
- Toolchain and atlas: set inference, declarations, `go-up` clips, name
  collisions, unequal frames, `same_box`, `same_collider`, round trip, reload.
- Renderer (mock): image per heading; two views with different headings in one
  frame; unequal boxes drawn, culled and picked; members, `Flat` and
  screen-space sprites unchanged by a turn.
- Simulation: bodies, occluders, points and navigation are identical in every
  view heading; a facing change replaces the shape and keeps the motion.
- Tile sprites: page per heading, clock, collision.
- Screenshots of one scene in four headings and both pitches on both backends.
- Measurement: 10,000 sprites, before and after the handles, and directional
  against plain.
