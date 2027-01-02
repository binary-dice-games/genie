# Platforms

A game can use other settings on a phone, in the browser or on a weak
computer. The engine finds out at startup what it runs on, describes it with
**tags**, and merges the matching groups of the project's `"platforms"` over
its `"settings"`.

```json
{
  "settings": {
    "video": { "width": 1280, "height": 720 },
    "render": { "fps": 60 }
  },
  "platforms": {
    "mobile": { "video": { "fit": "expand" } },
    "touch":  { "controls": { "overlay": true } },
    "low":    { "render": { "shadow_quality": "off", "post_processing": false } }
  }
}
```

A group holds the same keys as `"settings"`, only those that differ. A tag
that does not exist is an error when the project opens.

## Tags

| Tags | Meaning |
|---|---|
| `desktop`, `mobile` | A computer, or a phone or tablet (in its browser too). |
| `windows`, `linux`, `macos`, `android`, `ios`, `browser` | The system. A game in a phone's browser is `browser` and `mobile`, not `android`. |
| `touch` | The main pointer is a finger. A laptop that also has a touch screen is not `touch`. |
| `low`, `medium`, `high` | How powerful the device is. |

When several groups set the same key, the later row of this table wins.
Above them all come the `--config` file and then the command line.

The quality is a guess from the number of cores and the memory: 2 cores or
less than about 4 GB (3 GB on a phone) is `low`; a phone, up to 4 cores or less
than about 8 GB is `medium`. It does not measure the graphics card, and some
browsers do not tell their memory. Players can set it with `--platform=low`.

The tags are read once at startup; the settings do not change while the game
runs. (The engine has builds for Windows, Linux and the browser; the other
systems' tags are ready for ports.)

## Trying another platform

`--platform` runs as if on another platform, in the editor too:

```sh
genie --mode=game --platform=android            # a phone: mobile, touch, medium
genie --mode=game --platform=browser,mobile,low
genie --platform=low                            # this computer, but weak
```

In the browser it goes into the address: `genie.html?platform=low`. While a
touch screen is simulated the mouse acts as one finger.

## Settings worth changing

| Key | Default | Meaning |
|---|---|---|
| `video.width`, `video.height` | 1280, 720 | The screen the game is made for: window size and picture ratio. |
| `video.fit` | see below | `"keep"`: the game's ratio, with black bars. `"expand"`: fill the screen; the camera always frames what it does at the game's ratio, and more on the longer axis (scripts ask how much with `genie.camera.view_size`). |
| `render.fps` | 60 | Frame rate cap. |
| `render.shadow_quality`, `render.shadow_scale` | `"soft"`, 0.5 | [Shadows](shadows.md): `"off"`, `"hard"`, `"soft"`. |
| `render.occlusion_quality` | `"soft"` | [Light occlusion](occlusion.md). |
| `render.ambient_occlusion` | true | [Tilemap ambient occlusion](tilemaps.md#ambient-occlusion). |
| `render.texture_filter` | `"Auto"` | [Texture filtering](texture_filtering.md): `"Nearest"`, `"Linear"`, `"PixelArt"`; `"Auto"` leaves it to each atlas. |
| `render.post_processing` | true | `false`: cameras draw no [post effects](post_processing.md). HDR, tone mapping and the internal resolution stay. |
| `render.max_resolution` | 0 | The most pixels a game view's shorter side is rendered with; the picture is scaled up to the screen. 720 about halves the work of the graphics card on a 1080 pixel screen. In a browser a view is measured in CSS pixels, so a phone is mostly below the limit already. 0: no limit. A camera with an internal resolution keeps its own. |
| `controls.*` | off | [Touch controls](#touch-controls). |

`render.post_processing` turns off every effect, also those that are part of
the game, such as fog of war. A game with such effects should disable single
slots from a script instead (`genie.platform.quality`).

Without `video.fit` the player-only build (the browser's) keeps the ratio, and
the full build fills the window.

## Touch controls

This is the quick way: plain controls from the settings, in every scene. To give them
your own pictures and place them in the game's interface, use the
[touch controls of the game UI](game_ui.md#touch-controls); do not use both for the
same action.

On-screen sticks and buttons that drive [input actions](../spec/12_input/DESIGN.md),
so a game made for keyboard or gamepad works on a phone without changes:

```json
"settings": {
  "controls": {
    "sticks":  { "move": { "action": "Player/Move" } },
    "buttons": {
      "jump": { "action": "Player/Jump", "label": "A" },
      "fire": { "action": "Player/Fire", "label": "B", "x": 0.4, "y": 0.15 }
    }
  }
},
"platforms": { "touch": { "controls": { "overlay": true } } }
```

| Key | Default | Meaning |
|---|---|---|
| `overlay` | false | Show the controls. |
| `opacity`, `scale` | 0.35, 1 | For all of them. |
| `sticks`, `buttons` | | The controls by name. A platform's group can change one, or remove it with `null`. |

Each control:

| Key | Default (stick / button) | Meaning |
|---|---|---|
| `action` | required | `"<map>/<action>"`, or an action's name in any map. |
| `corner` | `bottom_left` / `bottom_right` | The corner it is placed from; also `top_left`, `top_right`. |
| `x`, `y` | 0.27, 0.27 / 0.17, 0.17 | From that corner to its centre. 1 is the short side of the view. |
| `size` | 0.34 / 0.17 | Its diameter, in the same unit. |
| `label` | | Buttons: the text on it. |
| `value` | 1 | Buttons on an axis action: the value while held, e.g. -1 for left. |

- Several fingers can hold several controls. A finger on a control is no
  touch, gesture or click for the rest of the game.
- A control shows only while its action exists in an enabled action map.
- They hide while a UI panel is open, while a gamepad is in use (unless a
  [local player](input.md#local-players) has the device `touch`), and after
  `genie.input.show_touch_controls(False)` (menus, cutscenes).
- They stay inside the screen's safe area (notches).
- While the first finger holds a control, the next one beside them is the pointer
  (`mouse_left`, the game's UI, clicks in the world). There is one pointer at a time.

## In scripts

```python
import genie

if genie.platform.mobile:
    self.hint = 'Tap to jump'
if genie.platform.quality == 'low':
    self.camera.set_effect_enabled(2, False)
self.max_enemies = genie.platform.setting('game.max_enemies', 20)
```

`genie.platform` has `os`, `mobile`, `touch`, `quality`, `cpu_cores`,
`memory_mb` (0: unknown), `tags` and `has(tag)`. `setting(path, default)` reads
a setting with the platform's values applied: `video.*`, `render.*`, `audio.*`,
`controls.*`, and `game.*`, which the engine leaves to the game:

```json
"settings":  { "game": { "max_enemies": 40 } },
"platforms": { "low": { "game": { "max_enemies": 15 } } }
```

C++ code uses `platform::current()` (`src/platform/platform.hpp`) and
`config::get_as()`.
