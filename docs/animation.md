# Animation

Property animation changes fields of objects and components over time:
position, rotation, scale, color, visibility, or any other animatable field.
Design: [spec/37_animation_system/DESIGN.md](../spec/37_animation_system/DESIGN.md).

Covers asset files, the component, the editor's Animation panel and record
mode, and the bone tool.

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
methods, so hosts call them through the C ABI bindings like any other.
Requests take effect on the next frame.

```python
self.object.animation.play('run', 0.2)   # cross-fade over 0.2 s
```

The objects receive `on_animation_start` and `on_animation_end`, and the
events `animation_start` and `animation_end` are sent.

When two components drive the same field, the one nearest to it wins.
Animating the pose of a Dynamic or Kinematic body has no lasting effect:
physics overwrites it.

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
