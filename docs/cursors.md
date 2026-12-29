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
genie.cursor.visible = False    # no cursor at all
genie.cursor.reset()            # the system's cursor
```

The file loads in the background and the last cursor stays until it is there; if
there is no such file, the error is in the log. Calling it every frame with
the cursor in use costs nothing and does not restart its animation. The cursor
stays when the scene changes.

In C++ the same is in the session's `cursor_manager`:

```cpp
ctx.cursor_manager->set_cursor("cursors/wait.cursor");
ctx.cursor_manager->set_visible(false);
ctx.cursor_manager->reset_cursor();
```

The game's cursor shows only over the game: the whole window of the player,
and the Game panel while playing in the editor, where Stop brings the system's
cursor back.

Screenshots do not show the cursor: the system draws it, not the game.

The chess example uses three: an arrow, a hand over what can be clicked and an
animated hourglass (`examples/chess/assets/scripts/chess/pointer.py`).
