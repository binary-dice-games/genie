# Arcade — Art Guide

What every asset must look and sound like, precise enough to make a new one
that fits. Status: **approved**.

## 1. Direction

Small, clear pixel art with a dark outline, in a dungeon that is black until somebody carries a light into it.
**The light makes the picture**: tiles are plain and gray-blue, and warm torchlight, shadows and glowing
fireballs give them color. The art is CraftPix's top-down dungeon kit (`examples/downloads/arcade`);
what we add must look as if it came with it.

## 2. Technical rules

- **Scale:** 1 pixel is 1 world unit and 3 pixels of the 1280 x 720 window. Tiles are 16 x 16, characters
  32 x 32 with a body about 16 high; the feet end at row 21 of the frame.
- **Pivot:** at the feet, pixel 16, 21 from the upper left, so that sorting, light and scaling start from the ground.
  Every Sprite needs *Pivot Source* `Image`: by default it uses the middle of the frame.
- **Filter** nearest. Enemies are scaled by 0.75 to 3; that gives uneven pixels at 0.75 and 1.25, accepted for
  the variety it brings.
- **Outline:** 1 pixel, `#181425`. Light comes from the upper left, but softly: the real light is the engine's.
- **Directions:** the kit draws *down*, *side* and *up*. **Side looks left**; right is the same strip mirrored.
  The game walks and throws in eight directions: on a diagonal the figure shows its side, and its weapon,
  drawn once, is turned by 45 degrees.
- **Strips:** frames side by side. Walk 10 frames a second, attack 16, death 10, idle 5.
- **Normal maps:** the kit has none. Walls and floors get theirs from `tools/make_art.py`; characters stay flat.
- **Sheets stay whole.** The kit's files are neither edited nor cut: those we use are copied unchanged to
  `art/craftpix/`, and genie's importers and toolchains cut them while baking ([TDD](TDD.md#3-from-the-art-to-the-assets)).
  Sheets that an atlas takes directly lie in `assets/textures/<atlas>/`, whole as well: genie expects them there.
  **Our own art comes as whole sheets too**, in the kit's layout.

## 3. Palette

The 32 colors of the kit's `Palette.png`. Most used:

| Color | Hex | Used for |
|---|---|---|
| Night | `#181425` | Outline, unlit edges |
| Stone | `#262b44`, `#3a4466`, `#5a6988`, `#8b9bb4` | Floors, walls, tops |
| Wood and earth | `#3e2731`, `#733e39`, `#b86f50` | Doors, buildings, barrels |
| Skin | `#e8b796`, `#c28569` | Heroes, the barbarian's body |
| Goblin greens | `#63c74d`, `#3e8948`, `#265c42` | Goblins, orcs, shamans as drawn |
| Fire | `#f77622`, `#feae34`, `#fee761` | Torches, fireballs, coins, keys |
| Danger | `#e43b44`, `#ff0044` | Health, damage, spikes' tips |
| White | `#ffffff` | Flash when something is hit |

**Light:**

| Light | Color | Fully bright, in cells | Reach, in cells |
|---|---|---|---|
| Ambient | `#8c99e6`, very weak | | everywhere |
| Hero | warm white `#ffd18c` | 4 | 9, with a lantern 12; down to 3 as the torch dies |
| Torch, levels 1 to 6 | `#ff8c40`, flickers | 2.5 | 7 |
| Torch, levels 7 to 9 | `#40b0ff` | 2.5 | 7 |
| Fireball, shrine, fire strain | `#ff6a20` | 1 | 4 |
| Stairs down | `#c0e0ff` | 1.5 | 4 |

No light has an intensity above 1, or what it shines on loses its color. A light that should show more gets a wider bright part.

**Players:** 1 red `#e43b44`, 2 blue `#0099db`, 3 yellow `#fee761`, 4 green `#63c74d`. Used for the ring under the
hero, the HUD panel and the name in all lists, and with the number beside it, never by color alone.

