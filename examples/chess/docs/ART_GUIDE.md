# Chess — Art Guide

What every asset looks and sounds like, and where it comes from. The board, the
pieces and the markers are from an art pack; the interface, the mouse cursors
and the sounds are drawn by `tools/make_art.py`.

## 1. Direction

A cosy evening game: warm wood and lamplight on the table, a dark violet room
around it. Chunky, hand-placed pixels; no gradients, no anti-aliasing.

## 2. Technical rules

- **Scale:** the game is 1280 x 720 and shows 640 x 360 world units, 2 pixels
  each. A square is 32 units.
- **Pieces:** the pack's 64 x 64 images at 32 units, so one image pixel is one
  screen pixel. The pivot, (32, 58), is the middle of the foot. It stands
  on the middle of the square, and the shadow starts there.
  They are upright in every view.
- **Kings of the result screen:** the pack's 181 x 181 images, which stay sharp
  when the animation enlarges them. Pivot (90, 172), the foot.
- **Board:** tiles of 32 x 32 at 32 units. See section 3.
- **Filtering:** nearest. No normal maps. A directional light from the
  player's right makes the pieces cast soft shadows, so do not draw any.
- **UI frames:** 12 x 12 with a border of 3, stretched in the middle.
- **Mouse cursors:** 16 x 16, enlarged twice by their `.meta`.
- **Screen:** a slightly curved arcade monitor (`postfx/crt_arcade`): one
  scanline for each image pixel, which darkens the picture a little. Judge
  colors with it on.
- **File names:** `<image>_color.png` in the folder of its atlas. The atlas and
  its pivots and borders are in `assets/textures/<folder>.meta`.

## 3. The board

Every board has the same 26 tiles, so any of them can take another's place. A
tile fills one cell of the scene's grid, 32 x 32:

| Tiles | What |
|---|---|
| `light`, `dark` | The squares, 8 x 8, in turn. a1 is dark |
| `frame_<side>`, `frame_<corner>` | The frame, a ring of 10 x 10 around the squares |
| `mark-a` ... `mark-h`, `mark-1` ... `mark-8` | The coordinates, on the frame |

![The eight boards](images/11_boards.png)

- The band of the frame is 17 pixels wide, on the side of its tile that touches
  the squares; the rest of the tile is empty.
- The pack's corners have four arms, for frames that meet each other.
  `tools/import_art.py` cuts the two that would stick out, and moves the letters
  and numbers from the middle of their tile to the middle of the band.

## 4. Palette of the interface

| Color | Hex | Used for |
|---|---|---|
| Night | `#1d1726`, `#2a2233` | Room, panels |
| Plum | `#5a4260`, `#7a5a78` | Buttons, hover |
| Lamp | `#f2b632`, `#f7d487` | Titles, chosen buttons, crown |
| Paper | `#f7e8c8`, `#d2ab74` | Texts, mouse cursors |

## 5. Shape and readability

- The six pieces must be told apart by silhouette alone, also at half size, as
  the captured pieces show them.
- Both sides must stand out on the light and the dark squares of every board.
- Markers go under the pieces and must be seen around them.

## 6. Animation and effects

Pieces do not animate by frames: scripts slide and hop them, and
`animations/result.animation` moves the kings, the crown and the title. The
hourglass cursor is eight frames, six of falling sand and two of turning over.

## 7. UI and fonts

`GenieSpritePx`, a pixel font of the engine's demo, in multiples of its base
size. Texts are ivory, headings lamp yellow, disabled texts grey.

## 8. Audio

Dry and close, as if the pieces were on a real table; nothing louder than the
capture. Effects are mono WAV, music is OGG and must loop without a gap. Peaks:
hover -16 dB, clicks -7 dB, moves -3 dB, music -5 dB.

## 9. Asset list

| Asset | Files | Origin |
|---|---|---|
| Boards (8) | `textures/board-<board>/`, `tilesets/<board>.meta` | Pack |
| Pieces (16 sets of 12) | `textures/pieces/<set>-<side><piece>_color.png` | Pack, 64 x 64 |
| Kings (16 pairs) | `textures/kings/<set>-<side>k_color.png` | Pack, 181 x 181 |
| Markers | `textures/markers/{thin,bold}-{selected,legal_move,capture,last_move}_color.png` | Pack |
| Pictures for the settings | `textures/previews/` | Put together from the pack |
| Frames, buttons, crown, menu background | `textures/ui/` | `tools/make_art.py` |
| CRT effect | `postfx/crt*` | The engine's demo; 360 lines, lighter |
| Mouse cursors | `cursors/{arrow,hand}.png`, `cursors/wait/` | `tools/make_art.py` |
| Sounds, music | `audio/` | `tools/make_art.py` |
| Font | `fonts/GenieSpritePx.ttf` | The engine's demo |

`<side>` is `w` or `b`; `<piece>` is `p`, `r`, `n`, `b`, `q` or `k`.

**The pack** is *Chess* by PulsarCP, <https://pulsarcp.itch.io/chess>, with 100
sets of pieces and 110 boards. Its files are the author's: their terms are on
that page, and a game that reuses them should read them there.
**Our own art and sounds** were made for this example and may be used freely.

**To change what is in the game:** edit the lists in `tools/import_art.py` and
run it on the pack's folder, put the same names in `scripts/chess/looks.py`, and
rebuild the assets. Only the pack's 11 boards that have a frame can be used, and `arctic` has a thinner one.
