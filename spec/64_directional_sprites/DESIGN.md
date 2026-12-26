# 64_directional_sprites -- sprites that follow the view direction

Status: planned. Implementation steps: [PLAN.md](PLAN.md).

Builds on [../53_view_directions/DESIGN.md](../53_view_directions/DESIGN.md)
(view headings), [../61_isometric_view/DESIGN.md](../61_isometric_view/DESIGN.md)
(diagonal headings), [../42_sprite_surface/DESIGN.md](../42_sprite_surface/DESIGN.md)
(sprite images and frames),
[../45_animated_tilemap/DESIGN.md](../45_animated_tilemap/DESIGN.md) and
[../56_scene_grid/DESIGN.md](../56_scene_grid/DESIGN.md) (tile sprite pages),
[../62_glb_import/DESIGN.md](../62_glb_import/DESIGN.md) (direction names).

## 1. Purpose and scope

An upright sprite shows the same image from every view direction, so a tree
seen from the south still shows its front. When art exists for several
directions, the renderer picks the one that matches the view.

In scope: `SpriteComponent` images, `AnimatedSpriteComponent` animations and
`TileSpriteComponent` pages.

Not in scope: tiles painted on the scene grid (their faces already differ per
view), `Flat` sprites (they turn with the ground), screen-space layers, object
rotation changing the image, generating missing art, automatic mirroring.

## 2. Naming: the suffix is the facing

