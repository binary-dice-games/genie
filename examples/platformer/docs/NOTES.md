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

## Step 1: the project and its art

- **Goal:** the kit's files in the game without changing them.
- **Did:** `./build/app/genie --new_project=examples/platformer`; the used files of the kit in `art/craftpix`. Each
  `.meta` with an `"import"` section is one import: ten sheets, and `tilesets/levels.meta` for both Tiled maps.
- **By hand:** write the `.meta` ([importing](../../../docs/importing.md)), then *Assets > Rebuild*. In
  *Project Settings > Physics*: *Step Rate* 240, *Units per Meter* 16, *Layers* `Hero, Enemy`.
- **Check:** 12 of 12 imports; the hero runs in the preview of `hero.atlas`.
- **Learned:**
  - The importer turns `_` in a sheet's name into `-`: `gem_green` is `gem-green` in the atlas. The gems were
    invisible until the prefabs said so.
  - Changing the hero to another of the kit's three characters is one path in `hero.meta`.

## Step 2: hero, camera and level rules

- **Goal:** a hero that feels like a platformer's.
- **Did:** `hero.py`, `level.py`, `follow.py`; the test room `gallery.scene`.
- **By hand:** *Create > Sprite*, image `textures/hero.atlas#hero`; add *Rigidbody*: `Dynamic`, `Box` 16 x 26,
  *Offset* (0, -13), *Fixed Rotation*, *Friction* 0, *Collision Layer* `Hero`; add *Script*; drag the object
  into `prefabs/`.
- **Check:** a held button gives 4.25 tiles, 120 ms gives 2.7, a tap 1.7.
- **Learned:**
  - `level.now.hero = self` failed: the hero was made before the level, so `level.now` was `None`. A value at the top
    of the module (`level.hero`) does not depend on the order.
  - Letting go of the button did nothing at first. The event set a smaller speed, and `on_tick` of the same frame read the
    old one and set it again. Now only `on_tick` sets speeds; events leave a note for it.
  - The first jump of a level failed. The hero stood 8 units inside the wall, and being pushed out ate the jump.

## Steps 3 to 5: pickups, enemies, traps

![](images/05_gallery.png)

- **Did:** one prefab each, all in the gallery. Pickups, spikes, saw, coil and flags have a *Trigger* that
  *Collides With* `Hero`; enemies a *Rigidbody* in the layer `Enemy` that collides with `Default, Hero`.
- **Check:** played one by one: stomp and side hit of the walker, stomp of the hopper, the charge, the cannon's ball, the
  crusher from below and from the top, spring, spikes, saw, coil, plank, boxes, checkpoint, goal.
- **Learned:** what a hit was is told by the *normal* of `on_contact`: up means the hero came from above.

## Steps 6 and 7: the levels

![](images/06_meadow.png)
![](images/07_factory.png)

- **Did:** scenes with the layers Sky, World and UI, an instance of the imported map, and the prefabs on it.
- **By hand:** *Scene Settings*: *Physics Plane* `Vertical`, *Cell Size* 16, *Gravity* 600. Camera: *View Pitch* `Side`,
  *Orthographic Size* 120, *Perspective* 0.4, *Horizon* 3, *Level Cull* `All`. Drag `prefabs/meadow` to (0, 0, 0). Objects
  stand at y 8, the middle of the play row.
- **Check:** each obstacle of both levels with timed keys. Not one run from start to flag yet.
- **Learned:** the map's grid printed as text shows heights better than a picture. Two things had been put into solid crates.

## Steps 8 and 9: interface and menu

![](images/09_menu.png)

- **Did:** `button`, `level_button`, `settings_panel` and `level_ui` as prefabs; `menu.scene`; levels 3 to 9.
- **By hand:** *Create > UI > Canvas*, *Reference Resolution* 640 x 360; panels are *Sliced* images with a *UI Panel*; bind
  the sliders to `{{settings:audio.music_volume}}` and `{{settings:audio.sfx_volume}}`.
- **Check:** `tests/play.py levels` starts all nine levels by mouse and goes back to the menu by the pause.
- **Learned:** settings need no script: the bindings save them.

## Step 10: sound

