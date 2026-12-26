# Animation

Property animation changes fields of objects and components over time:
position, rotation, scale, color, visibility, or any other animatable field.
Design: [spec/37_animation_system/DESIGN.md](../spec/37_animation_system/DESIGN.md).

Covers asset files, the component, the editor's Animation panel and record
mode, the bone tool, and the pivots and colliders of sprite images.

## Asset files

Author `<name>.animation` (JSON) with a `.meta` naming the `animation`
toolchain. Processing bakes it to the binary `<name>.anim`, the only file the
engine loads.

```json
{ "toolchain": "animation" }
```

An asset holds named animations. Each has a `frame_rate`, a `duration` in
frames and a `loop` flag, one group per animated component and one track per
field. A group's target is a path of child names below the object holding the
Animation Component; an empty component means the object itself.

A track is bound by those names. Anything that does not bind (missing object,
component or field, or a mismatched type) is skipped and logged once; the rest
plays. With duplicate sibling names the first in sibling order is used.

## Animation Component

Attach it to the root of what it animates.

| Field | Meaning |
|---|---|
| `asset` | The `.anim` file. |
| `animation` | Animation to autoplay. |
| `autoplay` | Play it when the simulation starts or the object spawns. |
| `speed` | Time multiplier; negative plays backwards. |
| `blend_time` | Default cross-fade, in seconds. |

Methods: `play(name, fade, loop)`, `pause()`, `resume()`, `stop(restore)`,
`seek(seconds)`, `is_playing()`, `current()`, `time()`. They are bison
methods, reachable over RMI like any other.
Requests take effect on the next frame.

```python
self.object.animation.play('run', 0.2)   # cross-fade over 0.2 s
```

The objects receive `on_animation_start` and `on_animation_end`, and the
events `animation_start` and `animation_end` are sent.

When two components drive the same field, the one nearest to it wins.
Animating the pose of a Dynamic or Kinematic body has no lasting effect:
physics overwrites it.

## Sprite animations with directions

An Animated Sprite's `animation` may name a set, `walk` for `walk-down`,
`walk-right` and so on: the pose's `facing` and the view choose the member.
Turning keeps the frame and sends no `animation_start`; events carry the set's
name. See [perspective.md](perspective.md#directional-sprites).

## Editor

1. Outside the editor, add an `.animation` source and its `.meta`
   (`"toolchain": "animation"`) to the project's `assets/`, then **Rebuild**
   in the Assets panel.
2. Add an Animation Component to the root of what you animate and drag the
   asset onto its slot.
3. Select that object or one below it. The **Animation** panel (Window menu)
   shows the asset's animations.
4. Press **Record** (red dot), set the frame, and edit with the Inspector or
   the gizmos. Each edit of an animatable property below the root becomes a key;
   the first key of a track after frame 0 also keys the starting value at
   frame 0.
5. Press **Record** again to get the original values back.

**Toolbar**, left to right: record, previous key, play/pause, next key, frame,
animation list, new, duplicate, rename, delete, copy first keys to the last
frame (closes a loop); on the right, length in frames and loop.

**Timeline**: a *Summary* row, one collapsible group per target component, and
a row per track.

| Action | Effect |
|---|---|
| Click or drag the ruler or empty space | Scrub. |
| Click a key (Ctrl toggles) | Select it; a Summary or group key selects all keys at that frame. |
| Drag a selected key | Retime the selection. |
| Shift + drag empty space | Box select. |
| Right-click | Interpolation, copy, paste at the current frame, delete. |
| Curve icon at the end of a track | Interpolation of the whole track. |
| Trash icon | Delete the track. |
| **+ Add Track** | Key a property of the selected object. |
| **relink** on a group whose object is missing | Retarget it to the selection. |
| Wheel / Ctrl+wheel / Shift+wheel | Scroll rows / zoom / scroll frames (also the sliders below). |

Every change is undoable.

Edits outside the root's subtree, and structural edits, behave as usual while
recording. Saving the scene writes the original values, not the previewed
ones. MCP editing tools are refused while recording.

## Bone tool (`Y`)

Bones run from each parent's pivot to its child's, across the objects below the
nearest Animation Component (or the whole top-level object).

| Drag | Effect |
|---|---|
| A bone or joint | Rotate its parent so the bone follows; everything below stays joined. |
| Shift + drag | Two-bone IK: rotate the grandparent and parent. |
| Alt + drag | Move the joint. |
| The root joint | Move the root. |

Ctrl snaps. Each drag is one undo step, and becomes keys while recording.

## Sprite pivots and colliders

Each image of a sprite atlas can carry named pivots (a fist, a muzzle, the
head) and a collider, besides its ground pivot. Select an image in the Assets
window: the Inspector's **Sprite** section shows a preview where you drag the
ground pivot (orange), the named pivots (cyan) and the collider (green);
Shift drags in quarter pixels. Pivots may sit outside the image. **Add Pivot**,
the name boxes and the remove buttons edit the list; the previous/next buttons
step through the image's animation. Inherited pivots (hollow) come from a
base or animation entry; dragging one overrides it for this image.

Every edit is undoable and goes into the atlas `.meta`, so it can also be
written by hand. Edits do not rebake the atlas (that takes a few seconds): the
Assets panel highlights its name, and **Bake Changes** there bakes it into its
binary `.atlas`. Play mode uses the old values until then.

```json
{
  "toolchain": "texture_atlas",
  "pivots": [
    {"image": "hero", "pivot_px": [16, 31]},
    {"image": "hero_punch", "name": "fist", "pivot_px": [30, 14]},
    {"image": "hero_punch_03", "name": "fist", "pivot_px": [44, 12]}
  ],
  "colliders": [
    {"image": "hero", "box_px": [8, 4, 16, 28]},
    {"image": "coin", "circle_px": [8, 8, 7]},
    {"image": "hero_dead", "none": true}
  ]
}
```

An entry's `"image"` is a base name, an animation (`<base>_<anim>`) or one
frame; the most specific wins, per pivot name. Entries without `"name"` set the
ground pivot. Pixels are from the image's top-left.

**Pivot events.** Each time an AnimatedSpriteComponent shows a frame with
named pivots, its object receives `on_sprite_points(event)` and the event
`sprite_points` is sent. `event['points']` maps each name to its world
position (a `vec2`); `event['image']` and `event['animation']` name the frame. Animated
tiles of a TilemapComponent do the same, once per cell showing the tile, with
`event['cell']`.

```python
def on_sprite_points(self, event):
    fist = event['points'].get('fist')    # a vec2, in world units
    if fist:
        hit = genie.physics.ray_cast(self.scene, fist.x - 8, fist.y, fist.x, fist.y,
                                     ignore=self.object)
        if hit['hit']:
            genie.send(hit['object_id'], 'on_punched')
```

**Colliders.** A RigidbodyComponent with shape `Sprite` takes the shown
image's collider, mapped onto the sprite's quad (size, pivot, scale). Set the
collider on the atlas image, press **Bake Changes** in the Assets window, and
give the object a SpriteComponent showing that image. An image without a
collider gives the RigidbodyComponent's Width/Height box. The physics overlay
shows the shape in use; a body already simulating keeps its shape until the
next Play. Tiles whose tileset collision is `Sprite` do the same per cell
([tilemaps](tilemaps.md)).
