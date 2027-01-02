# genie — Game scripting (Python)

Game logic in genie can be written as **scripts**: Python classes attached to
scene objects, in the style of Unity's `MonoBehaviour`. Scripts react to
engine events (`on_tick`, `on_enter`, `on_click`, ...) and change the game
through engine objects and the `genie` API. They run in a sandboxed
[PocketPy](https://github.com/pocketpy/pocketpy) interpreter, natively and
in the WebAssembly build. Design: [spec/23_scripting/DESIGN.md](../spec/23_scripting/DESIGN.md).

## A first script

```python
# assets/scripts/door.py
import genie
from genie import Behaviour, vec2, SoundRef

class Door(Behaviour):
    open_offset: vec2 = vec2(0, -64)      # declared parameters: shown in the
    open_time: float = 0.5                #   Inspector, saved with the scene
    sound: SoundRef = SoundRef('sfx/door.wav')

    def on_start(self):
        self.closed = self.object.pose.position

    def on_enter(self, other):            # from this object's TriggerComponent
        if other.has_tag('player'):
            genie.audio.play_music(self.sound)
            self.start(self.slide(self.closed + self.open_offset))

    def on_exit(self, other):
        if other.has_tag('player'):
            self.start(self.slide(self.closed))

    def slide(self, target):              # a coroutine is a generator
        start = self.object.pose.position
        t = 0.0
        while t < 1.0:
            t = min(1.0, t + genie.time.dt / self.open_time)
            self.object.pose.position = start + (target - start) * t
            yield genie.next_frame()
```

1. Put the file under `assets/` with a `.meta` next to it, so the build
   syntax-checks it and installs it into `resources/`:
   `{"toolchain": "script", "sources": [{"role": "script", "path": "door.py"}]}`.
2. Attach it: in the editor, drop the `.py` tile from the Assets panel onto a
   Script component's **Add Script** slot (add the component from **Add
   Component > Script**). From code, instantiate a `ScriptComponent` and call
   `add_slot(script="scripts/door.py")`.
3. Press **Play** (or run `genie --mode=game`). Scripts only run while the
   simulation runs. Stop destroys every instance.

An object can run several scripts: each is a slot of its one
`ScriptComponent`, called in slot order. In the Inspector, drag a `.py` onto
**Add Script**; each slot's icon buttons open, enable/disable (eye), reorder
and remove it.

### Sharing code and values

A script can import another one by its path: `scripts/chess/pointer.py` is
`import scripts.chess.pointer`, or `from . import`-style from its own folder:
`from .pointer import enter`. A script file is loaded once, also when objects
have it as a component. So a value at the top of the file is the same for
every script that imports it and for every object that has it:

```python
# scripts/hover.py, also a component of one object
over = []                        # other scripts do hover.over.append(...)

class Hover(Behaviour):
    def on_tick(self, dt):
        genie.cursor.set('cursors/hand.cursor' if over else 'cursors/arrow.cursor')
```

These values outlive a scene; clear them in `on_create` if they should not.
Saving the script while the game runs loads the file again, which starts them
anew. A script used only through `import` is not reloaded until the game
restarts.

### Parameter attributes

Declare a parameter with `Param(default, ...)` to choose how the Inspector
shows it:

```python
from genie import Behaviour, Param, vec3

class Mover(Behaviour):
    speed: float = Param(70.0, 'Walk Speed', hint='Units per second',
                         category='Movement', range=(0, 500), step=5)
    mode: str = Param('Idle', options=['Idle', 'Walk', 'Run'])
    team: int = Param(1, options={'Red': 1, 'Blue': 2})
    tint: vec3 = Param(vec3(1, 1, 1), color=True)
```

| Argument | For | In the Inspector |
|---|---|---|
| `name` | any | Caption (default: the variable name). |
| `hint` | any | Tooltip of the caption. |
| `category` | any | Collapsible group; parameters without one come first. |
| `range=(min, max)` | `int`, `float` | Slider for an `int`, drag limits for a `float`. |
| `step` | `float` | Drag increment. |
| `options` | `str`, `int` | Dropdown. A list of `str`; for an `int`, a list of names (values 0, 1, ...) or a `{name: value}` dict. The default must be one of them. |
| `color=True` | `vec3` | Color picker. |
| `multiline=<lines>` | `str` | Multi-line text box. |
| `angle=True` | `float` | Edited in degrees; the script gets radians. |
| `hidden=True` | any | Not shown; a value saved in the scene still applies. |