## 4. The world

The kit is drawn flat: a wall has its top and a low front in one tile. genie's world has real height, where the
top and the four sides of a wall are separate faces. So **these faces are ours**, drawn in the kit's
stones and colors. The sides have the property `occluder` in the tileset; a new one needs it too, or its walls let light through:

| Tile, 16 x 16 | Name in the tileset | |
|---|---|---|
| Wall top | `own@0,0`, cracked `own@1,0` | Light stones, as the kit's wall tops. Repeats in both directions |
| Wall side | `own@2,0`, moss `own@3,0`, ring `own@4,0` | Three rows of stones, dark at the bottom |
| Column top, side | `own@5,0`, `own@6,0` | Round slab; side with a lighter middle |
| Platform floor | `own@0,1`, cracked `own@1,1` | The kit's slabs, **one step lighter** than the ground |
| Platform edge (side) | `own@2,1`, cracked `own@3,1` | As the wall's, one step darker, so that a platform is told from a wall |
| Ramp | rising east or west `own@4,1`, north or south `own@5,1` | Planks with cross battens. Built from the blocks *Wedge low* and *Wedge high*, two cells for a level |
| Floor | `kit@2,2`, cracked `3,2`, `4,2`, `4,3`, small stones `2,3`, broken `3,3` | The kit's |
| Dark floor | `kit@2,4`, broken `3,4`, `4,4` | The kit's, for rooms of another kind |
| Round pattern, four tiles | `kit@15,6`, `16,6`, `15,7`, `16,7`; worn two rows lower | The kit's, for the middle of a room |
| Stairs down, going east | treads `own@0,2`, `own@1,2`, `own@2,2`, each darker; sides `own@2,1`; shaft `own@2,0`; rim `own@1,1` | A real hole, 3 x 2 cells: *Stairs* blocks on the levels -1, -2 and -3 between walls of cubes, and no floor tile above. Tiles do not turn with a block, so another direction needs its own treads |

![The stairs down: before them, and on them](images/09_stairs.png)

## 5. Shape and readability

- **Brightness says what matters:** heroes, pickups and doors use the kit's brightest colors, the floor never does.
- What gives points is gold, food is red or brown, power-ups blue or violet. Pickups float by 1 pixel and glint.
- What hurts is white and pointed, or glows orange.
- **Buildings** are 2 x 2 cells and 2 high, dark at the door, so that one sees where enemies come out. Three
  pictures each (whole, cracked, half broken) and a heap that stays. Each monster has its own: burrow for rats, hut for
  goblins, barracks for orcs, shrine for shamans.

### The barbarian

The kit has an archer, a knight and a mage, no barbarian. `tools/make_art.py` makes one from the
knight: skin for steel, a blond crest for the red one. His thrown axe is ours.

![Archer, knight, barbarian and mage](images/00_heroes.png)

### Strains

Color by **turning the hue**, not by multiplying a tint: green goblins multiplied by red or blue
become a dark mud (left half), with the hue turned they are red, blue, gold and violet (right half).

![Left: multiplied tint. Right: hue turned](images/00_tint_and_hue.png)

| Strain | Hue, in turns | Saturation | Size | Also |
|---|---|---|---|---|
| Young | 0 | 0.6 | 0.75 | |
| Common | 0 | 1 | 1 | |
| Cave | +0.25, blue | 1 | 1.25 | |
| Fire | -0.28, orange | 1.1 | 1.25 | Small orange light |
| Giant | +0.45, violet | 0.8 | 2 | Steps shake the picture a little |
| King | -0.18, gold | 1.1 | 3 | A crown (ours) |

**The rat is gray and has hardly a hue to turn.** It takes a tint, which works on gray: Young `#d9d9d9`, Cave `#73b3ff`,
Fire `#ff8c4d`, Giant `#cc80ff`, King `#ffd959`.