- **Did:** `tools/make_audio.py` makes 17 sounds and three loops; `sound.py` plays them on the game's events.
- **Check:** the user listened on a phone: the effects cracked and got stuck (gaps 29 to 31). Since then the sound of the
  browser game is recorded and measured: `tests/wasm/audio_test.cjs`.

## After the gaps 9 to 19 were closed

![](images/10_level_marks.png)

- **Did:** the level buttons show a check mark and the stars; `sound.py` has one table and one function; the triggers of
  flags, spikes and coil stand on their object's foot with an *Offset*.
- **By hand:** put an instance of `level_button` into the scene, add the marks as children, and *Apply All Overrides* in the
  Inspector. Build, which imports the maps again; open and save each level.
- **Check:** `play.py` also presses Escape twice, and looks at the marks of a save. By play in level 2: no more hanging at the
  girder, the elephant turns and stays on its feet, a walker with *Starts Right* does.
- **Learned:** a level is 0.36 MB instead of 2.4 MB. A map says "256 times nothing" in one word now.

## Controls for touch screens

![](images/11_touch.png)

- **Did:** asked for by the user, in the engine first: *UI Touch Controls*, *UI Touch Button* and *UI Touch Stick*
  ([docs/game_ui.md](../../../docs/game_ui.md#touch-controls)). Then `TouchControls` in `level_ui`, its art, and
  `"platforms"` in `genie.project`.
- **By hand:** open an instance of `level_ui`, *Create > UI > Touch Controls* on it, set each *Action*, drag the
  images in, delete *Button B*, *Apply All Overrides*. Start the game with `--platform=android`: the mouse is
  one finger.
- **Check:** `tests/play.py ... touch` holds the stick with one finger, jumps with another and pauses with a third.
  By hand on a real phone: open.
- **Learned:** no script changed, since the controls stand for the same input actions as the keys. A floating stick is
  easier to hit without looking than one that stays in its place. The game's page in a browser with a phone's
  screen showed gap 21, which a window of 16:9 does not: `follow.py` now asks how much the picture shows.

![](images/11_wide.png)

*A phone's screen: the camera stops at the end of the level.*

## Flat again, and what playing on a phone found

![](images/12_meadow.png)
![](images/12_factory.png)

The user played it on a phone. Seven remarks, and one cause behind three of them.

- **The cause:** what the scripts see and what bodies touch were not the same. Bodies in different depth rows never touch,
  but a [cast](../../../docs/scripting.md#ray-casting) looked through **every** row. So walkers turned at pillars far
  behind them until they stood trembling in one place, the first crusher took a far platform for the ground and never
  fell, and the check for ground below the hero found scenery behind it: in mid-air, touching nothing, it could jump
  again. That was the "double jump that does not always work". There were about 400 such places in each level.
  Casts now stay in the row of their caster (gap 26), and the scenery is not solid.
- **Flat:** tops and sides did not suit the kit, so *Perspective* is 0 and our own tiles are gone. Each slice of scenery
  is a map of its own in a layer with a *Camera Distance*.
- **Haze:** the scenery was first see-through, 40 % and 25 % opaque, and the user saw it at once: pillars showed
  through hills. A layer's new *Haze* (gap 27) mixes it with the color of the wallpaper and keeps it solid.
- **Filter:** `render.texture_filter` `PixelArt`, in `genie.project`.
- **Second jump:** there was none. Now there is, with the kit's frames. A press also counts when a frame takes longer than the
  0.1 seconds it is kept: before, a slow phone could lose it.
- **Routes:** a *Path Follower* on each walking enemy, see the TDD's section 6.
- **Crusher:** faster, seen from further, and its blow hurts also when it is already deep in the hero: the contact then
  points to the side, and only pushed it away.
- **Plank, coil, spring:** they rest with an empty *Animation*. `playing = False` keeps the frame reached, and the image of
  the Sprite does not show while an animation is chosen.
- **Grates:** gap 23.
- **By hand:** *Layers > +* for `Hills`, `Far` and `Front`, drag them into place, set *Camera Distance*; drag the prefabs in
  (in Tiled, their layers have `collision` off). Select an enemy and drag the end of its line.
- **Check:** `tests/play.py` with `moves`, `patrol` and `traps`; the routes of all enemies of both levels watched for 20
  seconds; the grates walked over both ways.

## Engine gaps

What the engine lacks or gets wrong, found while designing (1 to 8), building (9 to 19) and closing those (20). Not worked around: the user decides (see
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
| 9 | A prefab made by an import to change in the open scene too | `docs/prefabs.md` says instances follow a changed prefab, but after a rebuild of the assets the scene keeps the old one until it is opened again: `reload_built_assets()` does not sync the prefabs | Changed `meadow.tmx`, imported again, looked at the open level | Approved, done in `f077409d` |
| 10 | Nine levels that use two maps | A scene stores every tile of the map's prefab again: 1.7 MB for one *Meadow* | Size of `level_1.scene` | Approved, done in `ffd9c853` |
| 11 | A trigger whose object stands at its foot | A Trigger has no *Offset*; a Rigidbody has one | Fields of both components | Approved, done in `c32bd79d` |
| 12 | An enemy that starts looking to the other side: *Scale* x -1 with a `Dynamic` Rigidbody | It is turned upside down and hangs below the floor. The body's angle is read from the mirrored transform as 180 degrees (`extract_rotation_radians()` in `src/physics/physics_manager.cpp`) | One sprite with a body and scale -1, played; also the elephant when it turns in its first frame | Approved, done in `c32bd79d` |
| 13 | A project folder that can be committed | The `.gitignore` of a new project leaves out `.genie/`, where the editor keeps the saves of the played game | `git status` after playing | Approved, done in `f077409d` |
| 14 | Stars and a check mark on each button of the level selection | A script cannot reach the children or the parent of its object: `self.object.children` is an empty reference. Only `genie.scene.find()` with a name that is unique in the scene is left | A script printed it. | Approved, done in `71795afe` |
| 15 | One function for the sounds of 17 events | `event['channel']` is a number such as `4263283546` and not the name that `docs/scripting.md` promises, when the name is only used by scripts | `KeyError` in `sound.py` | Approved, done in `71795afe` |
| 16 | A hero that slides down a wall it is pushed against | It **hangs in the air** at the seam of two collision shapes, also after the key is released: a solid tile and the strip under it are not merged. A body with round ends would slide over it, but a Rigidbody is only `Box`, `Circle` or `Sprite` | Level 2, left end of the upper girder (tile 69.5, height 12): run and jump against it. Rays show one shape from 188 to 192 and the next above | Approved, done in `c32bd79d` |
| 17 | Reading back the speed a script has just set | `.velocity` is the old one until the next physics step. When a frame is shorter than a step, a jump is lost: the next frame reads 0 and sets it again | 30 steps a second and frames of 17 ms: two of three jumps lost. At the game's 240 steps it takes more than 240 frames a second | Approved, done in `c32bd79d` |
| 18 | Escape opens the pause | The same press also closes it: `ui_cancel` is Escape too, and reaches the panel just opened. `P` and Start work | Escape and `P` sent to level 1 | Approved, done in `ecdbb6ad` |
| 19 | A log without warnings | "tilemap: cell 32 x 32 does not divide the scene cell 16" for every map while its tileset is still loading | Opening any level in the editor | Approved, done in `5ca23133` |
| 20 | A picture of the map prefabs in the Assets panel | The thumbnail shows two flat colors: a prefab is drawn in an empty scene of its own, which is seen from above and has cells of 32, whatever the project's scenes use. It also logs "cell 16 x 16 does not divide the scene cell 32" | `meadow.prefab.thumbnail.png`, and the log after a build | Approved, done in `42c93ed8` |
| 21 | The whole screen of a phone | With `video.fit` `expand` a wider screen shows more of the level, but a script could not ask how much: *Follow* stopped the camera too late, and the picture showed what lies past the end of the level | The left end of level 1 on a screen of 874 x 393 | Approved, done: `genie.camera.view_size` |
| 22 | An ordinary button under a second finger | Only the first finger was the pointer: while the stick was held, the HUD's pause button did nothing | The third finger in `tests/play.py ... touch` | Approved, done: the next finger is the pointer |
| 23 | A hero that walks over planks and grates and jumps past them | A one-way platform also pushed **sideways** with its thin ends, and the seam between a block and a plank in line with it stopped who walked on. The hero stood still in the middle of a walkway, and a jump beside a plank rose 1.3 tiles instead of 4.2 | The user, on a phone; level 2, the walkway at tile 49, height 13 | Approved, done |
| 24 | Gravity after a pause without it | Setting *Gravity Scale* does not wake a body that fell asleep: the hero that comes back stands 1 unit above the ground until it moves | `hero.py`, `come_back()`; the height read while it stands | Approved, done |
| 25 | Scenery from Tiled that is only a picture | A layer with `thickness` 0 is "only pictures" in `docs/importing.md`, but its tiles collide. *Collision* has to be turned off in each scene, three times in ten scenes | The imported prefabs | Approved, done: `thickness` 0 is not solid; the layer property `collision` decides otherwise |
| 26 | A script that looks for ground, walls and edges in a level with depth rows | A cast met every depth row unless it named one with `level`, though the caster's body only touches its own | The user's doubt about the double jump; the old version scanned: 391 places in level 1 and 402 in level 2 where only scenery behind counted as ground | Approved, done: a cast with `ignore` stays in that object's row; `all_levels=True` for every one |
| 27 | Far scenery that is pale and solid | A *Color* multiplies: it darkens, or makes see-through. Nothing mixes a layer with a color | The first parallax layers of this game; the user's remark | The user's idea, done: *Haze* of a layer, a color with a strength |
| 28 | A pause that stops the game at once | Physics simulates at most 1/12 second a frame and keeps the rest for later frames, without a limit. After slow frames the game runs too fast until it has caught up, also while it is paused: the hero ran on for up to 1.7 tiles behind the pause panel | `tests/play.py touch` on a busy computer; `physics_manager::step_scene()`, whose comment promises to drop the rest | Approved, done: what is over the limit is dropped |
| 29 | Sound in the browser | The sound was mixed on the thread that draws: each frame over 46 ms made a hole in it, heard as cracking | 21 holes in 8 seconds with a busy page; `tests/wasm/audio_test.cjs` | Done: a thread mixes, the browser's audio thread plays |
| 30 | One source for several sounds | `play()` after assigning another sound repeated the old one while that still played | `test_audio_manager.cpp` | Done: it switches |
| 31 | Effects that overlap | A source plays one sound, so a coin cut off the jump; menu sounds could overlap, but scripts could not use that | `sound.py` | Done: `genie.audio.play_sound()` |

## After shapes and particle areas (spec/73, spec/74)

- **Did:** `saw.py` only hurts; a *Path Follower* in `saw.prefab` moves it, with *Playing* off, so the levels' saws stand
  still as before, and on in the gallery. `dust` and `confetti` are one-shot emitters with *Destroy When Done*, without
  `effect.py`, which the sprites `ring`, `sparkle` and `coin_pop` keep.
- **Found:** nobody had seen the goal's confetti. An emitter lost particles more than 1000 units from the
  scene's origin, and the goals stand at x 1970. The engine has no such limit any more unless *Bounds* is set.
- **By hand:** select the saw, turn *Playing* on and drag the end of its line.
- **Check:** `tests/play.py` with every part; both effects and the saw's path looked at in the Scene view.

## A jump that got lost

- **Found:** the touch test failed about once in four runs: the hero ran, but did not jump.
- **Why:** `hero.py` counted the time since the press *before* it compared it with *Early Jump* (0.1 s). One frame
  longer than that, and a fresh press was already too old.
- **Did:** count after comparing, so every press gets its chance once.
- **Check:** 50 runs, five at a time so that frames are slow: no jump lost. They showed gap 28 instead.
- **Learned:** ask first, then add `dt`, in every timer that a button starts.

## A loading screen

So that no scene shows itself half loaded, the engine now waits until all of it is there, and shows the scene named by
the setting `loading.scene` meanwhile ([docs](../../../docs/loading.md#the-projects-loading-screen)).

By hand: *New Scene* `loading` with one layer `Screen`. In it a Camera with *Orthographic Size* 120 and a dark blue as its *Background
Color*, and a Text `Loading` with *Font* `fonts/GenieSpritePx.ttf` and *Font Size* 10. Save it as `scenes/loading.scene`, and add
`"loading": {"scene": "scenes/loading.scene"}` to `"settings"` in `genie.project`. No script: a load takes a second or two.

## Ideas for the tutorial

- Change the *Camera Distance* of the layer *Far* while the camera moves: the best first picture.
- Change one tile in the kit's image and watch every level change.
- Set the hero's *Gravity Scale* to 20 and 120: why platformers fall faster than stones.
