# Platformer — Development Notes

A log of how the game was built, in order: the raw material of its tutorial.

## Setup

Engine commit `f255f222`, built with `-DCMAKE_BUILD_TYPE=Release -DWISH_ENABLE_AUTOMATION=ON`. The kit is in
`examples/downloads/platformer`. The trials below were made in a throwaway project
that is not kept; frames were cut out of the kit's strips by a small script, for the trial only.

## Before building: does a kit map work as blocks in perspective?

- **Goal:** the whole look depends on it.
- **Did:** the first map (`1.tmx`), read by a script and painted over MCP: `paint_blocks` with cubes of color 0
  (only their tiles show) in three depth rows, then `paint_tiles` for the fronts (`depth` 0) and for `east`, `west`,
  `top` and `floor` faces wherever a cell has no neighbour. Camera: *View Pitch* `Side`, *Perspective* 0.4,
  *Horizon* 3.
- **Check:** ![](images/00_map_in_perspective.png)
- **Learned:**
  - It works at once, and looks better than flat. The kit has no tiles for tops and sides; the inner
    tile of the same material does for sides, but grass wants a top of its own.
  - A tilemap without a *Cell Size* logs a warning about 32 x 32 cells until its tileset is loaded.

## Before building: parallax from depth rows

- **Did:** pillars in rows -8, -16 and 3 of the same map; a kit background as a `Tiled` sprite on a layer with
  *Backdrop* and *Camera Distance* 3; pictures with the camera at x 200 and 300, *Level Cull* `All`.
- **Check:** ![](images/00_parallax.png)
- **Learned:** rows move apart as they should, with no script. Far rows in full color look like
  platforms one could reach: they need a tint, so a map of their own.

## Before building: do the importers take the kit?

- **Did:** `tmx_import.py` on `1.tmx` and `2.tmx`; the prefab of the first in a side view and in a top view.
- **Check:** ![](images/00_imported_map.png) Left: from the side, the edge of a floor. Right: from the top, complete.
- **Learned:** the importer reads the map perfectly, but only as a floor (gap 2). The two maps gave two tilesets
  with the same tiles. For strips there is no importer at all (gap 1).

## Before building: physics at pixel scale

- **Did:** bodies of 16 x 26 units, *Gravity Scale* 60, in one scene at 60, 240 and 480 physics steps a second. A
  script on each logs heights and speeds.
- **Check:**

| Trial | Result |
|---|---|
| Landing at 60 steps, hero dropped 28 units | Feet 2 units in the ground, then up by about 3 units a second |
| Deepest seen after a drop of 68 units, 240 / 480 steps | 1.0 / 0.3 units |
| Jump at 286 a second | 67.6 to 68.1 units: 4.25 tiles, as computed |
| Launch at 600 a second | 134 units high, what 400 a second gives; no warning |
| Drop of 160 units | Speed ends at exactly 400 |
| Running over tiles, 120 a second | Never slower, height within 0.4 units |
| Jump through a `one_way` floor face at height 80 | Lands on it, but rests at 82 |
| A body dropped onto another | Stands on it |

- **Learned:**
  - How deep a landing goes is luck at 60 steps: it depends on where in the step the ground is met, up to
    5 units at full falling speed. More steps make it small.
  - `collision: None` on a `one_way` tile removes the platform: it must be `Full`.
  - The first line of a coarse grid of trials lied: at 60 steps two drops happened to land well. Only the hero's
    own log showed the sinking.
  - Scripts have no `'%.1f' % x`; use `round()`.

## Engine gaps

What the engine lacks or gets wrong, found while designing. Not worked around: the user decides (see
[examples/CLAUDE.md](../../CLAUDE.md)). Suggestions are in the TDD's section 8, with the same numbers.

| # | The game needs | What the engine does | How it was found | User's decision |
|---|---|---|---|---|
| 1 | Animations from sprite sheets | One file per frame; slices are still images | `docs/animation.md`, "Names of the source files"; spec/13, "Slices" | Approved, done in `44197a3a` |
| 2 | Tiled maps in the side view; one tileset for several maps | Cells become floor faces; a tileset per map | Tried, above | Approved, done in `44197a3a` |
| 3 | Gravity, speeds and contacts that suit pixels | Gravity is the constant `kDefaultGravityY`; the scene's *Gravity* serves floor agents only; 400 units a second at most; sinking | Measured above; `src/physics/physics_manager.cpp` | Approved, done in `315588b2` |
| 4 | Feet on the platform, not above it | The shape reaches from half of *Wall Thickness* below to half above | Measured above; `src/scene/tilemap_collision.cpp`, the `floor` case | Approved, done in `315588b2` |
| 5 | `one_way` on front faces | Read for `floor` faces only | Read in the same function, not tried | Approved, done in `315588b2` |
| 6 | Collision filters | None; spec/11 lists it under "Known limitations" | Two bodies, above; the Rigidbody's fields | Approved, done in `315588b2` |
| 7 | *Backdrop* over MCP | "the layer tools cannot set 'backdrop'" | Tried `set_layer` and `create_layer` | Approved, done in `d221bc62` |
| 8 | A font from an image | TrueType only | `docs/`, not tried | Later |
| 9 | A prefab made by an import to change in the open scene too | `docs/prefabs.md` says instances follow a changed prefab, but after a rebuild of the assets the scene keeps the old one until it is opened again: `reload_built_assets()` does not sync the prefabs | Changed `meadow.tmx`, imported again, looked at the open level | |
| 10 | Nine levels that use two maps | A scene stores every tile of the map's prefab again: 1.7 MB for one *Meadow* | Size of `level_1.scene` | |
| 11 | A trigger whose object stands at its foot | A Trigger has no *Offset*; a Rigidbody has one | Fields of both components | |
| 12 | An enemy that starts looking to the other side: *Scale* x -1 with a `Dynamic` Rigidbody | It is turned upside down and hangs below the floor. The body's angle is read from the mirrored transform as 180 degrees (`extract_rotation_radians()` in `src/physics/physics_manager.cpp`) | One sprite with a body and scale -1, played; also the elephant when it turns in its first frame | |
| 13 | A project folder that can be committed | The `.gitignore` of a new project leaves out `.genie/`, where the editor keeps the saves of the played game | `git status` after playing | |

## Ideas for the tutorial

- Turn *Perspective* from 0 to 0.4 on a finished level: the best first picture.
- Change one tile in the kit's image and watch every level change.
- Set the hero's *Gravity Scale* to 20 and 120: why platformers fall faster than stones.