- In the script `self.speed` is the plain value, as without `Param`.
- The attributes only guide the Inspector: they do not limit values set by a
  script or saved in a scene.
- A subclass that overrides just the value (`speed = 90.0`) keeps them.
- A wrong use (such as `range` on a `str`) is a script error shown in the
  slot, and the script does not run.
- Parameters are listed in declaration order, base classes first.
- A value changed while the game runs (Inspector, MCP `set_fields`,
  `set_param()` of the ScriptComponent) is set on the running script before
  its next `on_tick`; a disabled slot gets it when it is enabled. A value the
  script assigned itself stays until the slot's value changes. Reset to
  default sets the default. A script that computed something from the
  parameter does it again in `on_param_changed(name)`.

## Callbacks

All callbacks are optional; define only the ones you need.

| Callback | When |
|---|---|
| `on_create()` | Instance created. `self.object`, `self.scene` and parameters are already set. |
| `on_enable()` / `on_disable()` | Slot enabled/disabled, and around create/destroy. When the scene goes away, `self.object` can still be used here and in `on_destroy()`. |
| `on_start()` | Once, before the first `on_tick`. An object a script makes starts at the end of the same frame, so it is never drawn before, and gets its `genie.send` messages before its first `on_tick`. What happens to it before, such as `on_enter` because somebody stood where it appeared, is told right after `on_start` and those messages. The scene's assets are all loaded by then ([loading.md](loading.md#when-a-scene-starts)). |
| `on_param_changed(name)` | A parameter of the slot was changed while the game runs; `self.<name>` has the new value. Not before `on_start`. |
| `on_tick(dt)` | Every frame, after input, before physics. |
| `on_late_tick(dt)` | Every frame, after physics, animation and audio. |
| `on_destroy()` | Object destroyed, script removed, scene unloaded, or Stop. |
| `on_enter(other)` / `on_exit(other)` | A trigger overlap begins/ends (both objects are notified). A trigger's **Offset** moves its shape off the object's position, e.g. up from its foot; it may be a [polygon](shapes.md). |
| `on_collide(other)` / `on_collide_end(other)` | Rigidbody contact begins/ends. |
| `on_contact(contact)` | The same beginning as `on_collide`, with details: `contact['other']`, `['speed']` (how fast the two approached, world units per second: the volume of a hit), `['point']` (`vec2`) and `['normal']` (`vec2`, unit length, out of the other object). |
| `on_level_changed(level)` | A FloorAgentComponent moved the object to another level (a ramp or a drop, [tilemaps.md](tilemaps.md)). |
| `on_falling()` | A FloorAgentComponent walked off a ledge and starts falling under the scene's gravity ([tilemaps.md](tilemaps.md)). |
| `on_landed(height)` | It reached the floor below, having fallen `height` world units (fall damage, landing effects). |
| `on_animation_start(name)` / `on_animation_end(name)` | AnimatedSpriteComponent and TileSpriteComponent playback (for the latter, `name` is the page); a TilemapComponent sends only the end. |
| `on_sprite_points(event)` | An animated sprite or tile shows a frame with named pivots: `event['points']` maps names to world `vec2`s ([sprite pivots](animation.md#sprite-pivots-and-colliders)). |
| `on_particles_done()` | A particle burst finished ([particles.md](particles.md)). |
| `on_path_end()` | A Path Follower reached an end of its way ([shapes.md](shapes.md#paths)). |
| `on_became_visible()` / `on_became_hidden()` | A viewer starts or stops seeing an object with a Sight Target ([visibility.md](visibility.md)). |
| `on_click(event)`, `on_pointer_enter(event)`, `on_pointer_exit(event)` | Mouse over/click on the object in the game view. `event` is a dict: `event['button']`, `event['x']`, `event['y']` (world). Engine arrays such as `find_path().points` support `len()` and indexing. Only objects whose scripts define one of these are click targets. |
| `on_toggle(value)`, `on_submit(text)`, `on_scrolled(position)` | Game UI: a toggle switched, a text input submitted, a scroll view or scrollbar moved. `on_click(event)` also fires for UI buttons. |
| `on_ui_click(event)`, `on_ui_state_changed(event)`, `on_ui_focus_changed(event)`, `on_ui_panel_opened(event)`, `on_ui_panel_closed(event)` | Game UI events on the widget's or panel's object (spec/44_game_ui): clicks (`x`, `y`), state changes (`state`), focus gained (`previous` object id), panels opened and closed. |
| `on_value_changed(value)`, `on_value_committed(value)` | A toggle, toggle group, selector, dropdown, slider, scrollbar or text input on the object changed by the player (`value`: bool, active toggle name, option value, number or text); committed once a slider drag or navigation ends. Values written by scripts or bindings do not call them. |
| `on_ui_submit(text)` | A text input on the object was submitted (Enter; Ctrl+Enter when multi-line). `on_value_changed(text)` is called on every edit. |
| `on_message(name, args, kwargs)` | A `genie.send()` for a method the script does not define. |

## Engine objects

`self.object` is the owning object. Every field and method of an object and
its components is available by reflection:

```python
pose = self.object.pose                  # component shortcuts: pose, mesh, rigidbody,
pose.position = vec2(10, 20)             #   trigger, text, audio, anim, camera, light, particles, path,
                                         #   cull_volume, ...
pose.set_scale(2.0, 2.0)                 # methods take positional or keyword arguments
self.object.get_component('TriggerComponent').width = 12.0
self.object.find_child('Label').text.text = 'Go'   # by name, at any depth; None without one
for child in self.object.children:       # Refs to the direct children, in the Hierarchy's order
    child.visible = False
self.object.parent                       # the object it is in, or None
self.object.has_tag('enemy')             # Object "tags" is a comma-separated string
pose.members()                           # what a reference exposes
```

- Reading a vector field returns a copy: write the whole value back
  (`p = pose.position; p = p + vec2(1, 0); pose.position = p`).
- Components with a [shape](shapes.md#in-scripts) answer `shape_contains(position)`,
  `shape_closest(position)`, `shape_sample(u, v)` and more; an emitter has
  `play()`, `stop(clear)` and `burst(count)` ([particles.md](particles.md#in-scripts)).
- Scripts cannot add fields to engine objects, write read-only fields or
  change a field's type (`AttributeError`/`TypeError`).
- References never keep an object alive. After an object is destroyed,
  `bool(ref)` is `False` and any other use raises a `DeadRefError`.

## The `genie` module

| API | What |
|---|---|
| `genie.time.dt`, `.time`, `.frame` | Frame delta, time since play, frame count. |
| `genie.time.scale` (writable), `.unscaled_dt` | Game time scale: `0` pauses physics, animation, particles, coroutines and `dt`; UI and audio keep running. Reset to 1 by Stop. |
| `genie.time.left` | Seconds left of the time this callback or coroutine step should take at most ([long work](#long-work)). |
| `genie.open_url(url)` | Open a web address (`https://` or `http://`, else `ValueError`) in the player's browser. `False` when it could not. |
| `genie.platform.os`, `.mobile`, `.touch`, `.quality`, `.tags`, `.has(tag)`, `.setting(path, default)` | What the game runs on, and the project's settings for it ([platforms.md](platforms.md)). |
| `genie.settings.get/set/keys` | Player settings (bool, number or string), saved by the engine in `settings.json`; `audio.*_volume`, `locale.language`, `ui.scale`, `ui.text_scale` and (in the player) `video.fullscreen`, `video.vsync`, `video.resolution` (`"WxH"`) and `video.display_mode` (`"WxH@R"`) are applied by the engine. |
| `genie.cursor.set(path)`, `.reset()`, `.path`, `.mode` | The mouse cursor over the game: a `.cursor` asset ([cursors.md](cursors.md)), still or animated; `reset()` is the system's. `mode` is `'None'`, `'System'` or `'Sprite'` (drawn into the picture, so effects bend it too). Stop resets it. |
| `genie.ui.is_pointer_over_ui()` | Whether the pointer is over game UI this frame (world clicks are suppressed then). |
| `genie.ui.focus(obj)`, `genie.ui.focused()`, `genie.ui.open(panel)`, `genie.ui.close(panel)`, `genie.ui.top_panel()`, `genie.ui.back()` | Gamepad/keyboard focus (object Ref or id; `None` clears) and menu panels (objects with a `UiPanelComponent`; also `get_component('UiPanelComponent').open()`, `.close()`, `.is_open()`). Applied on the next UI pass; ids read back are `None` when empty. |
| `self.start(gen)` → handle with `.stop()` | Run a coroutine. Yield `genie.next_frame()`, `wait_frames(n)`, `wait_seconds(s)`, `wait_until(fn)`, `wait_while(fn)` or another generator. |
| `genie.scene.find(name)`, `find_all`, `find_by_tag`, `objects_with(cls)` | Look up objects. |
| `genie.scene.spawn(name, at=vec2, components={'Class': {field: value}}, parent=, layer=)` | Create an object now. |
| `genie.scene.clone(obj, name=, at=, parent=)` | Copy an object; a copy of a prefab instance root stays linked. |
| `genie.scene.instantiate(prefab, at=vec2, parent=, name=, layer=)` | Create a linked instance of a `.prefab` ([prefabs.md](prefabs.md)). |
| `genie.scene.destroy(obj)`, `genie.scene.load(path, name=None)` | Deferred to the end of the frame. |
| `genie.scene.load_async(...)`, `set_active`, `unload`, `previous` | Background loading and scene switching ([loading.md](loading.md)). |
| `genie.send(obj, 'method', *args, **kwargs)` | Call a method on every script of `obj` at the next dispatch point. For an object made by `instantiate()`, that is after its scripts' `on_start`. |
| `genie.publish(channel, source, **params)`, `self.subscribe(channel, fn, source=None)` | Engine events by channel (input actions, custom game events); [below](#events-by-channel). |
| `genie.world(path)` | A `.world` asset: `to_world`, `to_scene`, `convert`, `scene_at`, `neighbour`, `bounds`, `scenes` ([worlds.md](worlds.md)). |
| `genie.audio`, `genie.input`, `genie.nav`, `genie.assets`, `genie.animation` | Engine managers (only their script-enabled methods, e.g. `genie.input.action_pressed('jump')`, `genie.audio.play_music('music/a.ogg')`, which repeats; `loop=False` plays it once; `genie.audio.play_sound('sfx/a.wav')` plays a short sound beside the others, without a position, and `genie.audio.play_sound_at('sfx/a.wav', x, y, max_distance=300)` one at a place, silent from that distance to the *Audio Listener* on; both take `volume` and `pitch`, and need no object that lasts as long as the sound). |
| `genie.nav.find_path(scene, x0, y0, x1, y1)`, `request_path(...)`, `take_path(ticket)`, `cancel_path(ticket)` | Paths on the baked grid. `find_path` searches now; `request_path` (same arguments) queues the search on the navigation worker thread and returns a ticket, so a long path never stalls a frame; on top-down grids it searches a cached hierarchical graph, so long paths cost about a fifteenth of `find_path`'s once warm. Poll `take_path(ticket)` each tick: `.status` is `'pending'`, `'ready'` (then `.found` and `.points`, handed over once) or `'unknown'`; the `nav_path_ready` event (`ticket`, `found`) also announces each answer. The search sees the grid as it was when requested: replan on `nav_grid_changed`. Example: `projects/demo` `scripts/demos/nav_agents.py`. `genie.nav.bake(scene)` builds the grid now; `bake_async(scene)` builds it on the worker (the scene keeps its old grid, or stays unbaked, until `bake_pending(scene)` is false and `nav_baked` (`scene`) has fired). |
| `genie.packages.mount(name)`, `unmount(name)`, `mounted()`, `find_package(path)` | Mount a package for content chosen at run time (DLC, a level picked from a menu); each `mount` is one reference, dropped by `unmount` (an error when none is outstanding). `mounted()` lists `{name, references}` rows. In the editor and an unbuilt project only references are counted. See [packages.md](packages.md). |
| `genie.storage.get/set/delete/keys/save` | Save data (JSON values, 1 MiB by default). |
| `genie.net.get(url, on_done)` | HTTP GET, only to hosts in `scripting.net.allowed_hosts` (none by default). |
| `genie.multiplayer.active`, `is_host`, `local_peer`, `sender`, `peers()`, `host(port, mode=)`, `connect(address, port)`, `disconnect()`, `broadcast(obj, name, ...)`, `predicted(obj)` | The network session (see "Multiplayer" below). |
| `genie.NetVar(default)`, `@genie.rpc`, `self.net` | Network variables and remote calls. |
| `genie.vision.can_see(x, y)`, `why`, `visibility_of(obj)`, `line_of_sight(x0, y0, x1, y1, mask=1, level=0)`, `light_level(x, y)`, `reveal(map, cells)`, `clear(map=None)` | What viewers see ([visibility.md](visibility.md)). |
| `genie.clamp`, `lerp`, `move_towards`, `vec2`, `vec3` | Math helpers. |
| `print()`, `self.log()`, `self.warn()` | The engine log (Log panel). |

## Multiplayer

In a network session ([networking.md](networking.md)) a script's base class
says where its instances exist:

| Base class | Runs on |
|---|---|
| `genie.Behaviour` | every app |
| `genie.ServerBehaviour` | the host only (game rules) |
| `genie.OwnerBehaviour` | the object's owner only (input, camera); every app for an object without a `NetworkComponent` |

Offline, all three run. When the role moves (an ownership transfer), the old
instance gets `on_disable`/`on_destroy` and a new one is created on the new
app; instance attributes are not carried over. `self.is_host`,
`self.is_owner` and `self.is_authority` answer the same questions inside a
callback. `genie.scene.spawn`, `clone` and `instantiate` take `owner=<peer
id>` on the host to give the new networked object to a peer; elsewhere it
raises `PermissionError`.

```python
class Lobby(genie.ServerBehaviour):
    def on_create(self):
        self.subscribe('peer_joined', self.on_join)

    def on_join(self, event):
        genie.scene.instantiate('prefabs/player.prefab', owner=event['params']['peer'])
```

### Network variables and remote calls

State every app needs goes in network variables. `self.net.<name>` (or
`obj.net.<name>` from any script) reads them everywhere; only the
variable's authority may write: the host for a `ServerBehaviour`, the owner
for an `OwnerBehaviour`, the object's `NetworkComponent` authority for a
plain `Behaviour`. Other writes raise `PermissionError`. Kinds: `bool`,
`int`, `float`, `str`, `vec2`, `vec3`, or a networked object (default
`None`). `on_net_changed(name, old, new)` runs after a value arrives from
another app.

Methods marked `@genie.rpc` can be called from other apps:
`genie.send(obj, 'name', ...)` forwards the call to the host or owner when
the class runs only there, and `genie.multiplayer.broadcast(obj, 'name',
...)` (host or the object's authority only) runs it on every app.
Arguments must be NetVar kinds; anything else raises `TypeError` before
sending. Inside the call, `genie.multiplayer.sender` is the caller's peer:
validate it on the host. Methods without `@genie.rpc` never run remotely.

```python
class Door(genie.ServerBehaviour):
    is_open: bool = genie.NetVar(False)

    @genie.rpc
    def try_open(self, key_id=0):
        if key_id == 42:
            self.net.is_open = True

class Player(genie.OwnerBehaviour):
    def on_enter(self, other):
        if other.has_tag('door'):
            genie.send(other, 'try_open', key_id=42)   # runs on the host
```

## The sandbox

Scripts may be untrusted (downloaded levels, mods, AI-written scripts), so
they can only reach what genie hands them:

- **Imports:** `genie`, `math`, `random`, `json`, `vmath`, `easing`, `enum`,
  `collections`, `functools`, `heapq`, `bisect`, `operator`, `typing`,
  `dataclasses`, `cmath`, `base64`, `unicodedata`, `array2d`, and other
  script assets by path (`import scripts.lib.util` loads
  `scripts/lib/util.py`). `os`, `sys`, `io`, `time`, `stdc`, `pickle`,
  `gc` and friends do not exist or import as empty modules.
- **No `open`, `exec`, `eval`, `compile` or `input`.** Files and network go
  through `genie.storage`, `genie.assets` and `genie.net` only.
- **Limits** (`genie.json`, `scripting.*`): `stuck_ms` (2000; 5000 in the
  browser, where scripts run slower) for one callback or for loading one script
  with its imports, `heap_mb` (64) per session,
  `max_coroutines`/`max_subscriptions` (64) per script, `storage_kb`
  (1024). A script that raises, gets stuck (an endless loop) or runs out
  of memory is stopped ("faulted") with its traceback in the Log panel and
  the Inspector; other scripts keep running. A script that gets stuck in two
  objects stops in all of them. Catching `TimeoutError` does not help: the
  script is stopped again on its next line.
- **Budgets** are what scripts should take for a smooth game: `callback_ms`
  (20) per callback and `frame_ms` (50) for all scripts per frame.
  `genie.time.left` counts them down. Running over them stops nothing and leaves
  no script out; the game only gets slower, and the Log panel says so. The
  time the engine takes to open a network session
  (`genie.multiplayer.host`/`connect`), to start music
  (`genie.audio.play_music`/`crossfade_to`) or to prepare paths
  (`genie.nav.bake`/`bake_async`) counts for neither.

### Long work

Split work that does not fit in one frame over many, in a coroutine that goes on
while there is time left:

```python
def search(self):
    for position in self.positions():
        self.examine(position)
        if genie.time.left < 0.01:      # of callback_ms, 20 ms by default
            yield genie.next_frame()
```

Leave enough for the longest single step, and for the rest of the frame: a game at
60 frames per second has 16 ms for everything.

## PocketPy is not CPython

Most everyday Python works; a few differences matter in scripts:

- Keyword arguments only bind to parameters **with defaults**:
  `def hit(self, amount)` must be called `hit(3)`; `def heal(self, amount=0)`
  accepts `heal(amount=2)`.
- Built-in types such as `str` cannot be subclassed.
- There is no full standard library (see the import list above).

## Debugging

Breakpoints, watches, call stacks and stepping from VS Code (or any DAP
client): start genie with `--script_debug_port`; see
[script_debugging.md](script_debugging.md).

## Driving scripts from outside

`script_manager` (`find_manager("script_manager")` over RMI) exposes `status()` (per-slot state and errors),
`reload(script)`, `send_message(object, name, params)`,
`call_script(object, slot, method, params)`, `get_script_state(object,
slot)` and `param_schema(script, class_name)`. Calls are queued and run on
the next tick. The MCP server can attach a `ScriptComponent`
(`add_component`) and shows script errors through `get_log`. Parameter names must be registered bison keys (`"name"_rkey`);
positional arguments use the keys `"0"`, `"1"`, ...

## Scene grid and planes

`genie.camera.direction` and `genie.camera.pitch` (`"Top"`, `"Side"` or `"Isometric"`) say how
the Game view looks. `genie.camera.view_size` is how much of the world it shows,
`(width, height)` in units at the camera's own depth, or `None` before its first frame. With
[`video.fit`](platforms.md) `"expand"` that depends on the player's screen, so a camera
that must not leave the level stops half of it before the ends. In a scene with a `Vertical` physics plane, velocities,
impulses and `find_path` points are `(x, -height)`; `position.z` is the
height in world units and `position.y` the depth row
([tilemaps.md](tilemaps.md#side-view-platformers)).

`pose.position` is a `vec3` `(x, y, z)`. Assigning a `vec2` or calling
`set_position(x, y)` keeps z; `set_position(x, y, z)` or a `vec3` sets it. Use
`position.xy` when you do 2D math with a `vec2`.

## Ray casting

From the mouse: `genie.camera.pointer_cast(scene, from_x, from_y, ignore=obj)`
casts from a world point to the ground point under the mouse, exact under
[perspective](perspective.md); `genie.camera.screen_to_world(x, y)` converts a
Game-view screen position to a ground point.

`genie.physics.ray_cast(scene, from_x, from_y, to_x, to_y)` returns the closest
physics shape on the segment: `hit`, `object` (`None` without a hit) and its
`object_id`, `x`, `y`, `normal_x`, `normal_y`,
`distance`. Optional keywords: `ignore` (an object, usually the caster),
`include_triggers`, `level` (the level, or a side-scroller's depth row, to cast
in), `all_levels` and `layers` (a string: only shapes on these
[collision layers](#collision-layers), e.g. `'Default, Enemy'`). A shape the ray starts inside is not reported.

Bodies in different levels or depth rows never touch, and a cast follows that: with
`ignore`, it sees what that object's body could touch, in the same level or row. Without
`ignore` and `level`, or with `all_levels=True`, it sees every one: the ground a hero in front
finds may then be scenery far behind.

`genie.physics.circle_cast(scene, from_x, from_y, to_x, to_y, radius)` moves a
circle instead of a point: the path of a ball. It takes the same keywords and
returns the same fields; `distance` is how far the circle got, and `centre_x`,
`centre_y` are its centre there. A shape it touches at the start is a hit at
distance 0 if the circle moves into it, and none if it moves away.

## Events by channel

`fn` of `self.subscribe(channel, fn)` gets a dictionary: `event['channel']`,
`event['source']` (an object or `None`) and `event['params']`, the keywords given to
`genie.publish`.

An action of an input map publishes on its channels when it changes. Its params are
`action` (the name), `phase` (`'started'`, `'performed'` or `'canceled'`), `player` (0, or
the [local player](input.md#local-players) whose device it was), and

| Kind of action | Params |
|---|---|
| `button` | `pressed`: `True` when it goes down, `False` when it is released |
| `axis1d` | `value` |
| `axis2d` | `value_x`, `value_y` |
| `gesture` | `gesture`, and what belongs to it, e.g. `x`, `y`, `direction`, `scale` |

One function can take several channels and tell them apart by `event['channel']`,
the name given to `subscribe`.

```python
def on_start(self):
    self.subscribe('table_shoot', self.on_shoot)    # a channel of the input map

def on_shoot(self, event):
    if event['params']['pressed']:
        ...
```

## Rigid bodies from scripts

Physics owns the position of a `Dynamic` body, so writing its pose does nothing.
Use the component's methods, applied at the next physics step:

| `self.object.rigidbody` | Effect |
|---|---|
| `.set_linear_velocity(x, y)`, `.apply_linear_impulse(x, y)` | Change its motion; read it from `.velocity`, which has the speed you set at once (an impulse shows after the step). |
| `.teleport(x, y)` | Put it somewhere else, with the same velocity. Nothing in between is touched. |

The body is made in the object's first physics step. In `on_create` and `on_start` it does
not exist yet and these requests are lost: set the pose and the `velocity` field instead.

Fields that make small, fast things such as balls behave:

- **`linear_friction`**: speed lost each second, the same at any speed, until the
  body stops. `linear_damping` takes a share instead, so a body creeps for long.
- **`restitution_combine`**: how the restitutions of two touching bodies make one:
  `Maximum` (the default), `Average`, `Multiply` or `Minimum`. When the two differ,
  the later one in this list is used. With `Minimum` on a ball, a soft wall stays
  soft.
- **`physics.step_rate`** in the project's settings
  (`"settings": {"physics": {"step_rate": 1920}}`): physics steps a second, 60 by default. Collisions are found once a step. A small body that moves a large
  part of its own size in one step leaves in a wrong direction, or passes through
  what it should hit: raise the rate until it moves less than a tenth of its size.
  The cost grows with the rate.

### Physics in pixels

In a scene with a `Vertical` physics plane, the scene's **Gravity** pulls every
body down, in world units per second squared, times the body's **Gravity Scale**.

The solver takes one world unit for a metre. In a game drawn in pixels a hero is
then as tall as a house: speeds are cut at 400 units a second, and a body
that lands stays sunk in the ground for some time. Tell it how many units make about a
metre, such as the size of a tile:

```json
"settings": {"physics": {"units_per_meter": 16}}
```

This changes only the solver's limits and tolerances, none of the game's numbers.

### Collision layers

By default everything collides with everything. To let a hurt hero pass through
enemies, or enemies through each other, name layers in the project's settings:

```json
"settings": {"physics": {"layers": ["Hero", "Enemy"]}}
```

A Rigidbody and a Trigger have two fields for them:

- **Collision Layer:** the one it is on; empty is `Default`, where tilemaps are too.
- **Collides With:** the layers it touches, `Default, Hero`; empty is every one,
  `None` is nothing.

Two objects touch when each one's list has the other's layer. Both fields can change while
playing: `self.object.rigidbody.collides_with = 'Default'`.
