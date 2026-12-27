# 37_animation_system — property animation, timeline editor and bone tool

Status: implemented, except the demo character scene. Implementation steps:
[PLAN.md](PLAN.md).

Builds on [../01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md).
Related: [../04_scene_graph/DESIGN.md](../04_scene_graph/DESIGN.md) (components),
[../09_editor/DESIGN.md](../09_editor/DESIGN.md) (commands, gizmo, Inspector),
[../14_animation/DESIGN.md](../14_animation/DESIGN.md) (sprite-frame
animation), [../21_editor_ux/DESIGN.md](../21_editor_ux/DESIGN.md) (shell, play
mode), [../29_undo_history/DESIGN.md](../29_undo_history/DESIGN.md).

## 1. Purpose and scope

Animate any Inspector property (position, rotation, scale, color,
visibility, ...) of an object and its descendants over time:

- An `AnimationAsset` (`.anim`) holds named animations (`run`, `jump`, ...),
  reusable on any object with a compatible hierarchy.
- An `AnimationComponent` plays them on its object's subtree, once or in a
  loop, with crossfading.
- The editor gets an Animation panel (Premiere-like timeline) with record
  mode.
- A Bone tool poses hierarchies skeletally.

Sprite-frame animation (spec 14) is unchanged and complementary: a property
animation can switch `AnimatedSpriteComponent::"animation"` with step keys.

Not in scope: mesh skinning/deformation, animation state machines and blend
trees, layered or masked blending, keyframed events, animating shared asset
fields (post effects), nested collection fields (script and post
effect slots), MCP animation tools.

## 2. Data model

### 2.1 Hierarchy

```
AnimationAsset
  animations[]            ordered, names unique within the asset
    Animation   name, frame_rate (default 30), duration (frames), loop
      groups[]            one per (target object, component class)
        Group   target path, component class
          tracks[]        one per animated field
            Track   field name, value type
              keys[]      sorted by frame, one per frame
                Key   frame, value, interpolation, bezier handles
```

These are bison objects (classes `Animation`, `AnimationGroup`,
`AnimationTrack`, `AnimationKey` in the `"genie"` namespace) held in the
asset's `"animations"` field, so hosts and RMI clients read them with the
ordinary field API.

- **Target path:** the object names from the component's object down to the
  target, stored as an array (so names may contain any character). Empty means
  the component's own object. Ids are never stored: they would break reuse.
- **Component class:** the class name, or empty for the object's own fields
  (a `genie::object` subclass).
- **Frames, not seconds:** key times are integer frames at the animation's
  `frame_rate`, which gives the timeline exact snapping. Playback samples at
  fractional frames, so motion is smooth at any display rate.
- A group per component class (not per object) follows the Inspector's
  sections; the panel nests groups under their target object.

### 2.2 Interpolation

A key's interpolation describes the segment to the **next** key: `Step`,
`Linear`, `EaseIn`, `EaseOut`, `EaseInOut` or `Bezier` (a CSS-style cubic,
four floats). Before the first key and after the last, the track holds that
key's value.

| Field type | Interpolation |
|---|---|
| float | all |
| int | all, rounded |
| float vector, color | all, per element |
| bool, string, key/enum, asset reference | `Step` only |

Vectors of different length between two keys (e.g. a particle curve) step.
Rotation interpolates the raw radians, so a key pair can express several full
turns.

### 2.3 Playback range

