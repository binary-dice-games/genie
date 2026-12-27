# 67_cull_volumes — boxes that show or hide part of the scene

Status: implemented (see [PLAN.md](PLAN.md)). Builds on
[../07_rendering/DESIGN.md](../07_rendering/DESIGN.md) (geometry walk, culling),
[../56_scene_grid/DESIGN.md](../56_scene_grid/DESIGN.md) (`(x, y, z)` positions,
the scene grid), [../52_visibility/DESIGN.md](../52_visibility/DESIGN.md)
(fading objects out), [../21_editor_ux/DESIGN.md](../21_editor_ux/DESIGN.md)
section 4.2 (the slice cut, which already hides and fades tiles face by face)
and [../33_2d_shadows/DESIGN.md](../33_2d_shadows/DESIGN.md). Project-wide
decisions: [../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md).

## 1. Purpose and scope

A `CullVolumeComponent` is a box in the world that game logic switches on and
off to hide or show what lies in it. Entering a building enables a volume
around its roof, the roof fades out and the rooms show; leaving disables it.

- **Exclude** volumes hide what is inside them.
- **Include** volumes hide what is outside them.
- Any number can be enabled; their effects combine (section 3.3).
- Switching a volume fades its effect in or out.

It changes **drawing and pointer picking in game views only**. Physics,
navigation, audio, scripts, animation, particle simulation, lights, light
occlusion and sight go on as if no volume existed.

Not in scope: detecting that the player entered (a `TriggerComponent` or any
script does), shapes other than a box (use several), hiding by camera level
(54 section 3.3), unloading or freezing what is hidden, and hiding a tile
partly.

New files: `src/scene/cull_volume_component.*` (both components),
`src/scene/cull_volumes.*` (the pure combination and tests against the box),
`src/server/cull_volume_fader.*` (advances the fades). Changed:
`src/imgui/genie_ui_renderer.cpp`, `src/imgui/viewport_picking.cpp`,
`src/imgui/shadow_pass.*`, `src/render/tile_quads.cpp`,
`src/render/geometry_batch.hpp`, `src/server` (`session_tick`, `genie_context`,
`genie_registry`), `src/editor` and `src/imgui/scene_gizmos.cpp`, `docs/`.

## 2. Design goals

1. **Off costs nothing.** With no volume in effect, a frame has the same
   quads, runs and pixels as before.
2. **One rule for everything drawn.** Tiles, sprites, text and particles use
   the same box test and the same combination, in every view (top, side,
   isometric, perspective, any heading) and on every backend.
3. **No pop and no flash.** Handing over from one volume to another in one
   tick never flashes what both, or neither, of them hide.
4. **State per volume, not per tile.** Fading a roof of thousands of tiles
   advances one number.
5. **Hidden is cheap.** Fully hidden tiles and objects are dropped before they
   are sorted, so hiding a building saves work.

## 3. Key abstractions

### 3.1 `CullVolumeComponent`

Registered in `"genie"`, parent `Component`, script alias `cull_volume`,
category Rendering.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `"enabled"` | bool | true | Whether the volume has an effect. |
| `"mode"` | key: `Exclude`, `Include` | `Exclude` | Hide what is inside, or what is outside. |
| `"size"` | vec3 | (128, 128, 96) | Extent in world units. |
| `"offset"` | vec3 | (0, 0, 0) | Moves the box from the object's position. |
| `"scope"` | key: `Scene`, `Layer` | `Scene` | Affects every layer, or only the volume's own. |
| `"fade_time"` | float | 0.25 | Seconds for a full fade, in or out; 0 is instant. |

- The box is centred on the object in x and y and **stands on it** in z: it
  spans `[z, z + size.z]`, `z` being `height_of(object)` plus the offset. An
  object placed on level `k` thus holds a volume starting at that floor.
