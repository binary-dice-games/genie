# Mouse cursors

A `.cursor` asset is a picture for the mouse cursor, or an animation, with its
**hotspot**: the pixel that points. A game shows it in place of the system's
cursor from Python or C++.

## Making one

Put a PNG, or a folder with one PNG per frame, in `assets/`, and a `.meta`
next to it:

```json
{"toolchain": "cursor", "sources": [{"role": "images", "path": "wait"}],
 "hotspot_px": [8, 8], "scale": 2, "frame_rate": 6, "loop": true}
```

This `assets/cursors/wait.meta` bakes `assets/cursors/wait/*.png` into
`cursors/wait.cursor`.

| Key | Meaning | Default |
|---|---|---|
| `hotspot_px` | `[x, y]` of the pixel that points, from the top left of the image as drawn (before `scale`). | `[0, 0]` |
| `scale` | 1 to 8: enlarges pixel art, each pixel to a square. | 1 |
| `frame_rate` | Frames per second of an animation, as for an animated sprite. | 8 |
| `loop` | `false`: stops at the last frame. | `true` |

The frames play in the order of their names (`wait_01.png`, `wait_02.png`,
...), have the same size and at most 256 x 256 pixels after `scale`; 32 x 32 is
the usual size of a cursor. The Assets panel shows the first frame.

## Using it

```python
import genie

genie.cursor.set('cursors/wait.cursor')
genie.cursor.path               # 'cursors/wait.cursor'; '' is the system's
genie.cursor.mode = 'Sprite'    # who draws it (below)
genie.cursor.reset()            # the system's cursor
```

The file loads in the background and the last cursor stays until it is there; if
there is no such file, the error is in the log. Calling it every frame with
the cursor in use costs nothing and does not restart its animation. The cursor
stays when the scene changes.

In C++ the same is in the session's `cursor_manager`:

```cpp
ctx.cursor_manager->set_cursor("cursors/wait.cursor");
ctx.cursor_manager->set_mode(genie::cursor_mode::sprite);
ctx.cursor_manager->reset_cursor();
```

The game's cursor shows only over the game: the whole window of the player,
and the Game panel while playing in the editor, where Stop brings the system's
cursor back.

## Who draws it

| `genie.cursor.mode` | |
|---|---|
| `'None'` | There is no cursor, e.g. while a gamepad plays. |
| `'System'` | The operating system draws it over the finished picture. The default: it follows the mouse without delay, however slow the game. |
| `'Sprite'` | The engine draws the `.cursor` asset into the picture, before the camera's post effects. |

A project starts in the mode of its `genie.project`, and Stop goes back to it:

```json
"settings": {"cursor": {"mode": "Sprite"}}
```

**Use `Sprite` with an effect that moves the picture**, such as a CRT's curved
glass or a wave. The effect moves the cursor as it moves the button under it, so
what the cursor points at is what a click hits; the system's cursor would be off
by as much as the picture is bent. Good to know:

- It has the size the system would give it, also with an internal resolution,
  and is not lit. Every effect and the camera's tint change it.
- It moves once per frame, so a slow game has a slow cursor.
- Without a `.cursor` asset there is no picture to draw, and the system's cursor
  shows.
- Over something on a layer with **After Post-Processing**, which effects do not
  move, it is drawn after them too, so it is never behind the HUD.
- A finger on a touch screen has no cursor and touches the picture as shown: under a
  bent picture, touches near the edges are a little off.
- Screenshots show it. They do not show the system's.

The chess example uses three cursors, an arrow, a hand over what can be clicked
and an animated hourglass, drawn as sprites under its curved screen
(`examples/chess/assets/scripts/chess/pointer.py`).