The hue comes from our shader `shaders/strain.shader`; its *Flash* makes a monster white when it is hit.

## 6. Animation and effects

| What | Frames |
|---|---|
| Heroes and monsters, in each direction | idle 4, walk 6, attack 4, hurt 2, death 8 |
| Torch fire | 8 |
| Doors / wide doors | 4 / 6 |
| Chest, lever | 4 |
| Spikes | 6 |
| Thrown axe, sword | 4, turning (ours) |
| Dust, stones, sparks, sparkle | particles of 1 to 2 pixels, 0.3 to 0.6 s |

- Hit: white for 0.08 s, then the two *hurt* frames. Camera shake at most 2 pixels, and only for buildings, giants and bombs.
- Torches flicker by up to 16 % below full brightness, never in reach: the edge of what is seen must not tremble.

## 7. UI and fonts

- **Font:** the kit's `TinyFontCraftpixPixel.otf`, capitals, digits and basic punctuation only. Sizes are
  multiples of its pixel grid. No accents, so texts are English only.
- **Panels:** the kit's dark blue window frame, 16 x 16 nine-slice; each player's panel has the frame in the
  player's color. **Buttons:** green for the main choice, gray for back, red for quitting.
- **Bars:** the kit's red bar for health. **Icons** 10 x 10: key, heart, sword, shield, boot, star, skull, cup, pause, music.
- Title: the kit's logo plate (194 x 64) with our letters.

## 8. Audio

The kit has none. `tools/make_audio.py` makes the sounds and the music, as in the other examples:

- **Sounds:** short and dry, 0.05 to 0.6 s, mono 44.1 kHz; each of the four weapons and monsters has its own.
  What is heard often (hits, voices) differs a little in pitch each time; a larger monster is deeper.
- **Echo:** one room echo for all effects, so the dungeon sounds like one place.
- **Music:** low and slow, square and triangle waves and a drum; 90 beats a minute in the cellars, 120 for the King.
  Loops of 30 to 60 s. `title`; `cellars`, `halls` and `depths` for three levels each; `king` from when he wakes; and two that are
  heard once, `over` and `won`.

## 9. Asset list

All of it on one page: the scene `art`.

![Everything beside each other](images/03_art.png)

| From the kit | |
|---|---|
| Archer, knight, mage; rat, goblin, orc, shaman | One sheet each: `Character1..3.png`, `Enemy1..4.png`, in `art/craftpix/` |
| Doors, wide doors, chests, lever, spikes, fire, blood | Strips, in `art/craftpix/` |
| Floors | `Tileset.png`, as `textures/dungeon/kit_color.png` |
| Crates, pots, rubble, tables, chairs, shelves, racks, torch, candle, web, book; arrow, fireball, shadow | `Objects.png`, `Objects_small_details.png`, `Character_details.png`, in `textures/things/` |
| Window frames, buttons (also as bars), icons, logo plate | Four sheets in `textures/ui/` |
| Font | `fonts/tiny.otf`. Its G looks almost like its C; no accents and no `# $ % & @` |

| Ours, whole sheets | Made by |
|---|---|
| `art/own/barbarian.png`, 8 x 15 frames as the knight's | `tools/make_art.py` |
| `textures/dungeon/own_color.png` and `own_normal.png`: faces of walls, columns, platforms, ramps, stairs | the same |
| `textures/buildings/`: four buildings in four states | the same |
| `textures/things/own_color.png`: food, two potions, whetstone, shield, quiver, boots, lantern, star, map, key, coins, treasure; axe and sword in four quarter turns; gravestone, crown, player ring, a torch to pick up | the same |
| `textures/touch/`: stick and round button for touch screens | the same |
| All sounds and music | `tools/make_audio.py` |
| `audio/sfx/` and `audio/music/`, all computed, nothing recorded | `tools/make_audio.py` |

License of the kit: CraftPix's file license, `license.txt` beside the copied files.
