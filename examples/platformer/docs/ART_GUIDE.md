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
gets a tile for them. Numbers are column, row in `Tileset.png`.

| Front | Sides | Top |
|---|---|---|
| Cool grass on checked earth (0-2, 0-2) | checked earth without edge (1, 1) | **new:** cool grass from above |
| Warm grass on striped earth (6-8, 0-2) | striped earth (7, 1) | **new:** warm grass from above |
| Orange crates (6-10, 8-10) | the crate itself (7, 9) | the crate itself |
| Grey blocks (0-4, 4-6) | the block itself (1, 5) | the block itself |
| Stone pillar (6-8, 4-6) | its dark inside (7, 5) | its dark inside |
| Metal plates (12-15, 0-2) | plate (12, 1) | plate |
| Green gems (12-15, 4-6) | the small gem (12, 5) | the small gem |

- Sides are one step darker than fronts, so that the edge of a block is read at once.
- The two new grass tiles are 16 x 16, without outline, repeating in both directions, and are
  drawn from the kit's flowers and greens by `tools/make_art.py` into `art/own/`.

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
- Font: genie's *GenieSpritePx*, in multiples of 10 pixels. The kit's letters are only a picture.

## 8. Audio

Short chip sounds, one voice; WAV, 44.1 kHz, mono, peaks at -6 dB. Music: two or three voices, loops
of 30 to 60 seconds, `.ogg`, quieter than the effects.

## 9. Asset list

| Asset | Where | Origin and license | Status |
|---|---|---|---|
| Characters, enemies, objects, traps, tiles, backgrounds, interface, 4 Tiled maps | `art/craftpix/` | [CraftPix, Free Simple Platformer Game Kit](https://craftpix.net/freebies/free-simple-platformer-game-kit-pixel-art/); its `License.txt` only points to [craftpix.net/file-licenses](https://craftpix.net/file-licenses/) | **license to be read by the user, below** |
| Tops of grass | `art/own/` | Made for this game | to do |
| Sounds, music | game | Made for this game | to do |
| GenieSpritePx | game | The engine's demo | there |

**License.** `examples/` may only hold assets we may publish. As quoted by others, CraftPix allows
its free art in any game, but not passing the *files* on so that others can use them. An `art/` folder in
a public repository would do that. The page itself could not be opened from here. Until it is read, the
kit must be taken as unfit for a public repository or release archive; the private
`genie-assets` repository exists for such art.
