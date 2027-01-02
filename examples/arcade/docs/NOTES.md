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

## Step 1: project, input, four heroes

- **Goal:** four people move four heroes, each with their own device.
- **Did:** `genie --new_project=examples/arcade`; in `genie.project` the input map, 16 units a meter and the collision layers.
  `input/arcade.json` has one map, *Player*; its keyboard bindings have the scheme `left` or `right`, *Pause* has none.
  - *Art:* `Character1.png` to `Character3.png`, whole, in `art/craftpix/`; a `.meta` for each with the importer `sheet`,
    *frame* 32 x 32, *pivot* 16, 21 and a name for each of the 15 rows.
  - *Scene* `heroes`: a Camera with *Orthographic Size* 120, an *Ambient* light, an empty object with the script `choose.py`.
  - *Prefab* `hero`: Animated Sprite `textures/knight.atlas#knight`, Sprite, Rigidbody (`Dynamic`, `Circle`, radius 5, *Fixed
    Rotation*, friction 0, *Gravity Scale* 0), the script `hero.py`.
- **Why:** `choose.py` calls `allow_joining('Player/Throw', 4)` and makes a hero for each `player_joined`. `hero.py` asks for
  `action_value2d('Move', self.player)`: one script for all.
- **Check:** ![](images/02_four_heroes.png) Two gamepads and both halves of the keyboard.
- **Learned:**
  - An Animated Sprite only chooses the picture. Without a **Sprite** beside it nothing is drawn, and nothing is said.
  - The kit's rows are *down, up, side*, not *down, side, up*. The knight walking up looked sideways; the kit's named strips gave the answer.
  - Heroes pushed each other. The test found it: hero 3 walked and hero 2 moved. *Collides With* of the hero lists everything but
    *Hero*. Shots need two layers, *HeroShot* and *MonsterShot*, as each hits only the other side.
  - Two keys at once give (1, 1), so the script shortens the direction to length 1.
  - Opening a fresh copy logged an error for each atlas that was never imported (gap 12, closed since).
- **Try:** a fifth gamepad: nobody joins. Another number in `allow_joining`.

## Step 2: art

- **Goal:** everything we will see, on one page, before a level is built.
- **Did:**
  - *Figures and strips:* the kit's sheets, whole, in `art/craftpix/`; a `.meta` with the importer `sheet` for each frame size.
  - *Tiles, furniture, interface:* whole sheets in `assets/textures/<atlas>/`; the atlas's `.meta` names the `pieces` to cut.
  - *Ours:* `python tools/make_art.py` draws the barbarian, the faces of walls with their relief, buildings and pickups.
  - *Shader* `strain`: *Hue*, *Saturation*, *Flash*.
  - *Scene* `art`: 219 objects in groups. Floor and room are one Tilemap: blocks *Cube*, *Cylinder*, *Wedge low* and *Wedge high*
    with color 0, painted face by face.
- **Why:** mistakes of size and brightness show only beside each other. New art goes on this page first.
- **Check:** ![](images/03_art.png) The same room with *Ambient* 0.12, two torches and a hero's light: ![](images/04_art_in_the_dark.png)
- **Learned:**
  - A Sprite stands on the middle of its picture until *Pivot Source* is `Image`. At size 1 that is 5 pixels and nobody saw it; the
    King, three times as large, sank into the floor. The pivot itself was wrong too: the feet end at row 21, not 24.
  - Hue needs color. The gray rat turned green and pink; a tint, which spoils the goblins, is right for the rat.
  - The first platform floor had a light edge on every stone and was the brightest thing in the picture. One slab a tile, no edges.
  - A tile painted as a *ramp* has nothing under it: from the side one looks into black. Wedge blocks have sides.
  - Two images of one atlas cannot share a name, and a sheet counts: `logo.png` with a piece `logo` is refused.
- **Try:** *Intensity* of the light *Ambient* from 1 to 0.1. Another *Hue* on a goblin.

## Step 3: the dark room

- **Goal:** light, sight, memory, torches and a platform in one level, walked by the four heroes of step 1.
- **Did:**
  - *Plan:* `art/levels/dark_room.txt`, one character a cell. `python tools/paint_level.py dark_room` paints it into a new scene
    through the running editor: blocks, their faces, torches, monsters, camera, start.
  - *By hand it is:* Create > Tilemap, *Tileset* `dungeon`, Add Component > *Vision Map*. In the Tiles panel cubes and cylinders with
    color 0, two levels high (`H`) around the platform; then a tile on each face. Camera: *Perspective* 0.15, *HDR*, *Tonemapper*
    `ACES`, *Post Effects* `fog_of_war`.
  - *Prefab* `hero`: Add Component > *Floor Agent* and *Vision* (*Requires Light*); a child `Lamp` with the Light. Tag `hero`.
  - *Prefab* `torch`: children `Holder`, `Flame` (*Emissive* 1) and `Glow` with the Light; a Trigger and `torch.py`: it flickers, and with *Lit*
    off it stays cold until a hero touches it.
  - *Prefab* `monster`: a stand-in for step 4, with a *Sight Target*.
  - *Tileset:* `"occluder": "Full"` for the tiles of walls, columns and platforms.
  - *Scripts* `torch.py`, `party_camera.py`. `choose.py` lets heroes appear around its own object.
- **Why:** if this is not fun to walk through, or too slow, nothing built on it helps.
- **Check:** The next room before a hero has seen it, from inside, and after he left. Its monsters are only in the second picture.
  ![](images/05_three_states.png) On the platform: ![](images/06_on_the_platform.png) Four lights: ![](images/07_four_heroes.png)
  `tests/play.py ... dark` walks this way and measures the three states.
