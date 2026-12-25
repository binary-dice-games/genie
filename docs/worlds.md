# Worlds

A world is a map of scenes: it says where each scene lies next to the others
and how large it is. It is an asset of its own (`.world`), so a project can
have several. Scenes keep their own coordinates and know nothing about the
world they are in.

## The World panel

The **World** tab is docked beside Assets (Window > World). Create a world with
**New World** there, or with New > World in the Assets panel. Clicking a
`.world` in the Assets panel shows it, and opening a scene shows the world it
belongs to. The Inspector's **Preview** section shows the whole map of the
clicked world.

| To | Do |
|---|---|
| Draw a scene's bounds | Drag over an empty spot, then pick the scene in the drop-down. |
| Add an existing scene | Drag it from the Assets panel onto the map, or right click > Add Scene. **Add Edited Scene** adds the open one. The bounds fit its content. |
| Edit a scene | Double click it. Like File > Open Scene, it asks about unsaved changes first. |
| Move, resize | Drag the rectangle, or the edges of the selected one. Position and Size are also fields. |
| Fit the bounds to the content | **Fit**. |
| Remove a scene from the world | **Remove** (the scene file stays). |
| Pan, zoom | Right or middle drag, wheel. **Frame All** shows everything. |

Positions and sizes snap to **Snap** units (0 or holding Alt: no snapping). Each
gesture is one undo step and is written to the `.world` at once, so there is
nothing to save, and it does not mark the open scene as unsaved.

**Origin** is the point of the scene's own coordinates at the top-left corner
of its bounds. Resizing the left or top edge changes it, so the content stays
where it is on the map.

**Floor / Side** picks what the map shows: the ground (x, y) for top-down games, or
x and height for side-scrollers with vertical physics. The first scene added
sets it.

## Previews

Saving a scene renders all of it into `<scene>.preview.png` (at most 2048
pixels a side), next to the baked scene, with copies at half, quarter and eighth
size (`.preview.2.png`, `.4.png`, `.8.png`). The World panel and the viewport
show these pictures. A missing or outdated one is rendered when it is first needed.
Trees and walls face the viewer, so each view direction has its own pictures.
North, which the map shows, is made on save; East, South, West and the four
Isometric directions (`.preview.east.png`, `.preview.iso_north.png`...) are
made when the viewport first looks that way, and again once outdated.
The smallest north picture is also the scene's thumbnail in the Assets panel and
the Open Scene window.
HUD (screen-space) and parallax layers are left out, since they have no fixed
place. Previews never ship with the game.

Only the pictures in view are loaded, in the background, each at the smallest
size that is sharp at the current zoom. They stay in texture memory up to a
budget: past it, those out of view are dropped, and if the ones in view are too
much by themselves, the largest are shown at a smaller size. Set the budget with
`editor.scene_preview_budget_mb` (default 128) in the project settings.

## AI agents

Over [MCP](mcp.md), `get_world`, `create_world` and `edit_world` read and lay out
worlds; `load_scene` opens one of a world's scenes.

## In the viewport

While the open scene is in the shown world, the Scene view outlines its bounds
and draws the previews of the other scenes, dimmed, where they belong. A
neighbour covers what sticks out of the open scene's bounds; a scene that
overlaps the open one is drawn behind it.
View > Show World (or **Show in Viewport** in the panel) turns this off. A Floor
world shows in the Top and Isometric views, a Side world in the Side view looking
North or South (from its ends it is edge on). The
bounds are a guide: they do not clip the scene or stop the camera.

## Traveling between scenes

`genie.world(path)` converts between scene and world coordinates, so a player
who walks out of one scene enters the next at the matching place:

```python
import genie
from genie import Behaviour

class Traveler(Behaviour):
    here = 'scenes/town.scene'

    def on_tick(self, dt):
        world = genie.world('worlds/main.world')
        position = self.object.pose.position
        target = world.neighbour(self.here, position)
        if target and target != self.here:
            spawn = world.convert(position, self.here, target)
            # Load `target`, then put the player at `spawn` (docs/loading.md).
```

The demo's **Worlds** scenes (`worlds/demo.world`) do this: a village, a
forest and a shore to walk between. `scripts/demos/world_travel.py` keeps the
hero's world position while the next scene loads and places the hero in
`on_start`: later on, physics owns the pose of an object with a dynamic
rigidbody and puts it back. Static bodies close the edges that lead nowhere.

| Call | Returns |
|---|---|
| `world.to_world(scene, point)` | World position of a point of `scene`. |
| `world.to_scene(scene, point)` | The same point in `scene`'s coordinates. |
| `world.convert(point, from_scene, to_scene)` | Both in one step. |
| `world.scene_at(point)` | Path of the scene at a world point, or `None`. |
| `world.neighbour(scene, point)` | Path of the scene at a point of `scene`, or `None`. |
| `world.bounds(scene)` | `(left, top, right, bottom)` in the scene's coordinates (the vertical axis is -z in a Side world). |
| `world.scenes` | Paths of the world's scenes. |

A scene is its path, or a loaded scene. Points are `vec2` or `vec3`; the axis off
the map (height in a Floor world, depth in a Side one) is kept. A scene that is
not in the world raises `RuntimeError`. In C++, use `world_definition`'s
`scene_to_world()` and `world_to_scene()` through `world_asset::data()`.

## File format

```json
{
  "plane": "Floor",
  "grid": 32,
  "scenes": [
    {"scene": "scenes/town.scene", "position": [0, 0], "size": [640, 360], "origin": [-320, -180]}
  ]
}
```

The `world` toolchain bakes it to a binary `.world` in `resources/`. An entry
may have a `"name"` to label it by. A scene can be listed once per world.
