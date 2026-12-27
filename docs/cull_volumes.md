# Cull volumes

A **Cull Volume** is a box that hides the tiles and objects inside it, or
everything outside it, while it is enabled: the roof of a house the player
walks into, the storeys above the current one, every room but this one. Design:
[spec/67_cull_volumes](../spec/67_cull_volumes/DESIGN.md). Demo:
`scenes/cull_volumes.scene`.

## Hiding a roof

1. Create > Rendering > **Cull Volume**. Drag the face handles until the box
   holds the roof; the tiles it holds are outlined. Turn **Enabled** off.
2. Put a Trigger over the house's floor with a script. It may be the same
   object: then leave the object on the floor, since a trigger only notices what
   is on its own level, and raise the box with **Offset**.

```python
from genie import Behaviour

class Roof(Behaviour):
    def on_enter(self, other):
        if other.has_tag('player'):
            self.object.cull_volume.enabled = True

    def on_exit(self, other):
        if other.has_tag('player'):
            self.object.cull_volume.enabled = False
```

The roof fades out over the volume's **Fade Time**, and back in on leaving.
`set_enabled(enabled, fade_time)` fades that one change over another time; 0
switches at once.

## What is inside

The box is always aligned with the world's axes: its object's rotation and
scale have no effect. A thing is inside when **one point** of it is; the box
never cuts anything in half. In x and y that is the middle of the tile's cell,
or the object's position. The height depends on what it is (a level is as high
as a cell is wide):

| Thing | Height tested |
|---|---|
| Floor or ramp of level `n` | `n` levels |
| Wall of level `n` | `n` and a half levels |
| Standing sprite, text, particles, tile sprite | the object's height, and half a level |
| Flat sprite or text | the object's height |

So a box whose bottom is a quarter of a level above a floor takes the walls on
it and leaves the floor. That matters for walls painted on the cells *around* a
room: a box one cell larger than the room, from a quarter level up, takes these
walls without the ground they stand on. With **Snap to Grid**, x and y snap to
cells and z to quarter levels.

## Fields

| Field | |
|---|---|
| Enabled | Whether the volume does anything; switching it fades. |
| Mode | `Exclude` hides what is inside, `Include` what is outside. |
| Size, Offset | The box in world units, centred on the object in x and y and standing on it. |
| Scope | `Scene` affects all layers but the screen-space ones, `Layer` only its own. |
| Fade Time | Seconds for a full fade. |

An object that is not visible has no volume either.

## Several volumes

- With `Include` volumes enabled, what is in **any** of them shows.
- `Exclude` wins over `Include`.

A room therefore takes two `Include` volumes: its cells from the floor up, and
the box around it for the walls (toward another room only up to the shared
wall). To go from one room to the next, let **one** script disable the old pair
and enable the new one in the same tick, with equal fade times. What lies
outside both rooms then never shows in between:

```python
for name in ('West', 'East'):
    room = genie.scene.find(name).cull_volume
    shown = room.contains(x=p.x, y=p.y, z=0)
    room.enabled = shown
    genie.scene.find(name + 'Walls').cull_volume.enabled = shown
```

## Exceptions

A **Cull Target** component changes how volumes treat its object with all its
children:

- `Together`: all of it is tested at that object's position, as one. For a
  character with parts, or a tilemap that is one thing.
- `Ignore`: volumes never hide it. For the player, or texts attached to the
  camera.

## What does not change

- Only game views hide anything. The Scene view shows everything, also while
  playing; **View > Preview Cull Volumes** applies the enabled volumes there.
- Hidden things are not drawn, cast no shadow and take no clicks. They still
  collide, block paths and sight, run scripts and are heard. **Lights** on
  hidden objects keep shining.
- Volumes are not replicated: each player sees their own house open.

From scripts: `obj.cull_volume.enabled`, `.set_enabled(enabled, fade_time)`,
`.weight()` (how far it has faded in, 0 to 1), `.contains(x, y, z)`.
