# Visibility: what the player can see

Viewers see along the ground until an occluder, their range or their field of
view stops them. Game logic can ask about it, and camera effects can use it
(fog of war). Design: [spec/52_visibility](../spec/52_visibility/DESIGN.md).

## Setting up

1. Add a **Vision Component** (`Viewer`) to the player. It looks along the
   object's local up.
2. Give walls an [occluder](occlusion.md): an Occluder Component, or tiles
   with the `occluder` property. Without occluders, only range and field of
   view apply.
3. Optional: a **Vision Map** on the ground tilemap, to remember what was
   seen; a **Sight Target** on things that react to being seen.

| Vision Component field | Default | Meaning |
|---|---|---|
| `range` | 400 | How far it sees, in world units. |
| `fov` | 360 | Field of view in degrees. |
| `near_radius` | 0 | Seen all around within this radius, whatever `fov`. |
| `softness` | 0 | Soft shadow edges in the drawn mask. |
| `occlusion_mask` | 1 | Which occluders block it. |
| `channel` | 1 | Bit mask: lets several viewer groups be asked separately. |
| `requires_light` | false | Sees only where the light level reaches `light_threshold`. |
| `light_threshold` | 0.1 | See above. |

An eye is blocked by the occluders of its own layer. Targets on any layer can
be seen, by world position; parallax is ignored.

On a map with levels, an eye belongs to the floor under it, like a
[light](occlusion.md#levels): on a platform it looks over the walls of the level
below, and only what stands on the platform's level stops it. Vision maps have no
levels: a cell is seen or not, whatever is stacked on it.

## Asking from scripts

```python
import genie

if genie.vision.can_see(x, y):            # any viewer of channel 1
    ...
genie.vision.why(x, y)                    # 'visible', 'out_of_range',
                                          # 'out_of_view', 'blocked', 'dark'
genie.vision.visibility_of(enemy)         # 0..1
genie.vision.line_of_sight(x0, y0, x1, y1)   # level=1: what stands on that level
genie.vision.light_level(x, y)            # how lit the point is
genie.vision.reveal(map_object, [0, 0])   # mark cells explored
genie.vision.clear()                      # forget every map (or one map)
```

`on_tick` reads the last drawn frame's state, `on_late_tick` this frame's;
`genie.vision` queries always use current positions.

## Sight Target

Tracks whether its object is seen (floor point and footprint corners) and calls
`on_became_visible()` / `on_became_hidden()`.

| Field | Default | Meaning |
|---|---|---|
| `channel` | 1 | Which viewers count. |
| `hide_when_unseen` | false | Draw the object and its children only while seen. |
| `fade_time` | 0.15 | Seconds to fade in or out. |
| `grace_time` | 0.1 | Stays visible this long after being lost. |
| `visible_threshold` | 0 | How much of it must be seen: 0 any one sample, 0.5 half of them, 1 all. Under fog of war, 0.6 keeps an enemy hidden while most of it would stand in the gray. |

State: `is_visible()`, `visibility()`, `was_seen()`, `last_seen_time()`,
`last_seen_position()`. Hiding affects drawing and clicking only: physics,
scripts, audio and navigation keep running, and the editor's Scene view shows
everything.

## Vision maps

Each cell has `visible`, `explored`, `recency` and `illuminated`. On a tilemap
object the map uses the tilemap's grid; elsewhere it uses `cell_size` cells.

| Field | Default | Meaning |
|---|---|---|
| `channel` | 1 | Which viewers feed it. |
| `memory_time` | 30 | Seconds for recency to fall from 1 to 0. |
| `explore_threshold` | 0.2 | Fraction of a cell to see before it is explored. |
| `persist` | true | Kept in save games. |
| `light_threshold` | 0.1 | When a cell counts as illuminated. |

Methods: `is_visible(x, y)`, `is_explored(x, y)`, `is_illuminated(x, y)`,
`cell_state(x, y)`, `visible_cells()`, `illuminated_cells()`,
`explored_count()`, `reveal(cells)`, `clear()`. A tilemap also answers
`tile_property(x, y, "visible" | "explored" | "illuminated")`.

*Visible* and *illuminated* are independent: a lit cell behind a wall is
illuminated but not visible, and a seen cell in the dark is visible but not
illuminated (unless the viewer has `requires_light`).

## Camera effects

Every effect slot has a **Region**: `All`, `Visible`, `Hidden`, `Remembered`
(seen before, not now) or `Unexplored`. To gray what cannot be seen, add
`postfx/desaturate.postfx` with region `Hidden`. From scripts or RMI:
`set_effect_region(index, "Hidden")`.

`postfx/fog_of_war.postfx` does all three states at once: unexplored areas are
filled with a colour, remembered areas grayed, blurred and dimmed, visible
areas untouched. It shows the *live* scene in remembered areas, so give
enemies `hide_when_unseen`. Where the light comes from torches or the player,
remembered places go dark with it: **Memory Light** (`memory_light`) 1 draws them from
the unlit art instead.

The camera's **Sight Mask** picks the viewer channels that feed the picture;
at most 4 viewers, nearest the camera first. Custom effects read the `sight`
input with `genie_visible(uv)`, `genie_explored(uv)`, `genie_recency(uv)` and
`genie_illumination(uv)`; see [post_processing.md](post_processing.md).

The editor's **Sight** debug view shows visible in red, explored in green and
illuminated in blue.

## Settings

| Key | Default | Meaning |
|---|---|---|
| `vision.map_update_hz` | 30 | How often vision maps update. |
| `vision.max_viewers` | 16 | Viewers computed per scene; the rest see nothing. |

`render.occlusion_*` settings ([occlusion.md](occlusion.md)) also apply.