A name ending in a direction says where the art faces **as seen in the north
view**: `down`, `down-right`, `right`, `up-right`, `up`, `up-left`, `left`,
`down-left` (the GLB importer's names). The suffix follows a `-` and ends the
image name, animation name or page name (frame numbers aside):
`tree-down`, `knight_walk-right_03`.

So content is placed and scripted as if the view looked north, and no new
data is needed. `down` is a sprite facing south in the world, `right` east.

Names that differ only in the suffix form a **direction set**. A set needs at
least three members, so that two-state art such as `lever-up`/`lever-down` or
`door-left`/`door-right` is never mistaken for directions. A missing
direction shows the authored image.

## 3. Choosing the image

Directions are numbered 0-7 in the order listed above. A view turns by
`turn = 2 * quarter_heading(heading)`, the same for top, side and isometric
pitches (an isometric view's art is authored with the diagonal names):

```
shown = (authored + turn) & 7
```

| Authored | North | East | South | West |
|---|---|---|---|---|
| `down` (0) | down | right | up | left |
| `right` (2) | right | up | left | down |
| `down-left` (7) | down-left | down-right | up-right | up-left |

A sprite mirrored by a negative x scale uses `(authored - turn) & 7`.

## 4. Efficiency

No string is built, compared or parsed while drawing.

- **Once per atlas bake:** the texture atlas toolchain parses names and links
  every image (every frame, matched by frame number) to its set. The baked
  `.atlas` stores, per image, `direction_set` (index, -1 for none) and
  `direction` (0-7), and a list of sets, each with eight image indices and a
  `same_box` flag (all members share pixel size and pivot).
  `kAtlasFormatVersion` goes to 3, so existing atlases are baked again.
- **Once per atlas load:** `atlas_asset` copies these fields and resolves the
  indices. It parses no names.
- **Once per view per frame:** `turn`. When it is 0 (every north view and
  screen-space layer) nothing else happens.
- **Per sprite drawn:** the entry the renderer already looks up gives
  `direction_set`. Without a set, one integer test. With one, an add, a mask
  and an array index. With `same_box`, size, pivot and culling bounds are
  unchanged and only the UV rect and atlas page differ.

A set counts for an animation only when each of its directions has all of the
authored animation's frames, decided at bake, so playback never switches
direction mid-cycle.

The drawn choice is never stored on a component: several views with different
headings draw the same object in one frame. Gameplay reads the same links
(section 5.1).

## 5. What follows the shown image

Everything taken from an image comes from the image the player sees: drawing,
picking (with the alpha test), shadow cards, image colliders, image
occluders, sprite points and their events, and tile collision.

`"image"`, `"animation"`, `"page"` and playback time keep their authored
values, so saves, scripts and replication do not depend on the view. Shapes
typed on a component (a `Box` or `Circle` rigidbody or occluder) are already
in world units and do not change.

- **Different sizes or pivots** (`same_box` false): the quad takes the shown
  image's size and pivot under the same `"size_mode"`/`"pivot_source"` rules,
  and the object's culling bounds are the union over the set.
- A grid mesh cuts the shown image proportionally. `Sliced`, `Tiled` and
  filled meshes (game UI) are never switched.

### 5.1 Gameplay direction

Several views can show different images at once, but the simulation needs
one. The **gameplay direction** is the game camera's `"view_direction"`
(`north` without a camera). Gameplay uses the image that direction shows.

An image shape is authored as it looks on screen, so it is turned back into
the world about the pivot, after the object's own transform:

```
world = pivot + unturn(gameplay_turn, shape_offset)
```

`unturn` is the inverse quarter turn of the view, in every pitch. At turn 0
this is today's placement. Art drawn consistently (a car that is 3 by 2 from
one side and 2 by 3 from the other) keeps the same world footprint in every
direction.

- A change of direction applies to bodies, occluders, navigation and points
  on the next update. The bake records per set whether the turned shapes
  agree (`same_collider`, `same_occluder`), and nothing is rebuilt when they
  do.
- Where they disagree, turning the camera really changes the footprint, and
  physics pushes apart any bodies left overlapping.
- **Networking:** the simulation has one direction, the host's, which clients
  also use for prediction. A client looking another way sees a mismatch only
  where the art's footprints disagree.
- **Editor:** play mode follows the game camera. In edit mode each Scene view
  outlines the shapes for its own direction, matching the art it draws.

### 5.2 Tile sprites

A `TileSpriteComponent` switches **pages** (`walk-down`, `walk-right`, ...),
so directions may have different tile layouts. The component keeps an
eight-entry page table, rebuilt when its `revision()` changes. The shown page
is drawn on the authored page's clock and culled by the union of the set's
chunks. Its collision tiles are those of the page the gameplay direction
shows, turned back about the floor point.

## 6. API

`SpriteComponent` and `TileSpriteComponent` gain `"directional"` (`bool`,
default `true`). Set it to `false` when a script already chooses art by view
(with `genie.camera.world_to_view`), which would otherwise turn it twice.

## 7. Design decisions

- **D1. Facing from the name, not a `facing` field.** No data to keep in step
  with the art, and animation changes by scripts keep working. Cost: art must
  follow the naming.
- **D2. Links baked into the atlas.** They depend only on image names, sizes
  and pivots, all fixed at bake time, and any change to those rebakes the
  atlas. Rejected: building them on every load, which repeats the same work to
  save a format version.
- **D3. Resolved on use, not written to the component.** Writing the image
  would break with multiple views and leak the view into saves.
- **D4. Gameplay follows the game camera.** What the player sees is what they
  collide with. Rejected: keeping the authored image's shapes, which makes
  collision disagree with the picture.

## 8. Behaviour change

North views are unchanged. In other views, content that already uses these
suffixes on three or more siblings now switches art.

## 9. Testing

- Toolchain and baked atlas: set round trip, set building for stills and frames; two-member and incomplete
  animation sets rejected; `same_box`.
- Selection: all headings, isometric, mirrored, missing direction, opt-out.
- Renderer (mock): UV per heading; two views with different headings in one
  frame; size and pivot of unequal art; picking; `Flat` and screen-space
  sprites unchanged.
- Tile sprite: page per heading, authored clock, shown page's collision.
- Gameplay: colliders, occluders, points and navigation match the drawn image
  in all headings; consistent art keeps its footprint and rebuilds nothing;
  Scene view headings do not affect the simulation; host and client agree.
- Screenshots of one directional object in four headings on both backends.
- Measurement: frame time with 10,000 directional sprites, north against
  turned.