- **Learned:**
  - **Blocks with color 0 let light and sight through** until a tile on one of their sides has the property `occluder`. Colored blocks
    stop both by themselves. It was hard to see, as the next room was dark anyway. The test found it: the room nobody had seen was not
    black.
  - **A light belongs where it glows, not at the feet.** *Floor Pivot* points from there *down* to the floor. Our first light sat at the
    feet with 24 below: the hero was lit from one and a half cells before him, and torches on the wall shone from inside the platform. Now it is a
    child above the feet.
  - **No light is brighter than 1.** The hero's had *Intensity* 2.2 and *Inner Radius* 36, and you saw that heroes are almost white:
    what is close to the lamp gets more than its own color. Now *Intensity* 0.9, and a larger *Inner Radius* (64) keeps the room as
    readable. To do it by hand: open the prefab `hero`, select `Lamp`, *Inner Radius* 64, *Outer Radius* 144, *Intensity* 0.9.
  - **A low lamp makes a bright spot.** It is much closer to the floor below it than to the rest. At 46 above the feet the light is
    even: *Position* y -46 and *Floor Pivot* y 48, so that its floor point stays at the feet. Torches: 32 above, pivot 36.
  - **Lights add up.** Four lamps of 1 in one place are a light of 4. Heroes who stand together share one: `shine()` in `hero.py`
    divides *Intensity* by the lamps that overlap. Alone again, each has the whole light.
  - Monsters below a hero see his light from behind and show their dark side. *Receive Shadows* stays on; the engine lights them
    dimly (gap 14).
  - Scenes painted from a plan are quick to change, but painting again replaces what was done by hand.
- **Try:** *Requires Light* off on the hero. *Memory Light* of the fog at 0. A wall `H` of the platform room as `#`: from above he looks
  over it.

## Step 4: the fight

- **Goal:** throw in eight directions, kill goblins, destroy the hut they come from, be hurt and fall.
- **Did:**
  - *Scripts:* `data.py` holds all numbers of the GDD. `hero.py` throws and has health, `shot.py` flies, `monster.py` hunts,
    `building.py` sends out monsters, `level.py` prepares the paths, `hud.py` writes the health.
  - *Prefabs* `shot` and `fireball`: Create > Empty, Rigidbody `Dynamic`, `Circle` 2, *Layer* `HeroShot`, *Collides With*
    `Default, Monster, Building`, Floor Agent, `shot.py`; a child `Picture`, 8 above the floor. The fireball has a Light too.
  - *Prefab* `monster`: the body becomes `Dynamic`; Floor Agent, `monster.py`, tags `monster, target`, *Shader* `strain`.
  - *Prefab* `building`: Sprite, Rigidbody `Kinematic` box 30 x 28 on the layer `Building`, Occluder *Footprint*, Nav Blocking,
    `building.py`, tags `building, target`.
  - *Prefab* `level_ui`: Canvas 640 x 360 and a Text for each player, *Lit* off, on a layer with *Screen Space* and *After
    Post-Processing*.
  - *Scene:* *Nav Grid Cell Size* 8, *Nav Agent Radius* 5. `art/levels/fight.txt` has two huts (`2`) and a platform.
  - *Stairs:* you saw that the picture of stairs looks flat between blocks. Now they are blocks: Tiles panel, **Blocks**, *Stairs*
    turned so that they fall to the east, one column each on the levels -1, -2, -3, cubes around them, and no floor tile over the hole.
- **Why:** this is the game. All later monsters and weapons are other numbers.
- **Check:** ![](images/08_fight.png) The stairs, before and on them: ![](images/09_stairs.png)
  `tests/play.py` `fight`, `hunt` and `stairs`.
- **Learned:**
  - **The docs say that the ground is drawn over floors below 0.** Leave the floor tiles away and one looks into the hole, and a Floor
    Agent walks down the steps.
  - A Floor Agent that went down the shaft to -16 could not walk back up. Taking the stairs ends the level, so we did not look further.
  - To flash, set one value: `sprite.shader_params.flash = [1.0]`. The whole set cannot be replaced from a script, and the value must be
    in the prefab first.
  - `instantiate(at=...)` takes two numbers only. On a platform, set the height right after: `pose.set_position(x, y, z)`.
  - A monster that keeps walking when it is near pushes the hero through the room. Now it stands to hit.
  - The points of a path can be counted and indexed but not used in `for p in points`.
  - A Text on a screen layer is black without a light: *Lit* off.
  - The press that joins would also throw. A hero throws only after the button was up once.
- **Try:** *Every* of a hut at 0.5. *Time Between Throws* at 0.1. In `data.py` a goblin with speed 6.

## A loading screen