- The box is **always aligned with the world axes**: only the object's world
  position matters, its rotation and scale (and its parents') are ignored, and
  `"size"` and `"offset"` are world units. A volume may move with its object.
- A size of 0 or less on any axis contains nothing.
- The volume counts as enabled only while its object is `visible_in_tree()`,
  like a light or a viewer. Its layer's `"visible"` does not matter.
- Its **weight** (0 to 1, how far its effect has faded in) is a plain C++
  member: runtime state, never saved or replicated.

### 3.2 What is inside

Each drawn thing is tested by **one centre point**. Touching the box is not
enough, and nothing is clipped by it.

| Thing | `(x, y)` | z |
|---|---|---|
| Floor face or ramp of a `TilemapComponent` | centre of its cell | its level's floor |
| Wall face (any side of a block) | centre of its cell | **half a level above** its level's floor |
| Upright sprite or text, video, particle emitter (all its particles), `TileSpriteComponent` (all its tiles) | the object's world position | `height_of()` plus half a scene cell |
| `Flat` sprite or text (a rug, a decal) | the object's world position | `height_of()` |

So a floor and what stands on it differ by half a cell in height, and the
bottom and top of the box choose between them. With 32-unit cells and a
three-level house (floor on level 0, walls on 0-2, roof on level 3):

| Box z range, in cells | Holds |
|---|---|
| 0 to 3 | the floor, the walls and what stands in the rooms, not the roof |
| 0.25 to 3 | the walls and what stands in the rooms, **not the floor** |
| 0 to 0.25 | the floor only |
| 3 to 5 | the roof and what stands on it |

This separates a wall from a floor that shares its cell. A room's back wall is
often the south face of cells whose floor is the ground outside: an include
volume over the room's cells from 0, plus one over the whole footprint from
0.25, shows the rooms and every wall but no ground outside.

A wall's `(x, y)` is its cell's centre, not the edge it stands on. That edge
is where grid-aligned boxes end, so testing it would make the north and south
walls of a room behave differently; with the cell's centre the sides of a
block also stay together. Bounds are half-open: a point on the lower bound is
inside, one on the upper bound outside, with a slack of 0.01 units
(`slice_cut::kSlack`) so that rounding cannot move a floor lying on a bound.
A stamp is cut face by face: the author chose the box.

**Which layers.** Screen-space layers are never affected. A volume of scope
`Scene` affects all others; on a parallax layer world positions are compared,
ignoring the parallax (as 52 section 3.1 does). An `Include` volume of that
scope therefore also hides backdrops; use `Layer`, or 3.4, to keep them.

### 3.3 Combination

For a drawn thing at point `p` on a layer, take the volumes whose scope covers
that layer. With `w` a volume's weight and sums clamped to 1:

```
included(p) = 1 - min(1, sum of w over all Include volumes)
                + min(1, sum of w over the Include volumes containing p)
excluded(p) = min(1, sum of w over the Exclude volumes containing p)
alpha(p)    = included(p) * (1 - excluded(p))
```

With settled weights this is: **visible when inside at least one enabled
include volume (or there is none) and inside no enabled exclude volume.**
Exclude wins where both apply.

`alpha` multiplies what the other fades give (`sight_alpha()`, the slice cut).

Sums, not maxima, keep hand-overs clean. When A is disabled and B enabled in
the same tick with equal fade times, their weights add up to 1 throughout, so
a roof in both stays hidden and everything outside two include rooms stays
hidden while one room fades into the other. A maximum would dip to 0.5 halfway
and show it.

### 3.4 `CullTargetComponent`

Opt-in, script alias `cull_target`, for objects the point rule does not suit.
It applies to its object and all its descendants; the nearest one up the tree
wins.

| Field | Type | Default | Meaning |
|---|---|---|---|
| `"response"` | key: `Together`, `Ignore` | `Together` | `Together`: the subtree is tested at this object's position, as one. `Ignore`: volumes never hide it. |

`Together` is for things made of parts. The head of a character built from
child sprites is drawn above the body by standing further north, so near a
room's north wall it would be outside a volume that holds the body. `Ignore`
is for a player, a marker or a backdrop that must always show. On an object
with a `TilemapComponent`, `Together` tests the map as one thing and `Ignore`
exempts it.

### 3.5 `cull_volume_set`

A plain value, no bison, unit-tested alone: the volumes of one scene with a
weight above 0, each as a min and max corner, mode, weight and layer (or none).
A test is six comparisons.

- `gather_cull_volumes(scene, settled)`: reads the component index;
  `settled` uses `"enabled"` instead of the weight (editor preview).
- `for_layer(layer)`: the subset that applies, empty for screen-space layers.
- `alpha_at(x, y, z)`: section 3.3.
- `for_map(map)`: the same volumes as **ranges of the map's cells and levels**,
  one level range for floors and one for walls. Map cells are on the scene
  lattice (56 section 3.4) and the boxes are axis-aligned, so the conversion is
  exact and done once per map and frame; a face is then tested with integer
  comparisons and its centre is never computed.
- `alpha_over(chunk, face)`, on that form: the one alpha of a whole chunk's
  faces of one kind and level when every volume contains or misses all of them,
  else nothing ("mixed"). Per face kind and level, because the walk takes a
  chunk one such plane at a time, and a roof is usually a plane of its own.

## 4. Data flow

1. **Input and scripts** set `"enabled"` at any time in the tick.
2. **`cull_volume_fader`**, held by `genie::context`, runs in
   `update_session()` after the scripts' late phase, so a change made in
   `on_late_tick` shows in the same frame. It moves each weight linearly
   toward 1 or 0 by `dt / fade_time`, with the scaled game clock, and is one
   of the managers whose clock `reset_clocks()` restarts. A paused game keeps
   its fades where they are.
   - A volume seen **for the first time** (scene load, restored save, spawned
     prefab) takes its final weight at once: a game loaded inside a house does
     not start by fading the roof. To fade in something spawned, spawn it
     disabled and enable it in a later tick.
   - Stopping play mode forgets all weights.
3. **Rendering**, once per Viewport: gather the set (game views, and Scene
   views with the preview on; never offscreen renders). When it is empty the
   steps below are skipped.
4. **Per layer, before `sort_cells()`:** drop entries with alpha 0. Tilemap
   chunks are tested first with `alpha_over()`:
   a hidden chunk is not expanded, a chunk with one alpha needs no test per
   tile, only a mixed one tests each face.
5. **Per cell:** objects multiply their alpha into `frame_builder::set_fade()`;
   tiles and faces get theirs from `tile_tint`, next to the slice cut. Alpha
   is a vertex value, so batches do not split.
6. **Shadow casters** (their own wider query) and **receiver records** get the
   same alpha (section 6, D6).
7. **Picking** in a game view skips objects and faces with alpha 0:
   `find_object_at_point()` takes the set beside its slice cut. Pointer events
   go to what is seen behind a hidden roof.

## 5. Public API contract

Everything in 3.1 and 3.4 is a bison field, so RMI, MCP, the Inspector,
property animation, prefab overrides and saved games reach it with nothing
more. Methods of `CullVolumeComponent`:

| Method | Result |
|---|---|
| `set_enabled(enabled, fade_time = -1)` | Sets `"enabled"`; `fade_time >= 0` replaces the field for this change only (0 for a teleport or a cutscene cut). Outside a running simulation it only sets the field. |
| `weight()` | The current weight, 0-1. |
| `contains(x, y, z)` | Whether the point is in the box, enabled or not. |

Writing `"enabled"` directly is equivalent to `set_enabled(enabled)`. An
unknown `"mode"`, `"scope"` or `"response"` reads as its default; a negative
`"fade_time"` reads as 0. No method fails.

```python
class House(Behaviour):          # on an object with a TriggerComponent
    def on_enter(self, other):
        if other.has_tag("player"):
            self.roof.cull_volume.enabled = True

    def on_exit(self, other):
        if other.has_tag("player"):
            self.roof.cull_volume.enabled = False
```

(`self.roof` is an object reference; the volume may equally sit on the
trigger's own object.)

**Networking.** Neither component has a `Replicated` field: what is hidden
depends on where each peer's own player stands.

**Editor.**

- Create > Rendering > Cull Volume; viewport icon category "Cull Volumes".
- Gizmo of the selected volume: the box's edges as the view projects them,
  with a handle on each face that changes `"size"` and `"offset"` together so
  the opposite face stays put. With the usual snapping, x and y snap to
  scene-grid cells and z to quarter cells, so a bound can fall between a floor
  and the walls standing on it. The floor and wall tiles the box holds are
  outlined while it is selected. One drag is one undo step.
- The Scene view never hides anything by itself, also while playing, so hidden
  parts stay editable. View > **Preview Cull Volumes** (off by default,
  transient) applies the enabled volumes there without fades, to drawing and
  click selection.

## 6. Design decisions

- **D1. A box in `(x, y, z)`,** not an area in the ground plane. Only height
  tells a roof from the room under it. Rejected: a list of tile layers or
  objects to hide, which needs no box but splits a house over several maps and
  must be maintained by hand; objects that move in or out would not follow.
- **D2. One centre point per thing,** with walls and standing objects half a
  cell above floors. Rejected: everything that touches the box, which cannot
  take a wall without the floor beside it; testing walls at their level's
  floor, as the slice cut does, which cannot tell them from the floor of their
  cell; and clipping in the shader, which needs a world position per pixel and
  cuts sprites in two. The half cell is fixed rather than taken from the art,
  so the image an object shows never decides whether it is hidden.
- **D3. Each object by its own position,** not by its top-level object. A
  "House" object is typically the parent of roof, walls and furniture, which
  must hide separately. `Together` covers what must stay in one piece.
- **D4. Weights per volume, combined by clamped sums.** Rejected: an alpha per
  tile and object that moves toward its target. It gives perfect fades for any
  timing but needs state for every tile ever hidden.
- **D5. One `"fade_time"`,** not one for in and one for out: hand-overs (3.3)
  rely on both running at the same speed.
- **D6. Hidden things cast no shadow, and it fades with them.** A roof's
  shadow in a room whose roof is gone looks wrong, and a shadow that stays
  until alpha 0 pops. Caster and receiver records gain an `alpha` that scales
  the stamp and the erase. `sight_alpha()` is passed through it too, which
  removes the same pop from sight fades.
- **D7. Lights and light occlusion are not touched.** Occluders also decide
  what is seen and lit (50, 52), so hiding a wall must not let enemies look
  through it or a lamp shine past it. A game that wants a hidden storey's
  lamps off disables them.
- **D8. A fader, not a bison manager.** It has no public surface of its own;
  everything callable is on the component (01, "Every public capability").
- **D9. Not an extension of the slice cut.** That is one box of grid bands
  shared by the editor's views, with whole levels as its unit; this is many
  boxes in scene data. They share only the place where tiles take their tint.
- **D10. No rotation.** Everything is built on the grid, and an aligned box
  becomes cell ranges, so a tile costs a few integer comparisons and most
  chunks none per tile. Views turn the picture, not the world, so an aligned
  box suits the isometric view too. Other outlines are several boxes.

## 7. Constraints and invariants

- No volume with a weight above 0: no per-cell test, identical output.
- Volumes never change simulation results, on any peer.
- Adding, moving or switching a volume never rebuilds the quad tree, tilemap
  geometry, collision or navigation.
- Dropping hidden cells does not change the relative order of those left.
- Weights are written only by the fader and read by rendering, both on the
  render thread under the session lock.
- `sdl3_gpu`, `sdl3_gl` and the GLES profile look alike; the only shader work
  allowed is in the shadow stamp and erase, and only if vertex colour cannot
  carry the alpha.

## 8. Limitations

- Hand-overs are seamless only when both changes fall in the same tick and
  the fade times are equal. Otherwise what neither or both hide can show
  briefly. With one trigger per room, let the script that enables the new
  room disable the old one.
- While fading, stacked faces show through each other (a wall behind a wall),
  as sight fades do.
- Removing an enabled volume, or its object, ends its effect at once; disable
  it first to fade.
- Ambient occlusion (60) is read from the grid, so the floor keeps the dark
  band where a hidden wall stands.
- World-space UI that is hidden still takes UI focus and clicks
  (`ui_manager` hit-tests on its own). Hide it with `"visible"`.
- Later, if wanted: a remaining opacity instead of fully hidden; easing;
  spheres; a volume shaped by a tile selection.

## 9. Integration boundaries

- **54 (levels).** Its planned `"level_cull"` hides storeys by the camera's
  level; volumes hide by game logic. A thing must pass both. Its planned rule
  that nothing under a *drawn* upper floor is drawn must treat a floor whose
  alpha here is below 1 as not drawn, or the rooms would stay empty while the
  roof fades.
- **48 (rooms).** `RoomComponent` may later drive an include volume; nothing
  here depends on it.
- **52 (sight).** Independent; the alphas multiply.
- **34 (post-processing).** The aux pass draws the same runs, so hidden things
  are in none of its inputs.
- No bison or wish change.

## 10. Testing

- **Pure set** (`src/scene/tests`): each mode alone; two includes (union), two
  excludes, include and exclude overlapping; bounds and slack; the object's
  rotation and scale ignored; zero size; scope and screen-space layers; the hand-over sums
  (a point in both, in neither, in each) at several weights; `for_map()` and
  `alpha_over()` agree with `alpha_at()` at every face of random boxes, on
  offset and subdivided maps too.
- **Centres:** each row of the z table in 3.2; a wall without the floor of its
  cell; the four walls of a room alike; upright and `Flat` sprites on a floor.
- **Fader:** linear fade over `fade_time`; 0 is instant; first sight is
  settled; reversing halfway continues from the current weight; the
  `set_enabled()` override applies once; time scale 0 holds; Stop resets.
- **Component:** fields and methods through bison and from a script; save and
  load keeps `"enabled"`; clone does not share a weight.
- **Recording renderer** (`src/imgui/tests`): no volume gives the same draw
  list as before; the roof's faces are absent and the room's present; alpha
  0.5 halfway; `Together` and `Ignore`; a hidden caster leaves no record; the
  editor's Scene view is unaffected unless previewing.
- **Picking:** an object under a hidden roof gets the pointer event; under a
  shown roof tile map the result is as before.
- **Screenshots** on both backends: a house with its roof shown, half faded
  and hidden, in top, isometric and perspective views.
