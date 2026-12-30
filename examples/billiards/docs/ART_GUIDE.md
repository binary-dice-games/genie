# Billiards — Art Guide

What every asset looks and sounds like, and the sizes the final art needs. Status:
**approved**. Everything starts as placeholder art, drawn by
`tools/make_art.py`; the user's art then replaces it file by file, with the **same
names and sizes**, so that no scene or script changes.

## 1. Direction

A quiet pool hall at night: one lamp over the table, dark wood, deep cloth, shining
balls, everything around it in the dark. Smooth and clean, not pixel art. The balls
are the brightest things on the screen.

## 2. Technical rules

- **Scale:** the game is 1280 x 720 and shows a world unit as 7 pixels. A ball is 4
  units, 28 pixels. **Draw everything at twice that size** (14 pixels a unit), so that
  it stays sharp in a window of 2560 x 1440.
- **View:** straight from above. Nothing shows its side.
- **Filtering:** linear, with soft edges and transparent backgrounds (PNG, 8 bits a
  channel, not premultiplied).
- **Light:** from the upper left. The engine shades the balls; do not paint light or
  shadow on their pictures. Table and cue may have their shading painted.
- **File names:** `<image>_color.png` in the folder of its atlas. The balls' pictures
  are plain files, not part of an atlas, because the shader reads them.

## 3. The balls

A ball is drawn by the shader from a **flat picture wrapped around the sphere**, like a
world map around a globe (*equirectangular*). One PNG of **256 x 128** for each ball:

```
        0         64        128        192       256
      0 +---------+---------+---------+---------+
        |              white (stripes)          |   <- top of the ball
     32 |- - - - - - - - - - - - - - - - - - - -|
        |  color     ( 9 )    color     ( 9 )   |   <- the stripe, 60 pixels high
     96 |- - - - - - - - - - - - - - - - - - - -|      around the middle
        |              white                    |   <- bottom
    128 +---------+---------+---------+---------+
                    x = 64              x = 192
```

- **Two number discs**, centred at (64, 64) and (192, 64): opposite sides of the ball.
  A disc is 40 pixels wide, white, with a black number. At the middle height nothing is
  distorted.
- **Solids:** the whole picture in the ball's color. **Stripes:** white, with a band of
  the color, from y = 34 to y = 94. **8:** black. **Cue ball:** ivory with a small red
  dot at each disc's place, without which nobody would see it roll.
- The left and right edges meet: they must match. The top and bottom rows are one point
  each: keep them in one color.
- Only half of the picture shows at once, on 28 pixels: bold shapes, no fine detail. The
  number must be readable when it faces the player.

| Balls | Color | Hex |
|---|---|---|
| 1, 9 | yellow | `#f2b61d` |
| 2, 10 | blue | `#1f4fb5` |
| 3, 11 | red | `#cf2a27` |
| 4, 12 | purple | `#5a2d82` |
| 5, 13 | orange | `#ee6c1a` |
| 6, 14 | green | `#14733f` |
| 7, 15 | maroon | `#7a1f2b` |
| 8 | black | `#17161a` |
| Cue ball, discs, stripes' white | ivory | `#f6f0e0` |

## 4. The table

The playing area is 1008 x 504 pixels in the game, the whole table 1120 x 616. In the
files, at twice the size:

| Image | Size | What |
|---|---|---|
| `cloth` | 2240 x 1232 | Cloth and **cushions**, head line and foot spot, in **light grey**: the setting's color is multiplied with it |
| `rail` | 2240 x 1232 | Wood and metal corners. **Transparent** over the playing area and over the openings of the pockets |
| `pocket` | 128 x 128 | The dark hole, under the rail |

- The edge of the cushion, where a ball bounces, must be exactly on the border of the
  playing area: 112 pixels from every side of the image.
- The middles of the pockets lie outside the playing area: 42 pixels behind the middles of
  the long sides, and 14 pixels to the side and 14 up or down from the corners. A pocket's opening is about 2 balls wide, 112 pixels in the file.
- The placeholder draws these lines in `images/table_template.png`, to lay under new art.

## 5. Palette

