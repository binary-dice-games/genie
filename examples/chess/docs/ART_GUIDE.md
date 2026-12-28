# Chess — Art Guide

What every asset must look and sound like. Everything in the game today is a
**placeholder**: the final art replaces files by name, with no change to scenes
or scripts.

## 1. Direction

A cosy evening game: warm wood and lamplight on the table, a dark violet room
around it. Chunky, hand-placed pixels; no gradients, no anti-aliasing.

## 2. Technical rules

- **Scale:** one image pixel is one world unit, shown at 2x in 1280 x 720. A
  square is 32 x 32.
- **Pieces:** 32 x 48 canvas, the foot centred at x 16 and ending at y 44. The
  pivot, (16, 38), is where the piece stands on its square. Pieces are upright
  in every view, so draw them from slightly above, never from straight above.
- **Boards:** 288 x 288: 8 x 8 squares in a frame of 16 on each side, a1 at the
  bottom left. The board lies flat and is turned and tilted by the camera: draw
  it from straight above. Coordinates go on all four sides, readable from
  white's and from black's seat.
- **Filtering:** nearest. No normal maps: the scenes have flat ambient light.
- **UI frames:** 12 x 12 with a border of 3, stretched in the middle.
- **File names:** `<image>_color.png` in the folder of its atlas. The atlas and
  its pivots and borders are in `assets/textures/<folder>.meta`.

## 3. Palette

| Color | Hex | Used for |
|---|---|---|
| Night | `#1d1726`, `#2a2233` | Room, panels |
| Plum | `#5a4260`, `#7a5a78` | Buttons, hover |
| Lamp | `#f2b632`, `#f7d487` | Titles, chosen buttons, crown |
| Ivory | `#f3e2bd`, `#dcc194` | White pieces (classic) |
| Ebony | `#453a4b`, `#2b2431` | Black pieces (classic) |
| Ice, ruby | `#d9f0f7`, `#a32a35` | White and black pieces (royal) |

## 4. Shape and readability

- The six pieces must be told apart by silhouette alone at 32 x 48, and also at
  half size, as the captured pieces show them.
- Every piece has a one-pixel outline: dark brown for white pieces, almost black
  for black ones. Both sides must stand out on the light and the dark squares of
  every board.
- Markers are white and get their color in the game: pale selection,
  dark see-through targets, red captures, yellow last move, red check.

## 5. Animation and effects

Pieces do not animate by frames: scripts slide and hop them, and
`animations/result.animation` moves the kings, the crown and the title. A piece
needs one image.

## 6. UI and fonts

`GenieSpritePx`, a pixel font of the engine's demo, in multiples of its base
size. Texts are ivory, headings lamp yellow, disabled texts grey.

## 7. Audio

Dry and close, as if the pieces were on a real table; nothing louder than the
capture. Effects are mono WAV, music is OGG and must loop without a gap. Peaks:
hover -16 dB, clicks -7 dB, moves -3 dB, music -5 dB.

## 8. Asset list

All in this game's `assets/`; nothing is shared yet. All placeholders are made
by `tools/make_placeholders.py` for this example and may be used freely.

| Asset | File | Size / length | Status |
|---|---|---|---|
| Classic set | `textures/pieces/classic-<side><piece>_color.png` | 12 images, 32 x 48 | Placeholder |
| Royal set | `textures/pieces/royal-<side><piece>_color.png` | 12 images, 32 x 48 | Placeholder |
| Winner's crown | `textures/pieces/crown_color.png` | 32 x 24 | Placeholder |
| Boards | `textures/boards/{wood,marble,garden}_color.png` | 288 x 288 | Placeholder |
| Markers | `textures/markers/{fill,select,dot,ring}_color.png` | 32 x 32 | Placeholder |
| Frames | `textures/ui/{panel,field,fill,handle,white}_color.png` | 12 x 12 | Placeholder |
| Buttons | `textures/ui/button-{normal,hover,pressed,chosen,disabled}_color.png` | 12 x 12 | Placeholder |
| Check mark | `textures/ui/check_color.png` | 12 x 12 | Placeholder |
| Menu background | `textures/ui/background_color.png` | 320 x 180 | Placeholder |
| Font | `fonts/GenieSpritePx.ttf` | | From the engine's demo |
| Piece sounds | `audio/sfx/{select,move,capture,castle,promote}.wav` | 0.1 to 1.2 s | Placeholder |
| Game sounds | `audio/sfx/{check,win,draw,join,leave}.wav` | 1 to 1.7 s | Placeholder |
| Button sounds | `audio/sfx/{hover,click}.wav` | up to 0.1 s | Placeholder |
| Menu music | `audio/music/menu.ogg` | 20 s loop | Placeholder |
| Game music | `audio/music/game.ogg` | 26 s loop | Placeholder |

`<side>` is `w` or `b`; `<piece>` is `p`, `r`, `n`, `b`, `q` or `k`.

**To replace one:** save the new file with the same name and size and rebuild
the assets. A different size also needs the pivot in `pieces.meta`, and for a
board or square size the `SQUARE` at the top of `scripts/chess/board.py`.
**To add a set or a board:** add the images, their pivots, and the name to the
choices in `scripts/chess/settings_panel.py`.