An animation spans `[0, duration]`. Looping wraps time modulo `duration`;
there is no implicit blend from the last key back to the first, so a seamless
loop keys frame `duration` equal to frame 0 (the panel has a "Copy first key
to end" action). Playing once holds the final values and finishes.

### 2.4 Files: JSON source, binary baked asset

Like other authored assets (spec 13), an animation asset has an editable source and a
baked file the engine loads:

| File | Format | Used by |
|---|---|---|
| `assets/<dir>/<name>.animation` | JSON | authors, version control, the editor when saving |
| `assets/<dir>/<name>.meta` | JSON (`"toolchain": "animation"`) | the asset processor |
| `resources/<dir>/<name>.anim` | binary bison object | the engine, packages |

The engine never parses animation JSON at runtime, so loading is one binary
deserialization.

**Source.** Values use the exact field codec of
`src/scene/field_codec.hpp`, so every type round-trips. Each track states its
value type, so baking needs no class prototypes. Output is deterministic
(stable ordering) to keep diffs small.

```json
{"version": 1, "animations": [
  {"name": "run", "frame_rate": 30, "duration": 24, "loop": true, "groups": [
    {"target": ["torso", "head"], "component": "PoseComponent", "tracks": [
      {"field": "rotation", "type": "float", "keys": [
        {"frame": 0, "value": 0.0, "interp": "EaseInOut"},
        {"frame": 12, "value": 0.3, "interp": "EaseInOut"}]}]}]}]}
```

**Baked.** A magic number and a format version, followed by the bison binary
serialization of the section 2.1 tree. Values are stored in their native field
types. Target, component and field names stay strings (not only key hashes),
so warnings and the timeline can name what failed to bind. A wrong magic
number, version or truncated content fails the load with a logged error.

**The `animation` toolchain** (`src/toolchains/animation_toolchain.*`)
validates the source (version, unique animation names, one key per frame,
values matching the track type, known interpolation names) and writes the
`.anim`; a bake error names the file and the offending animation, track and
frame. It does not check fields against component classes, which is binding's
job (section 4). `field_codec` and the model serialization must therefore
build into `genie_toolchains` without linking `genie_core`.

The asset processor's staleness signature covers only the `.meta` and its
sources, so this project adds a per-toolchain output version to the signature:
bumping the binary format rebakes every `.anim`.

Otherwise it is a normal asset: Assets panel tile, Create menu (writes the
source and `.meta`, then bakes), `loading/asset_dependencies` (the component
references the `.anim`; asset-reference keys inside it are dependencies too)
and package membership (spec 36), which ships only the baked file.

## 3. What can be animated

A field is animatable when it is shown in the Inspector as part of the object
or one of its components, and its type is in the table above:

- not `Hidden`/`Obsolete`, or `Hidden` but assigned through an Inspector drop
  slot (`AssetRef`) or opted in with a new `Animatable` attribute (the
  animated sprite's `"animation"` combo);
- not read-only, and not tagged with a new `NotAnimatable` attribute
  (`AnimationComponent`, `PrefabInstanceComponent`, `AgentInfoComponent`,
  `ScriptComponent`).

This is decided by reflection in one function used by both the runtime binder
and the editor, so new components need no animation code.

Writes go through the same route as other engine-driven writes: the field's
`ScriptSetter` method (or `AssetRef` setter) when it has one, otherwise a
field write followed by dirty-marking the object. This keeps culling and
cached asset pointers correct.

**Sprite color.** `SpriteComponent::"color"` (color4, default white) is a
sprite's only tint, a per-object value, so any sprite can fade or flash on
its own. Its `"image"` is animatable with step keys; sprite-frame playback
(spec 14) shows its frames through a runtime override instead of writing
that field (spec/42_sprite_surface/DESIGN.md).

### 3.1 Object visibility

Objects have no show/hide switch today (only layers do). This project adds
`"visible"` (bool, default true) to `Object`, so appearing and disappearing can
be keyed with `Step` keys.

- A hidden object hides **its whole subtree**. A descendant's own value is
  kept: it shows again when every ancestor is visible.
- It is visual only. A hidden object draws no sprite, mesh, tilemap, text,
  video or particles, emits no light and casts no shadow, and is not picked by
  clicks in the `Viewport` (editor or `on_click`).
- Simulation is unaffected: physics, triggers, navigation, audio, scripts,
  animation and particle simulation keep running, and its camera stays
  eligible.
- A hidden layer still hides everything in it, whatever the objects say.
- Editor: a checkbox in the Inspector's header row and an eye toggle on
  Hierarchy object rows (like the layer rows'), both undoable and keyed in
  record mode. Hidden rows are grayed; a selected hidden object still shows its
  gizmo and outline.
- It is saved with the scene and prefabs (an ordinary override) and is
  readable and writable from scripts, RMI and MCP.

It is an object field, so its animation group has an empty component class.

## 4. Binding

A group's target path is resolved against the component's object by matching
child `"name"` fields. Among same-named siblings the lowest `"sibling_order"`
wins. Binding is resolved when playback starts and again when the subtree,
names, components or asset revision change; it is cached as object ids plus
field pointers, not looked up per frame.

Anything that cannot bind is skipped and the rest plays: missing object,
missing component, missing or non-animatable field, or a value type that does
not match the field (int to float converts). Each is logged once per
component instance and asset revision, at warning level, naming the object,
animation and track.

Reuse therefore needs only matching names: an animation made on a character
with `head`, `torso` and `legs` applies to any object with those children.

## 5. `AnimationComponent`

Fields:

| Field | Meaning |
|---|---|
| `"asset"` (string, `AssetRef "AnimationAsset"`) | the `.anim` file |
| `"animation"` (string, combo) | animation to autoplay |
| `"autoplay"` (bool, true) | play it when the simulation starts or the object spawns |
| `"speed"` (float, 1) | time multiplier; negative plays backwards |
| `"blend_time"` (float, 0) | default crossfade seconds |

Methods (RMI, scripts as `obj.animation`):

| Method | Behaviour |
|---|---|
| `play(name, fade?, loop?)` | start from the first frame; crossfade from the current one over `fade` seconds. `loop` overrides the animation's own setting. Replaying the current name restarts it. |
| `pause()` / `resume()` | freeze / continue time |
| `stop(restore?)` | end playback; properties keep their current values, or return to rest values if `restore` |
| `seek(seconds)` | jump within the current animation |
| `is_playing()`, `current()`, `time()` | queries |

The component holds no live state (as in specs 11 and 14).

## 6. `property_animation_manager`

A per-session manager in `src/animation/`, separate from `animation_manager`
(sprite frames). It owns playback time, bindings, blend state and rest values,
keyed by object id; evicts what it no longer visits; and honours
`reset_clock()`, scene release and the 0.25 s dt clamp like the other
managers.

**Tick order:** in `update_session()`, after scripts and coroutines (a
`play()` this frame is visible this frame) and before `animation_manager`,
particles and physics. The pose of a `Dynamic` or `Kinematic` rigidbody is
owned by physics, which writes it back after each step and so overwrites
animated position and rotation; animate a visual child instead. Moving bodies
from animation is not supported in this version.

**Overlapping components:** an ancestor's component may drive objects that a
descendant's component also drives. Components apply top-down, so the nearest
one wins.

**Events:** `animation_start` / `animation_end` through both the object method
and `event_manager`, with the shape of spec 14 plus a `"component"` parameter
telling the two sources apart. `animation_end` fires once, for non-looping
playback only.

**Async loading:** `play()` before the asset has loaded is remembered and
starts when it has.

### 6.1 Blending

`play()` with a fade cross-fades: the outgoing animation keeps advancing while
its weight falls from 1 to 0 as the incoming one rises (linear).

- Both animate a property: interpolate the two samples by the weight. Angles
  (`wish::Angle`) take the shortest arc.
- Only one animates it: blend with its **rest value**, the value the property
  had before this component first wrote it.
- Step-only types switch at weight 0.5.
- A `play()` during a crossfade freezes the current blended values as the new
  outgoing source, so there are never more than two sources.

`stop()` takes no fade in this version.

## 7. Editor: Animation panel

A dockable panel, tabbed with the Log by default.

**Context.** It shows the `AnimationComponent` of the selected object or its
nearest ancestor that has one. While previewing or recording, that component
stays pinned as the selection moves among its descendants.

**Layout.**

- Toolbar: asset name, animation drop-down with add / duplicate / rename /
  delete, Record, Play/Pause, previous/next key, current frame, duration, frame
  rate, loop.
- Left: tree of target object → component group → field track, with delete and
  "add track" (a picker of the animatable fields) actions.
- Right: ruler with draggable playhead, one row per track with key diamonds
  (collapsed groups show their union). Wheel zooms, drag pans.
- Keys: click, ctrl-click and box select; drag to retime (snaps to frames);
  Delete; copy/paste at the playhead; interpolation from the context menu.
- Unbound groups are drawn in warning color with a "Retarget..." action that
  rewrites the target path.

Without an asset assigned, the panel offers "Create animation asset". Editing
an asset affects every component that references it; the panel shows its path.

The timeline is a new `Timeline` element registered into the `"wish"`
namespace and drawn by genie, like `CurveEditor`: it renders what the panel
gives it and reports gestures as events.

All asset changes are undoable `edit_animation_command`s (whole-definition
before/after); a drag merges into one history entry. Like other asset
edits, each one rewrites the `.animation` source and reruns the toolchain on it to
regenerate the `.anim` (section 2.4). A session with no source directory
writes the `.anim` directly.

### 7.1 Preview session

Scrubbing, playing or recording opens a preview session that saves the
original value of every property **before** first changing it. Ending the
session writes all originals back. Preview writes are not commands, so they
enter no undo history and record no prefab overrides.

Stopping record or preview ends the session. It also ends, restoring first,
before: scene switch or load, entering play mode, prefab mode open/close,
build, deleting or disabling the pinned component or its object, and switching
asset. Saving the scene writes original values (restore, save, re-apply), so
preview values never reach a file.

### 7.2 Record mode

While recording, an edit to an animatable property of the pinned object or a
descendant, from the Inspector, gizmo, Bone tool or curve editor, is turned
into a key at the current frame instead of a scene change:

1. `editor_manager::execute()` asks the command for its field edits (object,
   component, field, before, after). `set_field_command` and the
   `ScriptSetter`-backed `call_method_command` report them.
2. `before` becomes the preview original, if none is saved yet.
3. The property takes `after` on screen.
4. An `edit_animation_command` creating the group and track if missing, and the
   key at the current frame, goes on the undo stack **instead of** the scene
   command. Undo reverts the asset and re-evaluates the preview.

A new track whose first key is after frame 0 also gets a frame-0 key holding
the original value ("Auto key frame 0", on by default); otherwise the single
key would hold for the whole animation.

Rules:

- Edits outside the subtree or to non-animatable fields behave normally.
- Structural edits (add, remove, reparent, rename objects or components)
  behave normally and trigger a rebind. Renaming does not rewrite paths; use
  Retarget.
- Record cannot start on a locked layer.
- MCP mutating tools are refused while recording, so an agent's edits are
  neither silently keyed nor overwritten by the restore.
- A persistent banner and red tint mark record mode.

## 8. Bone tool

A fourth transform tool (`transform_tool::bone`, toolbar button, key `B`).

A **bone** is the segment from a parent object's pivot (its world origin) to a
child object's pivot. Bones are derived from the hierarchy; nothing is stored.
The tool draws them for the subtree of the active object's nearest
`AnimationComponent` ancestor (or, without one, the active object's own tree),
between pairs that both have a `PoseComponent`, with the active object's bone
highlighted. Clicking a bone or joint selects the child object.

| Drag | Effect |
|---|---|
| A bone or its child joint | rotate the **parent** so the bone points at the cursor (forward kinematics); lengths are unchanged |
| Shift + joint | two-bone IK: rotate grandparent and parent so the joint reaches the cursor, keeping the current bend side |
| Alt + joint | move the child (changes bone length) |
| Root joint | move the root |
| Ctrl (added) | snap angles to the gizmo's rotation step |

The aim angle is solved in the grandparent's space so it stays correct with
scaled and mirrored ancestors:
`theta = atan2(u) - atan2(S c)`, with `u` the target relative to the parent's
position, `S` the parent's scale and `c` the child's local position. The result
takes the turn nearest the previous angle, so keys never spin a full circle. A
zero-length bone cannot be aimed. IK applies this aim twice: grandparent to the
solved elbow, then parent to the target; unreachable targets stretch straight.

Since an object has one rotation, aiming a parent with several children turns
all its bones together. That is ordinary skeletal behaviour.

Like the gizmo, a drag previews through the pose setters and commits one undo
step of `call_method_command`s on release, so record mode keys it with no extra
code. The tool also works outside record mode.

### As built (differs from sections 2-8)

- Source values are plain per-type JSON, not `field_codec.hpp`; the model is
  a plain struct converted to bison objects for the binary.
- `property_animation_manager` is a plain member of the context; tracks are
  bound on every apply, so there are no rebind triggers.
- The editor's state lives in `animation_session` (context member);
  `Timeline` and the panel are views over it.
- The panel is an icon toolbar over the `Timeline`, which draws the track tree,
  keys, per-track actions and zoom bar itself and edits through the session
  directly rather than reporting events. It stamps no per-row widgets. There is
  no asset name, frame-rate field or "Create animation asset" offer.
- Interpolation, copy, paste and delete are in the timeline's context menu;
  there are no keyboard shortcuts (Delete and Ctrl+C belong to the Scene's
  selection).
- The Bone tool's key is `Y`: `B` is the tile brush.
- Not restored on component disable (components have no enabled flag).

## 9. Decisions to confirm

| Choice made here | Alternative |
|---|---|
| Add `SpriteComponent::"color"` for per-object tint | animate shared assets (affects every user) |
| Exclude shared-asset, script-slot and post-effect fields | add nested/asset field paths to tracks |
| Loop is stored on the animation; `play()` can override | only a component or call setting |
| `stop()` keeps current values by default | always restore |
| Bone drag rotates the parent | rotate and stretch together |