| Color | Hex | Used for |
|---|---|---|
| Night | `#0f1216`, `#1a1f26` | Room, panels |
| Cloth | `#1f7a4d`, `#256a9c`, `#9c2f35`, `#5a6068` | Green, blue, red, grey |
| Wood | `#4a2a18`, `#6e4124` | Frame, cue |
| Brass | `#d9a441`, `#f4d58a` | Titles, highlighted player, chosen buttons |
| Chalk | `#eef2f5`, `#9aa7b3` | Texts, preview lines |
| Warning | `#e5484d` | Fouls, a forbidden ball, full strength |

## 6. Shape and readability

- Solids and stripes must be told apart at once, also when no number shows: the stripe
  is wide enough to be seen from every side.
- The preview is thin and pale, above the cloth and below the balls. It must be seen on
  all four cloths.
- Each ball has a soft shadow, down and right, on the cloth; it is a sprite of its own.

## 7. Animation and effects

| What | How |
|---|---|
| Rolling | The shader; no frames |
| Cue | Draws back with the mouse, strikes in 2 or 3 frames, fades in 0.2 s |
| Raised cue | Drawn shorter, by the cosine of its angle |
| Falling ball | Shrinks to 60 % and darkens in 0.25 s, moving to the middle of the pocket |
| Message | Fades in 0.15 s, stays 1.5 s |
| Result | 3 s: the table darkens, the 8 rolls in, title, trophy, confetti |

No post effect at first. *Bloom* on the highlights can be tried in the last step.

## 8. UI and fonts

The font is Karla (SIL Open Font License), readable at 18 pixels. Panels are dark with round corners and a thin brass line; frames are drawn once
at 48 x 48 with a border of 16 and stretched in the middle. Headings brass, texts chalk,
disabled texts grey.

## 9. Audio

Dry and close. The click of two balls is the sound of the game: short, bright, clean.
Effects are mono WAV of one hit at full strength (the game lowers the volume), music is
OGG and must loop without a gap. Peaks: hits -3 dB, interface -10 dB, music -8 dB.

## 10. Asset list

All in this game's `assets/`. `placeholder` = by `tools/make_art.py`, our own, free to
use.

| Asset | Files | Size | Origin and license | Status |
|---|---|---|---|---|
| Ball pictures (16) | `textures/balls/ball_{0..15}.png`, 0 is the cue ball | 256 x 128 | placeholder, then the user's | placeholder in the game |
| Table | `textures/table/{cloth,rail,pocket}_color.png` | section 4 | placeholder, then the user's | placeholder in the game |
| Cue, its tip at the right end | `textures/table/cue_color.png` | 840 x 32 | placeholder, then the user's | placeholder in the game |
| Shadow, ghost ball, the shape a ball is drawn on | `textures/table/{shadow,ghost,ball}_color.png` | 80 x 80, 64 x 64, 64 x 64 | placeholder | placeholder in the game |
| Dash of the preview, called pocket | `textures/table/{dash,called}_color.png` | 32 x 8, 160 x 160 | placeholder | placeholder in the game |
| Dot on the large cue ball, arc and handle of the angle | `textures/table/{dot,arc,handle}_color.png` | 20 x 20, 128 x 128, 24 x 24 | placeholder | placeholder in the game |
| Panels, buttons, strength bar | `textures/ui/` | section 8 | placeholder, then the user's | placeholder in the game |
| Trophy, confetti | `textures/ui/{trophy,confetti}_color.png` | 256 x 256, 16 x 16 | placeholder, then the user's | placeholder in the game |
| Mouse cursors: arrow, hand | `cursors/` | 32 x 32 | placeholder | placeholder in the game |
| Effects (section 8 of the GDD) | `audio/sfx/{cue,ball,cushion,pocket,foul,chime,win,hover,click}.wav` | under 2 s | placeholder, synthesised | placeholder in the game |
| Music | `audio/music/{menu,game}.ogg` | about 60 s | placeholder, synthesised | placeholder in the game |
| Font | `fonts/Karla-Regular.ttf` | | Karla by Jonathan Pinhorn, SIL Open Font License (`fonts/OFL.txt`) | in the game |

For the user's art, the license or the permission to publish it with this repository
goes into this table and into the `.info` files.
