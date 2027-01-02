# Platformer — Technical Design Document

How [GDD.md](GDD.md) is built with the editor and scripts alone. Status:
**approved and built**; the engine gaps are in the [notes](NOTES.md#engine-gaps). What is called
*measured* was tried in the engine first ([NOTES](NOTES.md)).

## 1. Overview

- **A flat world, seen from the side.** A level is a tilemap in genie's
  [side view](../../../docs/tilemaps.md#side-view-platformers): x to the right, z up. The camera has no
  *Perspective*: the kit draws fronts only. Scenery stands in scene layers with another
  *Camera Distance*, so **parallax needs no script**.
- **The art stays as it came.** The kit's files lie untouched in `art/`, outside
  `assets/`, and [importers](../../../docs/importing.md) turn them into atlases, tilesets and maps.
  Change a drawing or a Tiled map and the game follows.
- **Physics moves, scripts decide.** Hero and enemies are Box2D bodies whose speed a
  script sets each frame. Pickups, traps and the goal are triggers.
- **Everything is a prefab**, so a level is a map plus placed prefabs.

![Level 1](images/12_meadow.png)

## 2. Project settings

- **One world unit is one pixel of the art;** a tile, and the scene's *Cell Size*, is 16.
- 1280 x 720. `render.texture_filter` is [`PixelArt`](../../../docs/texture_filtering.md): hard pixels that do not
  shimmer where the scale is no whole number, which is so in the scenery and on a phone's screen.
- Scene: *Physics Plane* `Vertical`, *Cell Size* 16.
- Camera: *View Pitch* `Side`, *Orthographic Size* 120 (3 screen pixels a unit; 26.7 x 15
  tiles in view).
- `"physics": {"step_rate": 240, "units_per_meter": 16, "layers": ["Hero", "Enemy"]}`; the scene's *Gravity* is 600.
- `"platforms"`: a phone fills its screen (`video.fit` `expand`), and a touch screen has no cursor.
- `"input_maps": ["input/platformer.inputmap"]`, `"folders": ["../shared"]`, one startup package.

| Movement | Tiles | Units |
|---|---|---|
| Running speed | 7.5 /s | 120 /s |
| Gravity | 37.5 /s² | 600 /s² |
| Jump speed, for 4.25 tiles | | 286 /s |
| Second jump, for 3.25 tiles | | 250 /s |
| Spring, 7 tiles | | 367 /s |
| Fastest fall | 20 /s | 320 /s |

All stay below 400 units a second, where Box2D cuts speeds (measured).

## 3. Scenes and layers

| Scene | Purpose | Layers, back to front |
|---|---|---|
| `loading.scene` | Shown until the next scene is loaded (setting `loading.scene`) | Screen (camera, one word) |
| `menu.scene` | Title, level selection, settings, credits | The same, with a piece of Meadow |
| `level_1.scene` ... `level_9.scene` | One level each. 3 to 9 are saved copies of 1 and 2 | Sky, Hills, Far, World, Front, UI |

- **Sky:** *Backdrop* on, *Camera Distance* 3; a kit background as a `Tiled` sprite.
- **World:** the ground's tilemap and all objects, *Sort Mode* `Index`.
- **UI:** screen space. HUD, pause and result are one prefab, `level_ui.prefab`.
- One `Ambient` light: the art has its light painted in.
- Nine scenes rather than one with a parameter: each copy can become a level of its own
  without touching the others, and `level.py` has only the number to know.

### Parallax

| Layer | Contents | *Camera Distance* | Moves at | Prefabs |
|---|---|---|---|---|
| Sky | Pattern | 3, *Backdrop* | 1/3 | |
| Hills | Hills, faint | 2.25 | 4/9 | `meadow-hills`, `factory-hills` |
| Far | Pillars and platforms, pale | 1.5 | 2/3 | `-far` |
| World | **The level:** everything that moves or is touched | 1 | 1:1 | `meadow`, `factory` |
| Front | A few blocks in shadow, passing by | 0.8 | 5/4 | `-front` |

- A farther layer also looks smaller and shows more of itself: its maps reach past the ends of the level
  and below it (`tools/make_levels.py`).
- **Far looks far:** the *Haze* of `Hills` and `Far` mixes them with the color of the wallpaper
  ([art guide](ART_GUIDE.md)). Solid, nothing shows through.
- **Scenery is not solid ground:** its layers in Tiled have the property `collision` off.
- Front blocks stay below the lowest path and away from pits, so they never hide the hero.

## 4. Import pipeline

```
examples/platformer/
  art/craftpix/        the kit's files, unchanged: only those the game uses
  art/levels/          meadow.tmx, meadow-far.tmx, ...: our levels, edited in Tiled
  assets/textures/     hero.meta, enemies.meta, ... : "import" sections
  assets/tilesets/     levels.meta                 : "import" section, makes their prefabs
```

| Art | Importer | Result | Works today |
|---|---|---|---|
| Animation strips (characters, enemies, gems, flags, traps) | `sheet` | One atlas per group, named animations | yes, since gap 1 |
| `Tileset.png`, `GUI.png` with the maps | `tiled` | Tileset with collision from Tiled's tile properties; the level as a prefab | yes, since gap 2 |
| Buttons, icons, numbers, panels, backgrounds | none, plain images | `texture_atlas` with *Sliced* frames | yes |

- The generated files and the `.import.lock` are committed, so nobody needs Python to
  open the game.
- A level is four maps in Tiled, one a layer of the scene: `meadow.tmx` is the ground, `meadow-far.tmx`,
  `-hills` and `-front` the scenery. The scene holds the imported prefabs and the placed prefabs, so a new import never touches our work.
- The tutorial's exercise: change a color in `Tileset.png` and a platform in `meadow.tmx`,
  press refresh, and see both in the game.

## 5. Objects and prefabs

Positions are the feet. Bodies are `Box`, *Fixed Rotation*, friction 0.

| Prefab | Components besides Pose and (Animated) Sprite | Script | Tags |
|---|---|---|---|
| `hero` | Rigidbody `Dynamic` 16 x 26 | `Hero` | `hero` |
| `walker` | Rigidbody `Dynamic`; a Path Follower, its route | `Walker` | `enemy` |
| `hopper`, `charger`, `licker` | as `walker` | one each, all from `Enemy` | `enemy` |
| `cannon`, `cannonball` | Rigidbody `Dynamic` / Trigger, moved by its script | `Cannon`, `Shot` | `enemy` / `hurts` |
| `crusher` | Rigidbody `Kinematic` | `Crusher` | |
| `coin`, `gem`, `star` | Trigger `Circle` | `Pickup` (kind, value) | |
| `checkpoint`, `goal`, `sign` | Trigger (not the sign) | `Checkpoint`, `Goal` | |
| `spring` | Rigidbody `Static` | `Spring` | |
| `spikes`, `saw`, `coil` | Trigger; the saw a Path Follower | one each | |
| `crumbling` | Rigidbody `Static` | `Crumbling` | |
| `box_wood`, `box_plank`, `box_metal` | Rigidbody `Static` 22 x 22 | `Box` (hits, coins) | `box` |
| `level_ui`, `level_button`, `button` | Game UI components | `Hud`, `GameMenu`, `LevelButton`, `Button` | |

## 6. Scripts

| Script | Class | Responsibility | Talks to |
|---|---|---|---|
| `progress.py` | no behaviour | Best result of each level, in `genie.storage`; the number of the level played | |
| `level.py` | `Level` | Lives, coins, stars, checkpoint; done and game over. The only one that changes them | publishes |
| `hero.py` | `Hero` | Section 4 of the GDD: run, jump, stomp, hurt | `Level` |
| `follow.py` | `Follow` | The camera: ahead of the hero, inside the level on a screen of any shape (`genie.camera.view_size`) | |
| `enemy.py` | `Enemy` | What all enemies share: walk a route, be stomped | |
| `walker.py`, `hopper.py`, ... | one each | What is special | `Enemy` |
| `pickup.py`, `goal.py`, `checkpoint.py`, `spring.py`, `spikes.py`, `saw.py`, `coil.py`, `crumbling.py`, `box.py` | one each | One object each | `Level` |
| `main_menu.py`, `level_button.py`, `hud.py`, `game_menu.py`, `button.py` | one each | One part of the screen each | subscribe |

`Level` publishes `coins_changed`, `star_found`, `lives_changed`, `level_done` and
`game_over`; the interface only listens.

**On the ground?** `genie.physics.circle_cast` moves a circle of the hero's width a little
down from the feet; ground is a hit whose normal points up. Two timers add coyote time and
the jump buffer. With `ignore=self.object` a cast sees what the hero's body can touch: its own depth row.

**A stomp** is a contact whose normal points up, out of the enemy's top; anything else hurts.
It is decided in one place, `Hero.on_contact`.

**Walking enemies** go from where they stand to the other end of the line of their
[*Path Follower*](../../../docs/shapes.md#paths) and back. Its *Playing* is off: gravity and the script move them, it
only holds the route, to be dragged in the Scene view. One that gets no further for 0.3 seconds turns early.

**What plays once** (spring, crumbling plank) or from time to time (coil) has no *Animation* at rest, so
that its Sprite shows its own image. Stopping with *Playing* would keep the frame reached.

## 7. Input, UI, audio, saving

- Actions: `Move` (axis1d), `Jump`, `Pause` (buttons), for keyboard and gamepad. Menus use the
  engine's `ui_navigate`, `ui_submit`, `ui_cancel`.
- Touch screens: `TouchControls` in the prefab `level_ui`, a *UI Touch Controls* that the engine shows and
  hides. `MoveStick` drives `Move` and `JumpButton` `Jump`, so no script knows of them. The pause is the
  HUD's own button, which works while other fingers hold those two.
- Interface: a canvas of 640 x 360, so that the kit's 17-pixel buttons appear at a whole scale;
  panels and buttons are `Sliced` with 5-pixel borders; buttons use the kit's raised image for
  *Normal* and its flat one for *Pressed*.
- Pause: `genie.time.scale = 0`.
- Sounds and music are made by `tools/make_audio.py`; music ends as `.ogg`.
- Saved in `genie.storage` under `levels`: `{"1": {"done": true, "stars": 2, "coins": 31}}`. Volumes
  and fullscreen are bound to `genie.settings`.

## 8. Risks and engine gaps

**1 to 7 and what building and playing found (9 to 31) are closed; 8 comes later. All are in the notes. None was worked around** ([rules](../../CLAUDE.md#when-the-engine-falls-short)).
How each was found is in [NOTES](NOTES.md).

| # | The game needs | The engine now | Suggestion | Needed for |
|---|---|---|---|---|
| 1 | Animations from sprite sheets | The atlas wants one file per frame; *slices* give still pieces. The kit has 65 strips, and so has nearly every pack | An importer `sheet`: frame size, animation names, frame rate, pivot; an animated prefab as from Aseprite | every animated prefab |
| 2 | Tiled maps in the side view | An imported map lies flat on the floor; from the side only its edge shows, and nothing collides as ground. Each map also gets a tileset and an atlas of its own | Options of `tiled`: `"view": "side"` (cells become south faces, height up), `"thickness"` with tiles for tops and sides, several maps with one tileset | levels from Tiled |
| 3 | A platformer's physics in pixels | 1 unit is always 1 metre. So: gravity is fixed at 10 and the scene's *Gravity* is ignored in `Vertical` (every body needs *Gravity Scale* 60); speeds are cut at 400 without a warning; at 60 steps a landing hero sinks 2 pixels and rises back in most of a second | Scene *Gravity* also for `Vertical`, and a *Units per Metre* setting (Box2D has it) that scales limits and tolerances. The sinking alone is helped by `step_rate` 480: 0.3 pixels | good feel; the numbers above work without it |
| 4 | Standing *on* a platform | **Bug:** a `floor` tile's collision is centred on its line, so feet rest 2 units above what is drawn (half of *Wall Thickness*) | The top of the shape on the line | planks |
| 5 | Planks one can jump through | `one_way` counts only for `floor` faces, not for the front faces a side-scroller is painted with. A drawn plank needs a second, invisible tile above it and a copy of its image without collision | `one_way` on front faces: the top of the cell | planks |
| 6 | Bodies that ignore some others: the hero while flashing, enemies among themselves, shots | Everything collides with everything | *Collision Layer* and *Collides With* on Rigidbody and Trigger, named in the project, also for casts | hurt hero, enemies |
| 7 | Switching on *Backdrop* | `set_layer` and `create_layer` over MCP cannot set it (nor *Perspective*); the editor can | Add both fields | every scene made by an agent |
| 8 | The kit's letters as a font | Fonts are TrueType only | Fonts from an image, later. Until then genie's own pixel font, which is a design choice and no workaround | nothing |

**Order I would close them:** 1, 6, 4, 5, 2, 7, then 3; 8 can wait.

| Risk | Check |
|---|---|
| The hero catches on the seams between tiles | Measured: 1 second over 7 tiles at full speed, never slower, height changes under 0.4 pixels. Again with real levels |
| One-way platforms | Measured: jumped through from below and landed on |
| The view confuses: can I stand on that block? | Scenery is pale or dark; the user judges |
| Feel of the jump | The user judges |

## 9. Build order

| # | Step | Result to check | Needs gaps | Status |
|---|---|---|---|---|
| 0 | The approved engine changes | Tests of each | | Done |
| 1 | Project, `art/`, imports | It opens; every image and animation is in the Assets panel | 1, 2 | Done |
| 2 | Hero in a test room | Runs, jumps, stands on planks | 3, 4, 5 | Done |
| 3 | Pickups, checkpoint, goal, `Level` | A room can be finished | | Done |
| 4 | Enemies | Each does what the GDD says; stomp and hurt | 6 | Done |
| 5 | Traps and boxes | The same | 6 | Done |
| 6 | Level 1, Meadow, with its scenery | Played from start to flag | 7 | Done; obstacles tested one by one |
| 7 | Level 2, Factory | The same | | Done |
| 8 | HUD, pause, results | All reachable with mouse, keys, gamepad | | Done; gamepad not tried |
| 9 | Main menu, level selection, settings, saving; levels 3 to 9 as copies | Nine levels start, results are kept | | Done |
| 10 | Sound and music | Every event is heard | | Done |
| 11 | Polish, packaged build | The GDD's checklist | | Package built; the rest open |

## 10. Testing

- **With real input:** `tests/play.py` over MCP, run by ctest: the menu to all nine levels, jump heights
  against section 2, the second jump, running, coins, pause, a walker's route, coil, plank and crusher, the marks of a
  saved result, two fingers on the touch controls, and the camera on a wide screen. Still to write: a stomp and a
  side hit for each enemy, the other traps, a level from start to flag.
- **By eye:** screenshots of both levels on both renderers.
- **By hand:** feel, difficulty, sound, by the user.
