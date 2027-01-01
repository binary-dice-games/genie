# Arcade — Development Notes

A log of how the game was built, in order: the raw material of its tutorial.

## Setup

Engine commit `9ea5276`, built with `-DCMAKE_BUILD_TYPE=Release -DWISH_ENABLE_AUTOMATION=ON`. The kit is in
`examples/downloads/arcade`. The trials below were made in a throwaway project that is not kept, with stand-in
tiles; pictures are from `sdl3_gl` with software rendering.

## Before building: does the dark dungeon work?

- **Goal:** light, sight and fog together are the point of this game.
- **Did:** a map of 44 x 23 cells over MCP: `paint_tiles` for the floor, `paint_blocks` with cubes for walls and a platform,
  cylinders for columns, then wall and top tiles on their faces. A hero with Light, Vision, Floor Agent; torches; a Vision Map; a script that walks
  the hero along points.
- **Check:** ![](images/00_view.png)
- **Learned:**
  - It looks right with very few settings. Walls and columns cut light and sight by themselves.
  - A light needs *Floor Pivot*, its height above the floor. At 0 it only grazes the floor and is dim; 24 is good.
  - **Remembered rooms were black**, not gray: brightness 2 of 255, because `fog_of_war` grays the lit picture and no light was
    left there. A copy of the effect that reads the input `albedo` shows them as wished (gap 3).
  - Layer *Sort Mode* must be `YSort`, else a monster behind a column is drawn on top of it.
  - *Requires Light* keeps monsters in dark corners hidden; the dark part of a room in view then looks remembered, not black.

## Before building: raised floors

- **Did:** the hero on the ground and on the platform, same camera; walking and a body at 240 units a second up the ramp, down it,
  off the edge and against the side.
- **Check:** ![](images/00_platform.png)
- **Learned:**
  - Movement is right at any speed: ramps in both directions, a fall of one level in 0.11 s, a stop at the side. So weapons
    can use the same Floor Agent.
  - Light and sight are not: both are computed on the ground (gap 2).

## Before building: many monsters, four heroes

- **Did:** 100 and 200 monsters, each with a script that walks to the nearest of four heroes.
- **Check:** scripts took 5.4 ms and 9.0 ms a frame at 4.9 physics steps a frame, so about **1.1 and 1.8 ms a step**; physics 0.2 and 0.3 ms.
- **Learned:** scripts are no problem. Frame rate says nothing here, as there was no graphics card.
  - Four lights side by side burn out to white. Camera *HDR* with *Tonemapper* `ACES` solves it; `Reinhard` is too gray.
  - A list in a script's module lives on after *Stop*. Empty it in `on_destroy`, or the next game meets dead objects.

## Before building: colors and light on monsters

- **Check:** ![](images/00_lit_enemies.png)
- **Learned:**
  - The black one in the middle has *Receive Shadows* on: a light higher on the screen is behind it. With the switch off, all are lit from
    every side.
  - Blue and orange are the same green orc with the hue turned by a sprite shader of 8 lines. Multiplying with a
    color gives mud ([comparison](images/00_tint_and_hue.png)).

## Before building: the kit's sheets, uncut

- **Goal:** the owner's rule: do not cut the art into small pictures, let the importers and toolchains do it.
- **Did:** the whole `Character2.png` (15 rows) by the importer `sheet`; two such files in one import; the whole `Tileset.png` by
  `"slices"`; `Dungeon Tileset.tmx` by the importer `tiled`.
- **Learned:**

| Trial | Result |
|---|---|
| One character, 15 rows | Right: 73 frames, prefab, pivot at the feet |
| Two characters with rows in one import | Refused: `30 animation names for 2 file(s)` (gap 6) |
| Tileset by `"slices"`, used as a stamp | Right, on floors, tops and ramps alike |
| The same tiles in `"loose"` | Refused: `no image "kit@9,3"` (gap 7) |
| Window frames of `TileMap1.png` | `"slices"` has no offset or spacing (gap 5) |
| Tiled file | Right, with animated doors and chests; not needed |

## Before building: the five gaps closed

- **Did:** each in the engine, as a change of its own with tests and docs; then the trials above again.
- **Check:** ![](images/01_platform_levels.png)
- **Learned:**
  - On a platform, light and sight pass over the walls of the level below. A room with a platform needs walls one level
    taller than the platform.
  - A light without a *Floor Pivot* of its own stands 40 units below its object: in an empty test scene the bright spot seemed misplaced.
  - Four players need no second action map: they share `Player`, and each press is told once, with the player's number.

## Engine gaps

What the engine lacks or gets wrong, found while designing. Suggestions are in the [TDD](TDD.md#8-risks-and-engine-gaps).

| # | The game needs | What the engine does | How it was found | User's decision |
|---|---|---|---|---|
| 1 | A device for each player | Reads the first gamepad only; all devices press the same actions | Read in `src/input/input_manager.cpp` and `spec/12`; no trial | closed in the engine first |
| 2 | Light, sight and fog on raised floors | Ground only | Trial, and the open step 6 of `spec/54` | closed in the engine first |
| 3 | Gray memory in the dark | Nearly black; effect only in the demo project | Trial | closed in the engine first |
| 4 | No monster in gray places | Shown whole when a corner is seen | Trial | closed in the engine first |
| 5 | Pictures at any place of a sheet | Even grid from the corner only | Read in the atlas toolchain | closed in the engine first |
| 6 | Rows of several sheets in one import | Refused | Trial | later |
| 7 | Names for cut tiles | Refused in `"loose"` | Trial | later |
| 8 | Hue on sprites | Multiplies only | Trial | later |
| 9 | Normal maps from flat art | No tool | Read | later |
| 10 | Camera for several heroes | Planned in `spec/47`, `48` | Read | later |
| 11 | Shared paths for crowds | Planned later in `spec/59` | Read, not measured | later |
| | Docs: a sprite with its own shader is not darkened from behind | It is | Trial | docs corrected |

## Ideas for the tutorial

- Turn the lights on one after the other: ambient, hero, torch, then occlusion, then sight, then memory. Six pictures of
  one room explain the whole system.
- Try: a column more; *Requires Light* off; a torch behind a door.