Closes gap 20. So that no scene starts half loaded, the engine now waits until all of it is there, and shows the scene
named by the setting `loading.scene` meanwhile ([docs](../../../docs/loading.md#the-projects-loading-screen)).

By hand: *New Scene* `loading` with one layer `Screen`. In it a Camera with *Orthographic Size* 120 and black as its *Background
Color*, and a Text `LOADING` with *Font* `fonts/tiny.otf` and *Font Size* 16. Save it as `scenes/loading.scene`, and add
`"loading": {"scene": "scenes/loading.scene"}` to `"settings"` in `genie.project`. No script: a load takes a second or two.

## Step 5: the party

- **Goal:** four heroes are one party: one picture, shared keys, doors, the stairs, and a way back for who falls.
- **Did:**
  - *Scripts:* `run.py` has no class. It remembers who plays, as what, and with how much health, because values of a module outlive
    a scene. `level.py` has the keys and knows when the level is over. `door.py`, `pickup.py`, `stairs.py` tell it what happens.
  - *Prefab* `door`, by hand: Create > Empty; Sprite *Image* `textures/door.atlas#door`; Animated Sprite *Animation* `open`, *Frame Rate*
    10, *Loop* and *Playing* off; Rigidbody `Kinematic`, `Box` 16 x 8; Occluder *Source* `Footprint`, 16 x 6; Nav Blocking `Box` 16 x 16;
    `door.py`; tag `door`. Drag it to `prefabs`. The same for `door_wide`, `door_side` and `door_wide_side` with their own atlas
    and sizes: a picture that is seen from the side has another body too. The position is the middle of its cells.
  - *Prefab* `key`: Trigger `Circle` 7, *Collides With* `Hero`; Sight Target with *Hide When Unseen*; `pickup.py`; a child `Picture` with
    *Emissive* 0.25, which the script moves up and down by a pixel.
  - *Prefab* `stairs`: Trigger `Box` 10 x 32 on the first steps, `stairs.py`, and a child `Glow` with the pale Light.
  - *Prefab* `hero`: a child `Ring`, *Image* `textures/things.atlas#ring`, *Ground Orientation* `Flat`. Its color is the player's.
  - *Prefab* `level_ui`: Texts `Keys` and `Message`, and `KeyIcon`, a Sprite with *Emissive* 1: in a dungeon a picture of the UI is
    as dark as the rest without it.
  - *Scenes* `party` and `below` from `art/levels/`; new characters for keys and doors are in `tools/paint_level.py`. The *Next Level*
    of the object `Level` is where the stairs lead.
- **Why:** this is what makes it a game for four and not four games.
- **Check:** a door opens, and the next room is there: ![](images/10_door.png)
  Who falls leaves a gravestone: ![](images/11_gravestone.png)
  `tests/play.py` `party` (doors, picture, joining late), `below` (falling, stairs, coming back) and `hunt` (game over).
- **Learned:**
  - **One picture is a rope.** `hold()` in `party_camera.py` stops a hero who would go farther from another than the picture is
    wide. Nobody is pulled. Our test ran into it three times before we believed it: who stays behind stops all others.
  - **Who made an object and who tells it what it is must come before its first tick.** A hero who joined ran one tick without knowing
    what he is, and his script stopped. Step 4 had hidden this with a hero who first became a knight. The engine now does it in order
    (billiards gap 22).
  - **Heroes who were hit stayed white,** since step 4. `-0.01 % 0.2` is 0.19 in Python, so the last moment of the flicker began again
    and never ended. Some of the "almost white" heroes you saw were this, not the light.
  - A door that opens lets monsters out as well: the hut behind it starts when a hero is near.
  - An animated object that should become a still picture: set *Animation* to nothing, then the Sprite shows its own *Image*.
  - `color` from a script needs four numbers.
  - Somebody who joins late appears beside a hero, if the party has left the start, on the side where no wall is.
  - A scene loaded over another one from a script keeps the name of the first. MCP then shows the old name.
  - Without a living hero there is no light: when the last one is down the stairs, the level turns into a memory by itself.
- **Try:** `EDGE` in `party_camera.py` at -100, and walk apart. A door without its Occluder. `BACK` in `run.py` at 1.

## Step 6: all monsters

- **Goal:** four kinds of monsters in six strains, a building for each kind, and 80 monsters at once.
- **Did:**
  - *Scripts:* `data.py` has the tables `MONSTERS`, `STRAINS` and `BUILDINGS`. `monster.py` and `building.py` have the parameters *Kind* and
    *Strain* and take size, color, health and speed from there. No new prefab for a new monster.
  - *Prefab* `ember`, by hand: Create > Light; *Light Type* `Point`, *Color* orange (1, 0.42, 0.13), *Intensity* 0.9, *Range* 56, *Inner Range*
    12, *Occlusion* on. Drag it to `prefabs`. The scripts make it a child of what burns.
  - *Prefab* `spell`: drag `fireball` into the scene, *Unpack Prefab*, Rigidbody *Collision Layer* `MonsterShot`, *Collides With*
    `Default,Hero,Building`; in the Script slot *Hits* `hero`, *Speed* 8. Drag it to `prefabs`.
  - *Prefab* `king`: the same with `monster`; *Kind* and *Strain* `king`, and a child `Crown` with the Sprite `textures/things.atlas#crown` at
    Z 22 and *Scale* 0.7: it grows with him.
  - *Prefab* `hero`: Rigidbody *Density* 1000.
  - *Scenes* `strains` and `horde` from `art/levels/`. A line `12,5 giant` below a plan gives who stands in that cell a strain.
    In `horde` the Script of `Level` has *Nobody Is Hurt* on, and the buildings have *Every* 1 and *Limit* 20.
- **Why:** variety from numbers. One prefab, one script, one shader: 20 monsters that look different, and the King.
- **Check:** every row a kind, every column a strain: ![](images/12_strains.png)
  Eighty at once around two heroes: ![](images/13_horde.png)
  `tests/play.py` `strains` and `horde`.
- **Measured** in `horde` with 80 monsters and two heroes, here without a graphics card: all scripts 2.4 ms a step, physics 0.3 ms,
  no path had to wait. At 60 steps a second a step may take 16.7 ms. Flow fields (gap 11) are not needed. Drawing took most of
  the time, 15 frames a second; that says nothing about a real graphics card.
- **Learned:**
  - **Buildings need their door free.** At first 13 goblins were born on the same spot and stood in each other forever. Also, the
    children of a building that looks far must look as far, or they fall asleep at its door.
  - **A crowd carries the heroes away.** At *Density* 1 it took them to the other end of the level, at 30 five cells in half a minute,
    at 1000 only 0.2.
  - **A passing test can be wrong.** Before, we made standing heroes `Kinematic`. The test "is not pushed away" passed, but these heroes
    walked through walls and out of the map (gap 23). Only the measurement, with a hero at x = -50, showed it. The test now also
    walks a hero against a wall.
  - Script parameters set over MCP while the game runs do not reach a script that has started: they are read when it is made.
  - Ways of one cell are closed for monsters; see section 6 of the TDD.
  - A building tinted by turning its hue has another color than its monsters, as brown is not green. Buildings use *Color*, like
    the gray rat.
  - Two strings beside each other are not joined in our Python: `'a' 'b'` is a syntax error.
- **Try:** another row in `STRAINS`; `MOST` at 200; *Density* of the hero at 1.

## Step 7, first part: points and the torch

- **Goal:** your change of the rules. Points lie on the floor and have to be fetched; the party has one torch, and when it
  dies the run is over.
- **Did:**
  - *Scripts:* `pickup.py` got `drop()`, which makes a thing and tells it what it is, what it is worth and how long it stays. `monster.py` and
    `building.py` call it when they fall. `run.py` has the torch, in seconds, and `light()`: how much of light and view is left. `level.py` burns
    it, `hero.py` multiplies the *Range* of its Light and of its Vision with `light()`. The numbers are in `data.py`: `TORCH`, `GOES`, `DROPS_FOOD`.
  - *Art:* a torch to pick up, `spare-torch` in the atlas `things`, drawn by `tools/make_art.py`.
  - *Prefab* `pickup`, by hand: drag `key` into the scene, *Unpack Prefab*, in the Script slot *Kind* `coins`, drag it to `prefabs`.
  - *Prefab* `level_ui`: Texts `Points1` to `Points4`, white, 90 x 16, *Offset Min* Y 24, each at the X of the name above it; `Time` and the
    Sprite `TorchIcon` (*Emissive* 1) below the keys, anchored at the upper right.
  - *Scene* `torch` from `art/levels/torch.txt`: the Script of `Level` has *Torch At Start* 45. In the scenes to try something, `dark_room`, `fight`,
    `strains` and `horde`, *Torch Burns* is off.
- **Why:** before, one could win points from a safe corner. Now the points lie where the monsters come from. And the clock is no number
  in a corner: it gets dark.
- **Check:** a hut leaves a treasure and a torch, its goblins coins: ![](images/14_drops.png)
  Seven seconds left: ![](images/15_dying_torch.png)
  `tests/play.py` `torch`, from the first coin to the new run.
- **Learned:**
  - **Time must not come from monsters.** They never stop coming, so a party could stand before a hut and live forever. Buildings
    are counted, and so are their torches.
  - **Light and view must shrink together.** A viewer with *Requires Light* sees all that is lit, so with only a smaller lamp the
    places near wall torches would stay in sight from far away.
  - **Look at a test that fails once in fifteen.** A heavy hero (step 6) can squeeze a goblin into a corner until both stand on the same spot.
    His sword began 6 pixels before him, in the wall, and never hit it. Now it begins where he stands.
  - One prefab for all pickups is enough: they differ in a picture and in what the hero does with them.
- **Try:** `least` in `TORCH` at 0.1; `GOES` at 3.

## Step 7, second part: what lies, breaks, opens and stings

- **Goal:** potions, powers, chests, crates, spikes, levers and gates: all a level is made of.
- **Did:**
  - *Scripts:* `data.py` has the numbers (`POWERS`, `POTIONS`, `SPIKES` ...) and `hero()`, which adds a hero's powers to his kind. `run.py` keeps potions and
    powers from level to level. `hero.py` decides what he has a use for, `pickup.py` only offers itself. New: `crate.py`, `chest.py`, `spikes.py`, `lever.py`, `gate.py`.
  - *Art:* the kit has no gate of bars, so `tools/make_art.py` draws `gate_color.png`: four stages, from the front and from the side. The broken pot is the kit's: piece `shards`
    in `things.meta`.
  - *Prefabs.* By hand, for each: *Object > Create Empty*, *Add Component*, the values, drag it to `prefabs`.

    | Prefab | Sprite, *Image* | Body | Else |
    |---|---|---|---|
    | `crate` | `things.atlas#crate` | Rigidbody `Kinematic`, Box 13 x 9, *Offset* 0, -4, *Collision Layer* `Building` | Nav Blocking 14 x 14; *Tags* `target` |
    | `chest` | `chests.atlas#chest` | Rigidbody `Static`, Box 14 x 9, *Offset* 0, -4 | Animated Sprite, *Animation* `open`, *Loop* and *Playing* off |
    | `spikes` | `spikes.atlas#spikes`, *Ground Orientation* `Flat` | Trigger, Box 14 x 14, *Collides With* `Hero, Monster` | Animated Sprite, no *Animation*, *Frame Rate* 24 |
    | `lever` | `lever.atlas#lever` | Trigger, Circle, *Radius* 9, *Collides With* `Hero` | Animated Sprite, *Animation* `pull`, *Loop* and *Playing* off |
    | `gate` | `things.atlas#gate-1` | Rigidbody `Kinematic`, Box 32 x 8 | Nav Blocking 32 x 16; no Occluder |
    | `gate_side` | five children `Bar1` to `Bar5`, 6.5 apart from y -12: `things.atlas#gate-bar-1` | Rigidbody `Kinematic`, Box 8 x 32 | Nav Blocking 16 x 32; no Occluder; *Floor Pivot* 0, 15 |

    All but the spikes have *Pivot Source* `Image` and *Cast Shadows*. In `pickup`, the Trigger also *Collides With* `HeroShot`: a weapon destroys food.
  - *Prefab* `level_ui`: nine small Sprites for each player, `Icon11` to `Icon49`, 16 x 16, *Offset Min* Y 42.
  - *Scene* `traps` from `art/levels/traps.txt`. `tools/paint_level.py` learned the new signs; a line below the plan says what a chest holds and which gate a lever opens.
- **Why:** a hero answers whether he has a use for a thing, and the thing stays if not. So nobody wastes the food that a friend needs.
- **Check:** his powers stand below his name; three things are left: ![](images/16_powers.png)
  The star shines, the spikes kill who followed: ![](images/17_spikes.png)
  A blue potion lights the room: ![](images/18_potion.png)
  A goblin behind bars: ![](images/19_gate.png)
  `tests/play.py` `traps` does all of it in turn.
- **Learned:**
  - **A star needs no new picture.** The shader that colors the strains turns the hero's hue around and around.
  - **A flash is light.** The potion raises the hero's own lamp for a moment: walls, shadows and sight all follow by themselves.
  - Spikes hurt once each time they come out, not in every frame; who steps on them while they are out is hurt at once.
  - The scripts' Python has no `dict(other)`: `other.copy()`.
  - What falls out of a chest at a hero's feet did not notice him: gap 24, closed since.
  - **One upright picture cannot follow a wall that runs away from the viewer.** The first `gate_side` was one: away from the middle of the screen the wall
    slants, and the gate stood straight beside it. Now it is five single bars, and each stands where the perspective puts its foot.
  - **An object and its children are sorted as one, at the root.** The nearest bar was drawn over the wall in front of it, until the gate's *Floor Pivot* lay at its near end.
  - The side doors have the same flaw. They are boards and not bars, so the trick does not help them: gap 25, closed in the next part.
- **Try:** `late` of every second row of spikes at 2; `most` of the quiver at 9.

## Step 7, third part: doors that follow their wall

- **Goal:** a door in a wall from north to south runs along the wall, wherever it is on the screen.
- **Did:**
  - *Engine:* sprites have a *Ground Depth* ([perspective](../../../docs/perspective.md)). We first wanted to build the doors of blocks; you had the
    simpler idea, a picture drawn as a trapezoid.
  - *Art:* the two pictures were drawn for a wall lower than ours. In `door-side.meta` and `door-wide-side.meta` the pivot lies now at 24 and 32
    pixels from the top, half the door's length and the wall's 16: so the top of the door is as high as the wall. It is the importer's
    option [`pivot`](../../../docs/importing.md), and the door is imported anew by itself.
  - *Prefabs* `door_side` and `door_wide_side`: open the prefab, Inspector, Sprite, *Ground*, *Ground Depth* 16 and 32, save.
- **Why:** only these two. In a door from west to east all lines along the wall stay level, so it needs nothing.
- **Check:** two cells of the left outer wall taken out, with a door in the gap. Left as it was, right as it is: ![](images/21_side_door.png)
- **Learned:**
  - The *Floor Pivot* stays in the middle of the door, where its body and its *Occluder* are.
  - What falls out of a chest at a hero's feet is his at once (gap 24): the test no longer has to walk away and back.
  - A test that plays must not count on luck. `traps` failed now and then: he slid past the edge of a chest, or a goblin had left food and he was
    whole before he came to the potion. Now he takes his place in front of the chest, and steps on the spikes first.
  - **A picture has no side.** One sees the door's top and its near end. Only blocks would show the boards between them.
- **Try:** *Ground Depth* 0, and walk to the far side of the room.

## Step 8: levels 1 to 3, title and result

- **Goal:** a first version one can play from the cellar to the stairs of the third level.
- **Did:**
  - *Plans* `art/levels/level_1.txt` to `level_3.txt`, one sign a cell. Each level shows its new thing alone first: rats in a narrow way, then
    a burrow; a few goblins, then two huts; a ramp, then a pit one drops into and leaves by another ramp. `tools/paint_level.py level_1`
    makes the scene of each. By hand you paint the same with the *Tilemap* panel, as in step 3, and drag the prefabs in.
  - *Checked before painting:* `tests/check_levels.py` walks through the plans, with every order of keys and doors.
  - *Things on a platform:* drop the prefab `pickup` there and set its *Position* Z to 16.
  - *Level:* Hierarchy, `Level`, Inspector, Script: *Title* `1 - THE CELLAR`, *Next Level* `scenes/level_2.scene`, *Torch For Finishing* 60.
    An empty *Next Level* ends the run: YOU DID IT.
  - *Prefab* `level_ui`, all with *Create > UI > Image* and *Text*:
    - `Result`: image `textures/ui.atlas#window`, *Draw Mode* `Sliced`, *Color* 0.36, 0.38, 0.5, *Emissive* 1, 340 x 210 in the middle, *Visible* off.
      In it four lines `ResultHero1`, `ResultHere1`, `ResultAll1` and so on, and `ResultTorch`.
    - `Title`: a Text, size 32, in the middle, *Visible* off.
    - `Bar1` to `Bar4`: *UI Progress Bar*, *Max* 100, with the children `Fill` in the player's color and `Lost` in white as *Delayed Fill*.
    - `Curtain`: black, stretched over the whole canvas.
  - *Project Settings*, *Startup Scene*: `scenes/level_1.scene` (the menu since step 9).
- **Why:** who stood on the stairs pressed *Throw* a moment ago. So the result listens only after a second, and only once all have let go.
- **Check:** `tests/play.py` with `level_1`, `level_2` and `level_3`, each on both renderers:
  ![](images/22_the_balcony.png) ![](images/23_result.png)
- **Learned:**
  - **The plan check earned its place at once.** It found a treasure room without a way in, and torches that hung in a doorway.
  - **The bars and the curtain were not seen** (gap 26). They were in the prefab as they should be, and showed once the engine drew them;
    then the number behind the name could go.
  - **Level 3 was too hard.** A strong hut stood in the pit, where one should learn to drop and climb in peace. It guards the second key now.
  - A hero who only runs is through a level in half a minute, and the torch gains a minute. How much time a level should give, a real party must tell.
- **Try:** a second key in level 1 and no door for it; then run the check.

## Step 9: menus, hero selection, scores, saving

- **Goal:** from the title to a run and back to the title, with gamepads only; nothing is lost when one stops.
- **Did:**
  - *Plan* `art/levels/menu.txt`, painted like a level: the hall behind the title. The four heroes in it are Sprites with *Animated Sprite*, a
    Light as child, and the script `stroll.py`: *Speed* 30, or below 0 to the left.
  - *Prefab* `button`: *Create > UI > Button*; *Image* `textures/ui.atlas#button-blue`, *Draw Mode* `Sliced`; *Hover* and *Selected Image*
    `button-orange`, *Pressed Image* `button-down-orange`, *Disabled Image* `button-gray`; script `button.py`. It publishes `clicked_` and
    its name, so one script serves all buttons.
  - *Scene* `menu`: on the layer `UI` a `Canvas` with `main_menu.py`, and four objects with *UI Panel*: `TitlePanel` (*Open On Start* on,
    *Close On Back* off), `HeroesPanel`, `ScoresPanel` and `SettingsPanel`, these with *Modal* on, *Transition* `Fade`, 0.12 seconds.
  - *Prefab* `player_panel`, four times in `HeroesPanel`: picture, name, four *UI Progress Bar* with *Max* 1, and a hint. `heroes.py` fills it.
  - *Prefab* `settings_panel`, in the menu and in every level: three *UI Slider* and a *UI Toggle*. *Value Binding* `{{settings:audio.music_volume}}`,
    `{{settings:audio.sfx_volume}}` and `{{settings:game.brightness}}`, *Is On Binding* `{{settings:video.fullscreen}}`. The engine keeps them all
    and applies its own; `brightness.py` gives the last one to the *Exposure* of the camera.
  - *Prefab* `level_ui`: `PausePanel` with *Pause Game* on, `SettingsPanel`, `game_menu.py` beside `hud.py`, and `result.py` on `Result`.
  - *Project Settings*, *Startup Scene*: `scenes/menu.scene`.
- **Why:**
  - **Who chooses is asked by *Move* and *Throw*, not by buttons.** The focus of the UI is one for all; here four choose at once.
  - **The run is saved as it is at the beginning of a level.** So *Main Menu* in the pause loses the level, not the run. *Give Up* ends it.
  - To continue, each joins again: who joins first gets the hero of player 1. Who does not join is not in the party, and his hero is given up.
  - Hero selection is a panel of `menu.scene`, not a scene of its own: nothing to load between title and choice.
- **Check:** `tests/play.py menu`, and `level_3` for the letters and the table of scores, both on both renderers.
  The first also unplugs gamepads: a player's own pauses the game and the torch, one that nobody uses does not.
  ![](images/24_title.png) ![](images/25_heroes.png) ![](images/26_pause.png) ![](images/27_name.png)
- **Learned:**
  - **A focus nobody sees.** A panel gives its first button the focus, but shows it only after the first key or stick. With a gamepad
    one does not know what A will do. `genie.ui.focus(button)` after opening shows it at once.
  - **Up from the first button does not lead to the last.** The test tried it to reach `MainMenu`, and waited in vain.
  - The font has no `%`: *Value Format* `percent` showed a question mark. The sliders do without a number.
  - **A level for trying must not touch the real run.** Its end would have deleted the saved one; only levels with a *Title* count now.
  - Saved dictionaries get text as keys: player 1 comes back as `'1'`.
- **Try:** a fifth button in the title, `Credits`, with a panel of its own.

## Step 10: sounds and music

- **Goal:** everything that matters is heard: the dungeon, the fight, what one finds, and the last seconds of the torch.
- **Did:**
  - *Files:* `tools/make_audio.py` computes 38 sounds and 4 pieces of music, all with the echo of the same stone room. Each gets a `.meta` that copies it.
  - *Camera* of every scene: *Add Component > Audio Listener*. The tool `paint_level.py` does it for new levels.
  - *Prefabs* of doors, gates, lever, chest and crate: *Audio Source*, *Sound* dragged from the Assets panel, *Attenuation Model* `Linear`,
    *Min Distance* 120, *Max Distance* 340. Their scripts say `self.object.audio.play()`. A crate that is a pot sets its *Sound* once, at the start.
  - *Prefab* `torch`: `fire.ogg`, *Loop* on, 40 to 260, *Volume* 0.5. Each begins at another moment, or all sound like one.
  - *Prefab* `button`: *Hover Sound* and *Press Sound*; the same in `settings_panel`.
  - *Script* `music.py` on `level_ui` and on the menu's `Canvas`, there with *Music* `title`.
  - *Script* `sounds.py`, a module for what is over soon: `play_at(thing, name)` for the fight, heard from its place, and `play(name)` for the
    party, heard alike everywhere.
  - *Script* `party_sounds.py` on `level_ui`, with *Add Script*: it listens to the events the HUD already had. No other script knows of it.
- **Why:**
  - **Two ways to play.** A door has a component: one sees its sound and its distances in the Inspector. A weapon is gone when it hits, and its
    sound would be cut off with it; `genie.audio.play_sound_at()` needs no object (gap 29).
  - **One file, many pitches.** At first hits and voices had three files each. Now one does, and each time its *pitch* is up to a tenth higher or
    lower. The voice of a giant is the goblin's, deeper.
  - **Monsters are heard before they are seen:** who is awake mutters every 4 to 12 seconds, from its side.
  - The name of the music that plays is kept in `run.py`. So from level 1 to level 2 it goes on, and does not begin again.
- **Check:** we cannot hear, so we measured. ALSA, the sound system of Linux, can write to a program what it would send to the loudspeaker; then
  each file is searched in that recording, in all pitches. `tests/play.py` checks with `party` and `traps` that doors, crates, chests, levers and
  gates play, and in every game that no sound was missing.
- **Learned:**
  - **Equal sounds at the same moment add up.** Seven spikes that rise together were three times as loud as one, and cut off at the top. They are
    at *Volume* 0.15 now; and `sounds.py` plays the same sound at most once in 0.05 seconds, for a potion that hits ten goblins.
  - **The torches were too quiet to hear,** though every one was `playing`. Only the recording told.
  - Coins were twice as loud as the fight, and the fight together with the music too loud for a moment in level 1. So `play()` has *volume* 0.5
    and `play_at()` 0.7: what sounds together needs room.
- **Try:** another *Max Distance* for the torches, 130: a hall becomes silent between them.

## Step 11: levels 4 to 9 and the King

- **Goal:** the whole way down: six larger levels, each with something new, and an end worth reaching.
- **Did:**
  - *Plans* `art/levels/level_4.txt` to `level_9.txt`. `tools/paint_level.py` learned new signs for a second raised floor: `Q` for the platform,
    `}` and `{` for the ramps up to it, `W` for the walls around it. What stands on a platform is a word, such as `25,13 shrine`.
  - *Scene* of each level: *Tilemap > Color* 0.72, 1, 0.72 for the greenish stone of levels 4 to 6, and 1, 0.72, 1 for the violet of 7 to 9.
  - *Prefab* `torch_blue`: a `torch`, *Unpack Prefab*; child `Glow`, *Light > Color* 0.25, 0.69, 1; child `Flame`, *Sprite > Shader*
    `shaders/strain.shader` with *hue* 0.5, *saturation* 1; saved as a new prefab.
  - *Prefab* `king`: *Script > Holds* `key`. `monster.py` drops it where he falls.
  - *Music* in `tools/make_audio.py`: `halls`, `depths` and `king`. *Script > Music* on the `LevelUi` of each level names its own; `music.py`
    changes to `king` when he wakes.
  - Level 8 is a maze from a small program of ours, tried with one random number after the other until the plan check had nothing to say.

![Levels 4 to 9, lit and from above](images/28_levels.png)
![The Shrine: shamans shoot from the platform](images/29_shrine.png)
![The Well: two raised floors around the bottom](images/30_well.png)
![The King](images/31_king.png)

- **Why:**
  - **The color of the stone is one field.** The tiles are the same in all nine levels.
  - **A blue flame needs the shader.** A *Color* only multiplies, and orange times blue is nearly black. `strain.shader` turns the hue, as for
    the monsters.
  - **Nothing stops the King.** A hit stops every other monster for 0.2 seconds. Four heroes would have held him in place until he fell.
- **Check:** `tests/check_levels.py` knows the second floor: nobody looks from a platform over a wall into the next room, and a torch up there has
  a wall behind it. `tests/play.py level_4` to `level_9` walk the whole way, with the monsters taken away: with them each run was another one.
  `level_2` and `level_3` do so too: a hero who only walks and throws ahead lives through them most times, not always.
  The King is fought for real. The test player lost 0 to 60 health to him and won in 14 to 32 seconds.
- **Learned:**
  - **Look at who hits how hard before you place him.** A fire orc takes 15 health a blow even through two shields. Three of them in the first
    passage of level 8 ended every run there. Buildings near the start make common ones now.
  - **Levels are for heroes who come from the level above.** The same knight fell early in level 8 with nothing, and got far with the
    whetstones, shields and boots that levels 1 to 7 give. So the test of level 9 continues a saved run.
  - **A wall hides as many rows behind it as it has floors.** So only the walls beside platforms are high.
  - **A folder called `buildings` was not in git:** the repository ignores `build*`. The game could not be baked from a fresh copy, and here
    nothing showed it. Since then we bake from a copy of what is pushed.
- **Try:** *Holds* `spare-torch` for an orc of the barracks: one more reason to fight it.

## Step 12: fingers, the built game, and the checklist

- **Goal:** play it on a phone, ship it, and go through "Done when" and the list in `examples/CLAUDE.md`.
- **Did:**
  - *Prefab* `touch_controls`: a *UI Touch Controls* with a floating stick for `Player/Move` and a button each for `Player/Throw`,
    `Player/Potion` and `Player/Pause`. An instance in `level_ui`, behind the result and the pause; another one in the hero selection,
    with a smaller stick and button, without potion and pause, but with a *Back* button, which so is seen on touch screens only.
  - *Art* in `tools/make_art.py`: `textures/touch/`. The pictures on the buttons are those the game has.
  - `"platforms"` in `genie.project`: a phone fills its screen and draws at most 720 pixels of its shorter side
    (`render.max_resolution`, spec/76_arcade_level_performance), and a touch screen has no cursor.
  - *Hero* stands still while throwing, and can turn (GDD, decision 1).
- **By hand:** open `level_ui`, *Create > UI > Touch Controls* on it, set each *Action*, drag the images in; *Create Prefab* from it. Start the
  game with `--platform=android --width=874 --height=360`: the mouse is one finger. *File > Build*, then start
  `genie --project=examples/arcade/build --mode=game`.

![The hero selection on a wide phone](images/32_touch_heroes.png)
![One finger walks, the other throws](images/33_touch_level.png)

- **Why:** the controls stand for the actions of the input map, so no script had to learn about fingers.
- **Check:** `tests/play.py ... touch`: joins, chooses, walks with one finger and throws with another, pauses. The build has all 178 files in one
  package of 5 MB, without warnings. A copy of it outside the repository ran all 22 tests, which now fail on a warning in the log, too.
- **Learned:**
  - **A wide screen shows what is anchored to the wrong side.** *Quit* was cut off and the four places stood at the left. *Canvas > Match* 1 scales
    by the height alone, and the places are anchored to the middle now.
  - **A test found a decision we had forgotten.** The hero walked while throwing since step 4, though the GDD says he stands. Nobody had noticed.
    Go through the decisions after each step, not at the end.
  - **A button for fingers must not take the focus.** Once the controls stayed beside a gamepad (gap 31), the friend's South
    pressed *Back* instead of joining. *Button > Navigation* `None` on it.
  - **Who waits for the next throw stands, too.** So the test player throws in short bursts, as a person would.
- **Try:** *Time Between Throws* of the hero, while the game runs: since gap 30 it counts at once.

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
| 11 | Shared paths for crowds | Planned later in `spec/59` | Read; measured in step 6 | not needed for 80 monsters |
| 12 | No errors in the log of a fresh copy | The first opening bakes before the imports have run: `missing source file knight` | Opened a copy without imported files twice: 4 errors, then none | closed in the engine |
| 13 | Text that starts at its object | Ignores the *Pivot* of a Text: always centered | Labels of the page `art` were half a width too far left; then read in `src/render/text_quads.cpp` | closed in the engine |
| 14 | A figure with a torch behind it that can still be told | A light behind a standing sprite gave it nothing | The archer in `images/04_art_in_the_dark.png` was black. We first blamed the platform; you saw that we look at his unlit side | closed in the engine: dimly lit, 15 % |
| 15 | Soft shadows around round columns | *Ambient Occlusion* drew a square one, and none where the column stands | Seen by the user in `images/03_art.png`; then a map with one of every shape | closed in the engine |
| 16 | Light from inside a large block | The docs say that a light inside an occluder ignores it. On a tilemap it stops at the next multiple of 16 cells: outlines are made in pieces of 16 x 16 | A torch that by mistake stood inside the platform: straight edges at row 16 and column 16; then read in `src/scene/tilemap_occluder.cpp` | open; the game does not need it |
| 17 | Monsters follow up a gentle ramp | The docs say navigation walks wedges between levels. A ramp of two half wedges (*Wedge low*, *Wedge high*), which bodies walk, is a wall to a path: only a block that rises a whole level in one cell counts | Goblins stayed below a hero on the platform; `find_path` up the ramp finds nothing at any cell size; then read `block_rise()` in `src/navigation/nav_manager.cpp` | closed in the engine |
| 18 | Paths that keep a body's width from walls, and ramps | With any *Nav Agent Radius* no path goes up, not even a full wedge or stairs: the margin of the wall the ramp leads onto covers the ramp | A map with both: found at radius 0, not at 5, with cells of 8 and 4 | closed in the engine |
| 19 | A level that prepares its paths at the start | `bake_async` reads the map before its worker starts, and that counts against the 20 ms of a script call: 11 to 13 ms for 44 x 23 cells on an idle machine. On a busy one the script is stopped and no monster finds a way | The script of the level stopped while three games ran at once; then measured with `genie.time.left` | closed in the engine |
| 20 | A level that prepares its paths at the start, every time | `bake_async` in `on_start` runs while the tileset is still loading. Such a map counts as no map: the grid is empty, no message, no second try | `tests/play.py ... hunt` failed 6 times of 6: goblins stood at their huts. In 4 of 8 starts even the flat floor had no path. Baked half a second later, as a trial, all paths were there 10 times of 10 and the hunt passed 3 times of 3. Then read `collision_tileset()` in `src/scene/tilemap_collision.cpp` | closed in the engine: a level starts once everything it needs is loaded |
| 21 | A test, or an agent, that asks if an object is shown | MCP's `get_object` leaves out *Visible* (and all fields that the Inspector shows in its header row) | `tests/play.py ... below` asked if the hero on the stairs is hidden and got no answer; the picture shows he is | closed in the engine: `visible` and `visible_in_tree` |
| 22 | A script that is stopped only for its own fault | The scripts of a frame share 50 ms. Who runs when they are used up is stopped for good, even if it took little itself | `horde` while another test suite ran: a rat stopped in the middle of a line, `watchdog timeout`, next to `frame script budget (50 ms) exhausted`. Then read `entry::entry()` in `src/scripting/script_vm.cpp` | closed in the engine, in general: 20 and 50 ms are the pace scripts should keep, only an endless loop is stopped |
| 23 | A body that changes its *Body Type* while playing | The field changes, the body does not; no message | Heroes who stand were to be `Kinematic`. They stayed so, and walked through walls. `spec/11_physics/DESIGN.md` has it as a known limitation | closed in the engine. The game stays with *Density*: a hero can push his way out of a crowd |
| 24 | Things that appear at a hero's feet | His touch is not noticed: the new object has a body before its script has started, and `on_enter` is lost | `tests/play.py ... traps`: the map from a chest lay under the knight and stayed there; he left, came back, and had it. Then read the order of a frame in `src/server/session_tick.cpp` and `spawned` in `src/scripting/script_runtime.cpp` | closed in the engine: what happens to a new object waits until its `on_start` has run |
| 25 | Doors that stand in the perspective of their wall | A sprite is an upright picture. In a wall from north to south it stands straight while the wall slants, and it has no top and no side | Seen by the user in a picture of the gate. Then tried in the running game: a second Tilemap with two `panel` blocks as the door. It follows the wall, and stops light, sight and bodies by itself, but its far half is hidden by the wall behind it: ![](images/20_door_as_blocks.png) | closed in the engine with your idea: the sprite is drawn as a trapezoid. No door made of blocks |
| 26 | Health bars and a black curtain: areas of one color | A Sprite without an *Image* is never drawn, in the game or the editor, and no message says so. But the docs of the game UI say that all widgets of *Create > UI* are made of such plain, tinted sprites, so a new Panel, Button or Progress Bar shows at most its text | The bars of `level_ui` had the right size and color and were not in the picture. Then read `scene_walk::image_of()` in `src/imgui/scene_geometry.cpp` | closed in the engine, with your yes: such a Sprite is an area in its *Color*. One whose image is missing, or whose video has no frame yet, is still not drawn |
| 27 | A test for the pause when a gamepad's battery is empty | It can: `send_input` takes `{"type": "gamepad", "gamepad": 2, "connected": false}` | Reported as missing after a search for the wrong word; `docs/mcp.md` has it | no gap: my mistake |
| 28 | One source for several sounds | `source.sound_name = 'b.wav'; source.play()` plays the sound the source played first, always. With `set_sound_name(name=...)` a new one is heard, but not while the old one still sounds: that begins again | A project with tones of 300, 900 and 1500 Hz, recorded. The cause: `audio_source::resolved_sound()` keeps what it once found, and `audio_manager::start_or_update_source()` only rewinds. Platformer, chess and billiards set it like this; in a recording of the platformer, each jump sounds like a landing | closed in `main` while we reported it (`187af1df`): `play()` takes the new sound |
| 29 | Sounds of things that are gone at once | A sound is cut off when its object is destroyed; `genie.audio` has music for scripts, but no single sound, neither with a place nor without. No pitch either, so each variant is a file | The same recording: 0.2 of a second were heard of one | closed: `main` brought `genie.audio.play_sound()`; we added `play_sound_at()`, and a pitch for both |
| 30 | Trying a value of a script while the game runs | A Param changed in a running game (Inspector or MCP `set_fields`) is stored in the component, but the running script keeps the old value; no message, and `docs/scripting.md` does not say so | *Nobody Is Hurt* of a level switched on by `set_fields`: `get_object` showed it on, the knight still died. `script_runtime.cpp` reads the params only when it makes the instance | closed in the engine: the value counts from the next tick, and `on_param_changed(name)` tells the script |
| 31 | A finger and a gamepad in one party | *UI Touch Controls* hide while a gamepad is the device used last. So as soon as another player presses a button, they are gone for a frame, and the finger on the stick loses its hold: the hero stands until the finger is lifted and put down again | One finger held the stick, then gamepad 1 pressed South: the hero's speed went from 80 to 0 and stayed. Then read `show_touch_controls()` in `src/game_ui/ui_manager_touch.cpp` | closed in the engine: they stay while a local player has the device `touch` |
| 32 | A sharp picture in a phone's browser | The web player draws the game in CSS pixels and scales it up: 861 x 358 on a screen of 2265 x 945. Cheap, but soft | An emulated phone while measuring level 3, `spec/76_arcade_level_performance` | open |
| | Docs: a sprite with its own shader is not darkened from behind | It is | Trial | docs corrected |

## Ideas for the tutorial

- Turn the lights on one after the other: ambient, hero, torch, then occlusion, then sight, then memory. Six pictures of
  one room explain the whole system.
- Try: a column more; *Requires Light* off; a torch behind a door.
