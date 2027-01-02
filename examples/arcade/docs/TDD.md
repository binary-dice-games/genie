# Arcade — Technical Design Document

How [GDD.md](GDD.md) is built with the editor and scripts alone. Status: **approved**.
What is called *measured* was tried in the engine first ([NOTES](NOTES.md)). The engine gaps found on the way are in
[section 8](#8-risks-and-engine-gaps): the five the game needs are closed.

## 1. Overview

- **A level is one tilemap.** Walls and columns are blocks with solid faces, platforms are blocks one level up, ramps
  are `ramp_*` faces. Physics, paths and light read the same map, so nothing is placed twice.
- **The engine does the dark.** Each hero carries a light, a viewer and a shadow; each monster has a Sight Target.
  No script decides what is seen.
- **Data, not classes:** one `monster` prefab and one script, with a table of kinds and strains. The same for heroes and pickups.
- **The art stays whole.** Kit sheets lie untouched in `art/`; importers and the atlas toolchain cut them
  while baking ([section 3](#3-from-the-art-to-the-assets)). No script of ours cuts pictures.

![The dungeon in genie, without and with perspective](images/00_view.png)

*A trial map made while designing, with simple stand-in tiles. Gray is remembered, black never seen. Left: Perspective 0, right: 0.15.*

## 2. Project settings

- **One world unit is one pixel of the art;** a tile, and the scene's *Cell Size*, is 16.
- 1280 x 720, *nearest* filter. Camera: *View* `Top`, *Orthographic Size* 120 (26.7 x 15 cells), *Level Cull* `All`.
- **Perspective 0.15**: walls show their inner sides and platforms look raised. The price: pixels are not
  all the same size. 0 keeps them even.
- Camera *HDR* on, *Tonemapper* `ACES`: without it, four lights side by side turn the floor white (measured).
- `"physics": {"units_per_meter": 16, "layers": ["Hero", "Monster", "Building", "HeroShot", "MonsterShot"]}`, scene *Gravity* 400 for falling off edges.
- `"input_maps": ["input/arcade.inputmap"]`, `"folders": ["../shared"]`, one startup package.

| Light, sight and fog | Setting |
|---|---|
| Ambient | intensity 0.06, blue |
| Hero's light | A child 46 above the feet: `Point`, intensity 0.9, range 144, inner 64, *Floor Pivot* 48 down, *Occlusion*, *Cast Shadows*. Heroes close together share it: `hero.py` divides it by the lamps that overlap |
| Torch | A child 32 above its foot: `Point`, intensity 1, range 110, inner 40, *Floor Pivot* 36 down, *Occlusion*, no cast shadows; the flame's sprite *Emissive* |
| Every light | **Intensity at most 1.** *Inner Radius* says how far it is fully bright, *Outer Radius* where it ends |
| Walls, columns, platforms | Their side tiles have the property `occluder` `Full`: blocks with color 0 stop light and sight only with it |
| Hero's viewer | range 260, softness 3, **Requires Light**: what is dark is not seen |
| Map | Vision Map on the tilemap |
| Fog | `fog_of_war` from `projects/demo/assets/postfx`, *Memory Light* 0.35: remembered places in gray, also where no light is left |
| Monsters | *Hide When Unseen*, *Visible Threshold* 0.6: none that stands mostly in the gray |
| Characters | *Cast Shadows* and *Receive Shadows* on. Who stands below a light shows his dark side, lit with 15 % (`render.backlight_strength`, gap 14) |

**Limits of one picture:** 16 lights and 4 that cast shadows; 4 viewers. So 4 heroes, at most 8 torches in any view of 27 x 15 cells,
and 4 glowing shots or monsters; a validator script checks the torches of each level.

## 3. From the art to the assets

`examples/downloads/arcade` is not part of the project. The sheets we use are copied unchanged to `art/craftpix/`.

| Art, whole files | Turned into assets by | Gives |
|---|---|---|
| `5Tiled_files/Character1..3.png`, `Enemy1..4.png` (8 x 15 frames each) | Importer `sheet`, one `.meta` for each, `frame` 32 x 32, `pivot` 16, 21, the 15 rows named `knight/idle-down`, `-up`, `-side`, then *hurt, walk, death, attack* | Atlas with animations. `"directions"` with `mirror` added in the `.meta` makes *right* from *left* (measured) |
| `Tileset.png` (19 x 11 tiles) | The atlas's `"slices"`, 16 x 16, and a `stamps` entry in the tileset | Tiles `kit@<column>,<row>`, for floors and for every face of a block (measured) |
| `BigDoor_*`, `Door_*`, `Chest*`, `Fire1`, `Lever*`, `Spikes` strips | Importer `sheet`, one `.meta` for each frame size | Animations |
| `Objects.png`, `Objects_small_details.png`, `Character_details.png` | The atlas's `"slices"` with named `pieces` | Furniture, rubble, arrow, fireball, by name |
| `TileMap1.png`, `ButtonsMap.png`, `Iconset1.png`, logo | The same, with borders | Window frames, buttons, icons, by name |
| `Dungeon Tileset.tmx` | Not needed. The importer `tiled` takes it too (measured), but it is a picture of the sheet, not a level | |

**Our own art** is made the same way: `tools/make_art.py` draws whole sheets in the kit's layout and the same toolchains take them. The
barbarian goes to `art/own/` for the importer; the sheets that an atlas takes directly lie in its folder, `assets/textures/<atlas>/`.

## 4. Scenes and layers

| Scene | Purpose | Layers, back to front |
|---|---|---|
| `loading.scene` | Shown until the next scene is loaded (setting `loading.scene`) | Screen (camera, one word) |
| `menu.scene` | Title, joining and choosing, scores, settings: one panel each | World (a piece of dungeon), UI |
| `level_1.scene` ... `level_9.scene` | One level each | World, UI |
| `art.scene`, `dark_room.scene`, `fight.scene` | For us: all art on one page; light and sight to walk through; two huts to fight | World, UI |
| `party.scene`, `below.scene` | For us: keys, four kinds of doors, and stairs from one to the other | World, UI |
| `strains.scene`, `horde.scene` | For us: every monster in every strain, asleep; 80 monsters at once, where nobody is hurt | World, UI |
| `torch.scene` | For us: a hut, a goblin, and a torch that has 45 seconds left | World, UI |

- **World:** the map and all objects, *Sort Mode* `YSort`. With any other mode a monster behind a column is drawn on top of it (measured).
- **Walls near platforms:** light and sight start from the floor one stands on and pass over what belongs to a lower one.
  So a room with a platform has walls one level taller than the platform (`H` in a plan), or its hero looks into the next room.
  `tests/check_levels.py` checks it.
- **UI:** screen space, *After Post-Processing* (or the fog dims it), *Canvas* 640 x 360. HUD, pause, level result are one prefab, `level_ui`.
- Levels are painted over MCP by `tools/paint_level.py` from a plan in text (`art/levels/`, one character a
  cell, with characters for platforms and ramps); afterwards they are edited by hand like any map. Lines below the plan
  such as `12,5 giant` give the monster or building in that cell its strain, and tell what lies or is hidden there.
  Title, next level and the time a level gives are in `LEVELS` of the tool, and then *Title*, *Next Level* and *Torch For Finishing* of its `Level`.

## 5. Objects and prefabs

Positions are the feet. Bodies are `Circle`, *Fixed Rotation*, friction 0.

| Prefab | Components besides Pose and Animated Sprite | Script | Tags |
|---|---|---|---|
| `hero` | Rigidbody `Dynamic`, *Density* 1000 (or a crowd pushes it away), Floor Agent, Light, Vision, ring sprite below | `Hero` | `hero`; `fallen` or `below` once it is out |
| `monster` | Rigidbody `Dynamic`, Floor Agent, Sight Target with *Hide When Unseen*; sprite shader `strain` | `Monster` | `monster`, `target` |
| `king` | as `monster`, size 3, and a child `Crown`. *Holds* `key`, which he leaves | `Monster` | `monster`, `target` |
| `building` | Rigidbody `Kinematic`, Nav Blocking, Occluder, 2 x 2 cells | `Building` | `building`, `target` |
| `shot`, `fireball` | Rigidbody `Dynamic`, Floor Agent; the fireball also a Light | `Shot` | |
| `spell` | as `fireball`, on the layer of the monsters' shots | `Shot`, *Hits* `hero` | |
| `ember` | A small orange Light. Scripts hang it on fire monsters and on the shrine | | |
| `key`, `pickup` | Trigger, Sight Target. `drop()` in `pickup.py` makes a `pickup` and tells it what it is, so one prefab is enough | `Pickup` | |
| `door`, `door_wide`, `door_side`, `door_wide_side` | Rigidbody `Kinematic`, Nav Blocking, Occluder. The side doors have a *Ground Depth*, 16 and 32 | `Door` | `door` |
| `gate`, `gate_side` | The same without an Occluder. Two cells wide. Its name, such as `Gate1`, is what a lever opens | `Gate` | `gate` |
| `crate` | Rigidbody `Kinematic` on the layer `Building`, Nav Blocking. Also the pot | `Crate` | `target` until it is broken |
| `chest` | Rigidbody `Static`. Of wood or iron | `Chest` | `chest` |
| `spikes`, `lever`, `torch`, `torch_blue`, `stairs` | Trigger; torches and stairs a Light. The blue flame is a hue of `strain` | one each | |
| `level_ui` | HUD, title, result, pause | `Hud`, `Result`, `GameMenu` | |
| `settings_panel`, `player_panel`, `button` | Game UI components; the settings are in the menu and in every level | `button`: `Button` | |

- **Shader `strain`:** the sprite with its hue turned, its saturation scaled and mixed with white for a hit. Three
  parameters, one shader for all strains (measured).
- **Buildings and doors are not `Static`:** the paths treat such a body as a wall for good. *Nav Blocking* can be switched off when it
  collapses or opens, without preparing the paths again.
- **Doors are objects,** not tiles, so they can swing; one prefab for each way a wall runs and each width, as body
  and picture differ. Opening one removes its body, its occluder and its obstacle for paths.

## 6. Scripts

| Script | Class | Responsibility | Talks to |
|---|---|---|---|
| `run.py` | no behaviour | The run: who plays, with what controls, health, points, power-ups; how long the torch burns and, from that, `light()`; level reached; keeps the run in `genie.storage`. Its values outlive a scene | |
| `data.py` | no behaviour | Tables of GDD section 5: heroes, monsters, strains, buildings, pickups | |
| `level.py` | `Level` | Burns the torch; keys, points, who is down or through; level done, game over. The only one that changes them | publishes |
| `hero.py` | `Hero` | Walking, throwing, health, potion; its light and view shrink with `run.light()` | `Level` |
| `monster.py` | `Monster` | Sleep, chase, hit, shoot, die | `Level` |
| `building.py` | `Building` | Spawning up to its limit and the 80 of a level, damage, collapse | `Level` |
| `pickup.py` | `Pickup` | Floats, blinks, and offers itself to who touches it. The hero answers if he has a use for it | `Hero` |
| `shot.py`, `door.py`, `gate.py`, `lever.py`, `crate.py`, `chest.py`, `spikes.py`, `stairs.py`, `torch.py` | one each | What their names say | `Level` |
| `party_camera.py` | `PartyCamera` | Follows the middle of the heroes; its `hold()` stops a hero who would leave the picture | |
| `hud.py`, `game_menu.py`, `main_menu.py` | `Hud`, `GameMenu`, `MainMenu` | What stands over a level; its pause; the title and its panels | listen |
| `heroes.py` | `Heroes` | Hero selection; begins or continues a run | `run` |
| `result.py` | `Result` | The end of a level or run; letters for the scores | `Level`, by `result_seen` |
| `scores.py`, `brightness.py` | no behaviour | The ten best in `genie.storage`; the brightness of the settings | |
| `music.py` | `Music` | The music of a scene, which goes on in the next one; what is heard when a run ends | listens |
| `sounds.py`, `party_sounds.py` | no behaviour; `PartySounds` | Plays a sound at a place or for all; the sounds of what happens to the party | `genie.audio`; listens |
| `button.py`, `stroll.py` | `Button`, `Stroll` | Publishes `clicked_<its name>`; a hero walks by behind the title | |

Events on `genie.events`: `points_changed`, `hero_health`, `hero_down`, `hero_below`, `picked_up`, `keys_changed`,
`door_opened`, `hero_things`, `message`, `time_changed`, `torches_out`, `building_destroyed`, `shake`, `lever_pulled`, `gate_opened`,
`chest_opened`, `crate_broken`, `food_destroyed`, `level_done`, `level_begins`, `level_result`, `result_seen`, `give_up`. The HUD only listens.

**How a monster finds its way:** it thinks every 0.3 s, each at another moment, and walks in between. Nearest hero on the same
floor with a clear line: straight on. Otherwise a path from `genie.nav.request_path`, which also knows ramps and drops. Farther than 20 cells from all
heroes it sleeps. Paths are made for a body of radius 5, and measured to work for giants (10) and the King (15) through ways
two cells wide. A way of one cell is closed: paths use squares of half a cell, and the margin takes one on each side.

## 7. Input, collision, UI, audio, saving

**Input.** One action map, `Player` (*Move*, *Throw*, *Potion*, *Pause*), for four
[local players](../../../docs/input.md#local-players) with a device each. In the hero selection and in every level, `allow_joining('Player/Throw', 4)`; the
events then say which player. The two halves of the keyboard are bindings of this map with the schemes `left` and `right`.

| | Hero | Monster | Building, wall, door | Hero's shot | Monster's shot |
|---|---|---|---|---|---|
| **Hero** | | blocks | blocks | | hits |
| **Monster** | blocks | blocks | blocks | hits | |
| **Hero's shot** | | hits | hits | | |

- Shots fly at 240 units a second. Measured at that speed: they climb ramps, fall off an edge within 0.11 s and stop at a platform's side.
- **UI:** anchors for 16:9; the kit's font. Four `player_panel` at the top.
- **Audio:** a listener on the camera; *Audio Source* with *Attenuation Model* `Linear` on what stays where it is, silent from 340 units on, a torch
  from 260. What is over soon is played by `sounds.py`, without an object. Buses `music` and `sfx`, which the settings turn.
- **Saving:** `genie.storage`: settings, the ten best, and the run as it is at the beginning of each level. A lost run is deleted.
  Scenes that are only for trying (no *Title*) keep neither scores nor the run.

## 8. Risks and engine gaps

None of these is worked around ([rules](../../CLAUDE.md#when-the-engine-falls-short)). How each was found is in
[NOTES](NOTES.md). *Needed*: what cannot be built without it. **1 to 5, 12 to 15 and 17 to 25 are closed** in the engine, 6 to 11 and 16 wait.

**Closed**

| # | The game needs | The engine had | Now |
|---|---|---|---|
| 1 | Up to four players, each with their own device | Only the first gamepad was read, and all devices pressed the same actions | [Local players](../../../docs/input.md#local-players): join by pressing a button, events and queries by player, gamepads that come and go, and eight simulated ones for tests |
| 2 | Light, sight and fog on raised floors | They knew only the ground | [Levels](../../../docs/occlusion.md#levels): a light or an eye belongs to the floor under it, only what stands on that level stops it, and a raised floor is lit where it is ([picture](#raised-floors)) |
| 3 | Remembered places in gray, in a dark dungeon | `fog_of_war` grayed the lit picture: nearly black without light | Its parameter *Memory Light* shows the art without its light. The effect is copied from the demo project, as the engine's other effects are |
| 4 | Monsters that are never seen in gray places | Shown whole as soon as one corner of the feet was seen | *Visible Threshold* on the Sight Target |
| 5 | Pictures out of a whole sheet | `"slices"` cut an even grid from the corner, and nothing else | `offset`, `spacing` and named `pieces` ([game UI](../../../docs/game_ui.md)) |
| 12 | A clean log when a fresh copy is opened | The first opening baked before it had run the imports: an error for every imported atlas, `missing source file knight` | Assets whose import still has to run are counted as waiting, and the log says so ([imports](../../../spec/65_import_pipeline/DESIGN.md)) |
| 13 | Text that starts at its object, for the HUD | *Pivot* of a Text was stored, but the text was always drawn centered | The pivot is where the text is drawn |
| 14 | A figure with its back to a torch that can still be told | A light behind a standing sprite gave it nothing: a black shape | It gives 15 %: one sees the unlit side, dimly (`render.backlight_strength`, [shadows](../../../docs/shadows.md#lights-behind-a-sprite)). Walls still get nothing from behind |
| 15 | Soft shadows at the foot of round columns | *Ambient Occlusion* took every painted block for a full cube: a dark square around a column, and bright floor right at its foot | It follows the outline of every [block shape](../../../docs/tilemaps.md#ambient-occlusion) |
| 17 | Monsters that follow up a gentle ramp | A path counted a block as a ramp only if it rose a whole level in one cell. Our two half wedges, which bodies walk, were a wall | Paths climb [ramps of several blocks](../../../docs/tilemaps.md) |
| 18 | The same with a body's width from walls | *Nav Agent Radius* also closed the ramp cells beside the wall they lead onto | The wall at the top of a ramp no longer closes it |
| 19 | Paths prepared at the start of a level | The part of `bake_async` that reads the map counted against the 20 ms of a script call | The time a bake takes [does not count](../../../docs/scripting.md) |
| 20 | Paths prepared at the start of a level, every time | `on_start` ran while the tileset was still loading: the bake saw no tiles, and in half of the starts no monster found a way | Scripts, physics and all else [start once the level is loaded](../../../docs/loading.md#when-a-scene-starts) |
| 21 | A test that asks if an object is shown | MCP's `get_object` left out *Visible* | It [tells it](../../../docs/mcp.md), also when an object above is hidden |
| 22 | A script that is stopped only for its own fault | All scripts shared 50 ms a frame. Who ran when they were used up was stopped *for good*, however little it took itself | 20 ms a call and 50 ms a frame are what scripts [should take](../../../docs/scripting.md#the-sandbox), and stop nobody. Only an endless loop does, after 2 seconds |
| 23 | A body that changes between `Dynamic` and `Kinematic` while playing | *Body Type* of a living body could be set, but nothing happened | It applies to the next step, and the body keeps its motion |
| 24 | Things that appear at a hero's feet | A new object gets its body in the same frame, but its scripts start after the physics step: `on_enter` came before there was a script, and was lost | Such events [wait](../../../docs/scripting.md) until `on_start` has run, as messages do |
| 25 | Doors that stand in the perspective of their wall | A side door was one upright picture: away from the middle of the screen it stood straight, while its wall slanted | Your idea, a trapezoid: a sprite has a [*Ground Depth*](../../../docs/perspective.md), its length on the ground, and the perspective slants it like a wall. It stays a sprite, with its art and its animation. On the way the engine also learned to order the blocks of several maps right |
| 26 | Health bars, a black curtain: areas of one color | A Sprite without an *Image* is not drawn, and nothing says so. The docs promise plain widgets in *Create > UI* made of such sprites | **Closed.** It is drawn as an area in its *Color* |
| 28 | One Audio Source for several sounds, as in our other games | After its first sound, a source ignores a new *Sound* set by a script, and plays the first one again. Also in the platformer, chess and billiards | **Closed** in `main`: a new *Sound* counts at the next `play()`, also while the old one is still heard |
| 29 | Sounds of things that are gone at once: a weapon that hits, a monster that falls, coins | A sound ends with its object, and a script can play none without one | **Closed:** `genie.audio.play_sound(sound, volume, pitch)`, and `play_sound_at(sound, x, y, ...)` for a place. With `pitch` one file gives many variants |

**Open, for later**

| # | The game needs | The engine now | Suggestion | Needed for |
|---|---|---|---|---|
| 6 | Several characters in one atlas, each a sheet with a row for each animation | `sheet` takes *either* several files *or* the rows of one: 7 characters make 7 imports and 7 atlases | Rows for every file | nothing; tidier |
| 7 | Naming a cut tile, such as *floor cracked* | Pieces are `kit@9,3`; `"loose"` refuses them, only a stamp takes them | `"loose"` accepts pieces; names for pieces | nothing; readable maps |
| 8 | Colored strains of a monster | A sprite's *Color* multiplies: green goblins turn to mud | *Hue* and *Saturation* on sprites. Without it: our shader, which works | nothing |
| 9 | Relief on walls from flat art | The kit has no normal maps, and no tool makes any | An option of importers and atlases that makes them from brightness | nothing; better light |
| 10 | A camera for several heroes | No follow component; each game writes its own (`spec/47`, `48` plan it) | The planned component, with several targets and limits | nothing |
| 11 | 80 monsters after 4 heroes | One path for each monster. Measured with 80 monsters and two heroes: all scripts 2.4 ms a step, physics 0.3 ms, no path had to wait | Flow fields are not needed for 80 (`spec/59` has them as later) | nothing |
| 16 | Light from inside a large block | It stops at the next multiple of 16 cells, as a map's outlines are made in pieces of 16 x 16. The docs say it ignores the block it is in | Treat touching pieces as one when a light is inside | nothing: our lights stand outside |

Small, and corrected: the docs said a sprite with a shader of its own is not darkened by a light behind it; it is (measured).

**Other risks**

| Risk | What we do |
|---|---|
| Speed of four shadow lights, four viewers and fog on a real graphics card: here only software rendering was possible | You run the trial level of step 3 before more is built |
| 16 lights in a picture | The limits in section 2 |
| Kit has no buildings, wall faces, food or sounds | Ours, on the page of step 2, before levels are built |

### Raised floors

![Left: hero on the ground. Right: hero on the platform](images/00_platform.png)

*Before. Right, the hero stands on the platform: everything to the left stays black, though nothing is in the way.*

![Left: hero on the platform. Right: the same with two walls standing on it](images/01_platform_levels.png)

*Now. Left, the hero sees and lights the platform and the floor around it. Right, two walls that stand on the platform cut both.
Note how the light passes over the low walls of the room: that is why rooms with platforms get taller ones.*

## 9. Build order

0. ~~Close gaps 1 to 5 in the engine.~~ Done.
1. ~~**Project and input:** settings, layers, input map, four heroes that four devices move.~~ Done.
2. ~~**Art:** imports of the kit, our sheets, a page with everything beside each other.~~ Done: the scene `art`. *You look at it.*
3. ~~**The dark room:** light, sight, memory, torches, a platform.~~ Done: the scene `dark_room`. *You try it on your machine.*
4. ~~**Fight:** throwing in eight directions, one monster, one building, health.~~ Done: the scene `fight`.
   *You judge how it feels.*
5. ~~**The party:** camera, joining, keys, doors, taking the stairs, gravestones and coming back.~~ Done: the scenes
   `party` and `below`. *You try it with several players.*
6. ~~**All monsters, strains, buildings;** 80 at once, measured.~~ Done: the scenes `strains` and `horde`.
7. ~~**Pickups, chests, traps, levers.**~~ Done: the scenes `torch` and `traps`.
8. ~~**Levels 1 to 3**, HUD, result.~~ Done: the scenes `level_1` to `level_3`.
   *First playable version, for your review.*
9. ~~Menus, hero selection, scores, saving.~~ Done: the scene `menu`. *You judge the menus, and whether names are easy to enter.*
10. ~~Sounds and music.~~ Done. *You listen to it.*
11. ~~**Levels 4 to 9**, the King.~~ Done: the scenes `level_4` to `level_9`. *You judge how hard they are.*
12. ~~Touch controls, built game, finished checklist.~~ Done; what is open stands in section 9 of the GDD. *You play it with four, and on a real
    graphics card.*

## 10. Testing

- **With real input** (`tests/play.py` over MCP, by ctest): join, walk, throw, open a door, take the stairs; a building
  never exceeds its limit; points add up; four players move apart, with simulated gamepads.
- **Every level, by a script on its plan** (`tests/check_levels.py`): whatever is opened first and wherever one drops down, the stairs can
  still be reached, and so can every key, lever and thing; ways are two cells wide; at most 8 torches in a view; tall walls around platforms.
- **Every level, from its start to its stairs** (`tests/play.py ... level_1`), by a hero who runs and throws ahead.
- **By eye:** screenshots on both renderers, in the dark, at a door, on a platform.
- **By hand:** feel, difficulty and a game with four, by you.

## 11. Decisions

You chose the proposal at every point.

| # | Question | Decided | Not taken |
|---|---|---|---|
| 1 | Perspective of the camera | 0.15: height is seen | 0: even pixels, the look of the original |
| 2 | Gaps 1 to 5 | Closed in the engine before building | Building around them |
| 3 | Gaps 6 to 11 | Later, or never | |
