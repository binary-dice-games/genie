# Platformer — Art Guide

What every asset must look and sound like, precise enough to make a new one
that fits.

## 1. Direction

Bright, simple pixel art with a dark outline: toy-like characters in rooms of grass, wood
and metal, against calm patterned wallpaper. The art is CraftPix's *Free Simple Platformer Game
Kit*; what we add must look as if it came with it.

## 2. Technical rules

- **Scale:** 1 pixel is 1 world unit; tiles 16 x 16; characters 32 x 32, enemies 48 x 48 with
  their feet on the bottom edge of the frame, flag 48 x 48, cup 64 x 64, gems 16 x 16.
- **Outline:** 1 pixel, `#211f30`. Light from the upper left.
- **Filter** nearest; **pivot** bottom middle; no normal maps, ambient light only.
- **Facing:** most characters look right, the cannon and the licker left; each prefab says which, and
  scripts mirror the picture.
- **Strips:** frames side by side, left to right, 20 frames a second.
- **The kit's files are never edited.** They keep their names in `art/craftpix/`. Its folder has
  gaps in the numbers of single tiles; use `Tileset.png`.

## 3. Palette

Take colors from the kit's own `5 GUI/Palette.png`. Most used:

| Color | Hex | Used for |
|---|---|---|
| Night | `#211f30` | Outline, inside of metal pillars, panels |
| Brick reds | `#a14744`, `#b96e54`, `#963f3e` | Earth, wood, crates |
| Greens | see the file | Grass (cool and warm), Meadow |
| Greys and blues | `#afbbc3`, `#858d99`, `#62677a` | Metal, Factory |
| Gold | see the file | Coins, stars, flag, titles |
| White | `#ffffff` | Flash when something is hit |

## 4. Tops and sides

The kit is drawn flat: it has only fronts. In perspective the other faces show, so each material
gets a tile for them. Sides use tiles of the kit; the **tops are ours**, since an earth or crate
front lying on the floor looks wrong. Numbers are column, row: fronts and sides in `Tileset.png`,
tops in `art/own/floors.png`.

| Front | Sides | Top |
|---|---|---|
| Cool grass on checked earth (0-2, 0-2) | checked earth without edge (1, 1) | meadow with white flowers (0-3, 0) |
| Warm grass on striped earth (6-8, 0-2) | striped earth (7, 1) | meadow with yellow flowers (0-3, 1) |
| Orange crates (6-10, 8-10) | the crate itself (7, 9) | lid with golden boards (0, 2); plain lid (1, 2) |
| Grey blocks (0-4, 4-6) | the block itself (1, 5) | block with a square recess (2, 2) |
| Metal plates (12-15, 0-2) | plate (12, 1) | riveted plate (3, 2) |
| Stone pillar (6-8, 4-6) | its dark inside (7, 5) | light slabs, in pairs (0-1, 3) |
| Striped machine (0-2, 8-10) | its dark inside (1, 9) | tread plate (2, 3); with a warning stripe at the edge (3, 3) |
| Green gems (12-15, 4-6) | the small gem (12, 5) | cut stone (0, 4) |
| Thin planks: wood, metal, gem (12-14, 8-10) | none, too thin | boards (1, 4), grating (2, 4), small gems (3, 4) |

![Every top above its front](images/01_floor_tiles.png)

- Tops are 16 x 16 and repeat in both directions. Grass has no outline and four variants, one of
  them without flowers; blocks keep the outline, so that each is counted at once.
- They are drawn pixel by pixel by `tools/make_art.py`, in the kit's colors, with the light from
  the upper left and the details of the front: the same flowers, studs, stripes and gold.
- Sides are one step darker than fronts, so that the edge of a block is read at once.

## 5. Shape and readability

- **What the hero can touch is in full color.** Far rows are tinted towards the wallpaper, 25 %
  and 45 %; front rows are nearly black.
- Coins and stars are gold and turn; nothing else in a level does both.
- What hurts is white and pointed, or red. What helps is gold.
- Background patterns: 1 (blue stripes) for Factory, 4 (green diamonds) for Meadow, 5 for the menu.

## 6. Animation and effects

| What | Frames |
|---|---|
| Hero | idle 11, run 12, jump 1, fall 1, hit 7; appear and disappear 7 each, 96 x 96 |
| Enemies | idle 6 to 11, walk or run 12, hit 5, attack 7 to 12 |
| Coins, gems, stars, flags, traps | 7 |
| Boxes | hit 3, break 1 (four corner pieces fly apart) |
| Dust, sparkle, confetti | particles, 2 to 3 pixels, 0.3 s |

## 7. UI and fonts

- Panels: the kit's four frames from `Interface/Tileset.png` (green, metal, wood, factory), 48 x 48
  with 16-pixel borders. Menus use wood, Factory's HUD metal.
- Buttons: green for the main choice, blue for level numbers, grey for back, red for quit.
- Icons 17 x 17, white: coin 4, star 5, lock 6, lives 8, retry 14, pause 15, sound 17 and 18,
  cup 22, check 23, settings 28.
- Touch controls, drawn by `tools/make_art.py`: round, a white ring between two dark ones so that they show
  on any background, and see-through inside. The held button is blue. One pixel of the art is two of the window, as
  for the rest of the interface.
- Font: genie's *GenieSpritePx*, in multiples of 10 pixels. The kit's letters are only a picture.

## 8. Audio

Short chip sounds, one voice; WAV, 44.1 kHz, mono, peaks at -6 dB. Music: two or three voices, loops
of 30 to 60 seconds, `.ogg`, quieter than the effects.

## 9. Asset list

| Asset | Where | Origin and license | Status |
|---|---|---|---|
| Characters, enemies, objects, traps, tiles, backgrounds, interface, 4 Tiled maps | `art/craftpix/` | [CraftPix, Free Simple Platformer Game Kit](https://craftpix.net/freebies/free-simple-platformer-game-kit-pixel-art/); its `License.txt` only points to [craftpix.net/file-licenses](https://craftpix.net/file-licenses/) | license confirmed, below |
| Tops of ground, blocks and planks | `art/own/floors.png` | Made for this game with `tools/make_art.py` | done |
| Sounds, music | `assets/audio` | Made for this game with `tools/make_audio.py` | done |
| Controls for touch screens | `assets/textures/touch` | Made for this game with `tools/make_art.py` | done |
| Dot of the particles | `assets/textures/effects` | Made for this game with `tools/make_art.py` | done |
| GenieSpritePx | game | The engine's demo | there |

**License.** `examples/` may only hold assets we may publish. The project's owner has confirmed that
the CraftPix license allows the kit in this public repository and in the published game.
