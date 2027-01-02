# MIT License (c) 2026 Binary Dice Games
# The `genie` script API module (spec/23_scripting/DESIGN.md section 9).
#
# Embedded into the engine at build time (src/scripting/CMakeLists logic in
# src/CMakeLists.txt generates genie_module_py.inc from this file) and
# executed in every scripting VM before any user script. Native entry points
# live in the `_genie` module (script_runtime.cpp); engine objects are
# `_genie.Ref` proxies whose members are resolved by bison reflection.

import _genie
from vmath import vec2, vec3

Ref = _genie.Ref

# -- Parameter types ----------------------------------------------------------
# Declare a parameter as `jump: SoundRef = SoundRef('sfx/jump.wav')` to get an
# asset picker in the Inspector. On the instance, the parameter is the plain
# path string (so it can be passed straight to engine methods).

class AssetRef:
    def __init__(self, path=''):
        self.path = str(path)

    def __str__(self):
        return self.path

    def __repr__(self):
        return type(self).__name__ + '(' + repr(self.path) + ')'

class SoundRef(AssetRef):
    pass

class SceneRef(AssetRef):
    pass

class ScriptRef(AssetRef):
    pass

class Param:
    """Declares a parameter with Inspector attributes:
    `speed: float = Param(70.0, 'Walk Speed', range=(0, 500))`. On the class
    and its instances the attribute is the plain default, as if declared
    without Param. The attributes only guide the Inspector: they do not limit
    what a script assigns.

    name       Caption (default: the attribute's name).
    hint       Tooltip of the caption.
    category   Collapsible group the parameter is shown in.
    range      (min, max) of an int or a float.
    step       Drag increment of a float.
    options    Fixed choices, as a dropdown: a list of str for a str; a list
               of names (values 0, 1, ...) or a {name: value} dict for an int.
    color      Color picker, for a vec3 (r, g, b in 0..1).
    multiline  Lines of a multi-line text box, for a str.
    angle      Shown in degrees, for a float in radians.
    hidden     Not shown in the Inspector."""

    def __init__(self, default, name='', hint='', category='', range=None, step=None,
                 options=None, color=False, multiline=0, angle=False, hidden=False):
        self.default = default
        self.name = name
        self.hint = hint
        self.category = category
        self.range = range
        self.step = step
        self.options = options
        self.color = color
        self.multiline = multiline
        self.angle = angle
        self.hidden = hidden

    def __repr__(self):
        return 'Param(' + repr(self.default) + ')'

class NetVar:
    """Marks a class annotation as a network variable, replicated to every
    app (spec/39_networking section 12.3): `has_key: bool = NetVar(False)`.
    Read and write it through `self.net.has_key` (or `obj.net.has_key`).
    Kinds: bool, int, float, str, vec2, vec3, or an object (default None)."""

    def __init__(self, default=None):
        self.default = default

    def __repr__(self):
        return 'NetVar(' + repr(self.default) + ')'

class Saved:
    """Marks a class annotation as a saved variable (spec/43_persistence
    section 6.3): `coins: int = Saved(0)`. Read and write it as a normal
    attribute (`self.coins`); its value is written into saves taken of the
    object and restored when a save is loaded. Kinds: bool, int, float, str,
    vec2, vec3."""

    def __init__(self, default=None):
        self.default = default

    def __repr__(self):
        return 'Saved(' + repr(self.default) + ')'

_RPCS = []

def rpc(fn):
    """Decorator: the method may be called from other apps through
    `genie.send` (forwarded to the host or owner) or
    `genie.multiplayer.broadcast`. Methods without it are never called
    remotely. A class-level tuple `rpc = ('name', ...)` works too."""
    _RPCS.append(fn)
    return fn

_ASSET_KINDS = [(SoundRef, 'sound'), (SceneRef, 'scene'),
                (ScriptRef, 'script'), (AssetRef, 'asset')]

# -- Behaviour ----------------------------------------------------------------

class Behaviour:
    """Base class of every game script (Unity's MonoBehaviour).

    The engine sets `self.object` (the owning object, a Ref), `self.scene`
    (its scene) and `self.slot` (slot index in its ScriptComponent) before
    `on_create()` runs. Declared parameters (class annotations with defaults)
    are applied from the slot's saved params first.

    Callbacks (all optional): on_create, on_enable, on_start, on_tick(dt),
    on_late_tick(dt), on_disable, on_destroy, on_param_changed(name) (its value
    in the slot was changed while the game runs, and is set already),
    on_enter(other), on_exit(other),
    on_collide(other), on_contact(contact) (the same collision with details:
    contact['other'], ['speed'], ['point'], ['normal']), on_collide_end(other),
    on_level_changed(level) (a
    FloorAgentComponent moved the object to another level), on_falling() and
    on_landed(height) (it walked off a ledge, and reached the floor below
    having fallen `height` world units),
    on_animation_start(name),
    on_animation_end(name), on_sprite_points(event) (an animation frame with
    named pivots was shown: event["points"] maps each pivot name to its world
    position, event["image"]/["animation"], and event["cell"] on tilemaps),
    on_particles_done(), on_path_end(), on_click(event),
    on_load_started(info), on_load_progress(info), on_load_finished(info),
    on_pointer_enter(event), on_pointer_exit(event), on_ui_click(event),
    on_ui_state_changed(event), on_ui_focus_changed(event), on_ui_panel_opened(event),
    on_ui_panel_closed(event), on_value_changed(value),
    on_value_committed(value), on_ui_submit(text) (game UI widgets and panels;
    a widget also calls on_click, on_toggle(on), on_submit(text) and
    on_scrolled(position) on its own object's scripts),
    on_message(name, args, kwargs), on_net_changed(name, old, new),
    on_save() (before this object is saved), on_restore() (after it was
    restored from a save, after on_start), on_game_saved(slot, error) and
    on_game_loaded(slot, error) (error is None on success),
    on_language_changed(language).
    """

    def start(self, generator):
        """Run a generator as a coroutine; returns a handle with stop()."""
        return Coroutine(_genie.start_coroutine(self, generator))

    def subscribe(self, channel, fn, source=None):
        """Call fn(event) for every event_manager event on `channel`
        (optionally only those whose source is `source`)."""
        return _genie.subscribe(self, channel, fn, source)

    def unsubscribe(self, subscription):
        _genie.unsubscribe(self, subscription)

    def log(self, *args):
        _genie.log(self, 1, ' '.join([str(a) for a in args]))

    def warn(self, *args):
        _genie.log(self, 2, ' '.join([str(a) for a in args]))

    @property
    def enabled(self):
        return _genie.slot_enabled(self)

    @property
    def net(self):
        """This object's network variables (`self.net.<name>`)."""
        return _genie.net_proxy(self.object)

    @property
    def is_host(self):
        """This app hosts the network session (offline: True)."""
        return _genie.net_role(self, 0)

    @property
    def is_owner(self):
        """This app owns the object (offline or not networked: True)."""
        return _genie.net_role(self, 1)

    @property
    def is_authority(self):
        """This app is the object's authority (offline: True)."""
        return _genie.net_role(self, 2)


class ServerBehaviour(Behaviour):
    """A Behaviour whose instances exist only on the network host (every
    app offline). Use it for game rules (spec/39_networking section 12.1)."""
    pass


class OwnerBehaviour(Behaviour):
    """A Behaviour whose instances exist only on the object's owner: the
    app controlling it (input, camera). On a non-networked object, and
    offline, it runs on every app. An ownership change destroys and
    creates instances; keep state that must survive in NetVars."""
    pass


class Coroutine:
    def __init__(self, handle):
        self._handle = handle

    def stop(self):
        _genie.stop_coroutine(self._handle)

    @property
    def running(self):
        return _genie.coroutine_running(self._handle)


# -- Coroutine yields (spec/15_coroutines semantics) --------------------------

def next_frame():
    return ('frames', 1)

def wait_frames(n):
    return ('frames', int(n))

def wait_seconds(seconds):
    return ('seconds', float(seconds))

def wait_until(predicate):
    return ('until', predicate)

def wait_while(predicate):
    return ('until', lambda: not predicate())

# -- Time ---------------------------------------------------------------------

class _Time:
    @property
    def dt(self):
        return _genie.time_value(0)

    @property
    def time(self):
        return _genie.time_value(1)

    @property
    def frame(self):
        return int(_genie.time_value(2))

    @property
    def unscaled_dt(self):
        """This frame's real-time delta, ignoring ``scale`` (UI, menus)."""
        return _genie.time_value(3)

    @property
    def left(self):
        """Seconds this callback (or coroutine step) may still run before the
        engine stops the script. Long work checks it, and goes on in the next
        frame when little is left."""
        return _genie.time_left()

    @property
    def scale(self):
        """Game time scale: 1 = real time, 0 = paused (physics, animation,
        particles, coroutines and ``dt`` stop; UI and audio keep running)."""
        return _genie.time_value(4)

    @scale.setter
    def scale(self, value):
        _genie.set_time_scale(float(value))

time = _Time()

# -- Math helpers --------------------------------------------------------------

def clamp(x, lo, hi):
    return lo if x < lo else (hi if x > hi else x)

def lerp(a, b, t):
    return a + (b - a) * t

def move_towards(current, target, max_delta):
    if isinstance(current, (vec2, vec3)):
        delta = target - current
        dist = delta.length()
        if dist <= max_delta or dist == 0:
            return target
        return current + delta * (max_delta / dist)
    if abs(target - current) <= max_delta:
        return target
    return current + max_delta * (1 if target > current else -1)

# -- Events -------------------------------------------------------------------

def send(target, name, *args, **kwargs):
    """Call `name(*args, **kwargs)` on every script of `target` that defines
    it, or `on_message(name, args, kwargs)` on scripts that don't, at the next
    script dispatch point (queued, never re-entrant). As everywhere in
    PocketPy, keyword arguments only bind to parameters with defaults."""
    params = {}
    for i in range(len(args)):
        params[str(i)] = args[i]
    for k, v in kwargs.items():
        params[k] = v
    _genie.send(target, name, params)

def publish(channel, source=None, **params):
    """Publish an event_manager event (other scripts' subscribe(), C++ code)."""
    _genie.publish(channel, source, params)

# -- Game state ---------------------------------------------------------------

class _Scenes:
    def find(self, name, scene=None):
        """First object named `name` (in `scene`, or any loaded scene)."""
        return _genie.find_object(name, scene)

    def find_all(self, name, scene=None):
        return _genie.find_objects(name, scene)

    def find_by_tag(self, tag, scene=None):
        return _genie.find_by_tag(tag, scene)

    def objects_with(self, component_class, scene=None):
        return _genie.objects_with(component_class, scene)

    def spawn(self, name, at=None, components=None, parent=None, scene=None, layer=None, owner=None):
        """Create an object now. `components` maps component class names to
        dicts of field values, e.g. {'PoseComponent': {}, 'TriggerComponent':
        {'width': 10.0}}. A PoseComponent is added when `at` is given.
        `owner` (network host only) makes that peer the owner of the
        object's NetworkComponent."""
        if owner is not None:
            _genie.mp_check_owner(owner)
        obj = _genie.spawn(name, at, components or {}, parent, scene, layer)
        if owner is not None:
            _genie.assign_owner(obj, owner)
        return obj

    def clone(self, original, name=None, at=None, parent=None, owner=None):
        """Deep-copy `original` with fresh ids. A copy of a prefab
        instance root stays linked to its prefab. `owner`: as in spawn()."""
        if owner is not None:
            _genie.mp_check_owner(owner)
        obj = _genie.clone(original, name, at, parent)
        if owner is not None:
            _genie.assign_owner(obj, owner)
        return obj

    def instantiate(self, prefab, at=None, parent=None, name=None, scene=None, layer=None, owner=None):
        """Create a linked instance of a .prefab asset (a sandbox path such
        as 'prefabs/enemy.prefab'), like spawn() but from the prefab.
        `owner`: as in spawn()."""
        if owner is not None:
            _genie.mp_check_owner(owner)
        obj = _genie.instantiate(prefab, at, parent, name, scene, layer)
        if owner is not None:
            _genie.assign_owner(obj, owner)
        return obj

    def destroy(self, obj):
        """Remove `obj` (and its children) at the end of this frame."""
        _genie.destroy(obj)

    def load(self, path, name=None):
        """Load a scene file at the end of this frame, replacing the scene
        named `name` (default: the calling script's own scene)."""
        _genie.load_scene(path, name)

    def load_async(self, path, name=None, loading_scene=None, activate=None, preload=None):
        """Load a scene file in the background as `name` (default: the calling
        script's own scene). `loading_scene` names a loaded scene to show
        meanwhile. `activate` switches to the new scene when done (default:
        only with a loading screen or over the current scene); otherwise call
        set_active(). Progress arrives in Behaviour.on_load_*(info)."""
        _genie.load_scene_async(path, name, loading_scene, activate, list(preload or []))

    def set_active(self, name):
        """Make the loaded scene `name` the running one, from the next frame."""
        _genie.set_active_scene(name)

    def unload(self, name):
        """Unload scene `name` at the end of this frame."""
        _genie.unload_scene(name)

    @property
    def previous(self):
        """Name of the scene that ran before this one (loading screens are
        skipped), or ''. Unload it to free it."""
        return _genie.previous_scene()

    @property
    def names(self):
        return _genie.scene_names()

scene = _Scenes()

class World:
    """A `.world` asset: scenes laid out on one map (docs/worlds.md). Each
    scene keeps its own coordinates; these methods convert between them and
    the world's. A scene is given as its path ('scenes/cave.scene') or as a
    loaded scene (`self.scene`). Points are vec2 or vec3, and come back as
    the same type. A scene that is not in the world raises RuntimeError."""

    def __init__(self, path):
        self.path = str(path)
        self._asset = _genie.load_world(self.path)

    def _file(self, scene):
        return scene if isinstance(scene, str) else _genie.scene_file(scene)

    def _convert(self, convert, scene, point):
        if isinstance(point, vec2):
            p = convert(self._file(scene), point.x, point.y, 0.0)
            return vec2(p.x, p.y)
        return convert(self._file(scene), point.x, point.y, point.z)

    def to_world(self, scene, point):
        """World position of `point`, given in `scene`'s coordinates."""
        return self._convert(self._asset.scene_to_world, scene, point)

    def to_scene(self, scene, point):
        """Position in `scene`'s coordinates of the world point `point`."""
        return self._convert(self._asset.world_to_scene, scene, point)

    def convert(self, point, from_scene, to_scene):
        """The same place seen from another scene: where to put the player
        of `from_scene` in `to_scene`."""
        return self.to_scene(to_scene, self.to_world(from_scene, point))

    def scene_at(self, point):
        """Path of the scene whose bounds contain the world point, or None."""
        z = 0.0 if isinstance(point, vec2) else point.z
        return self._asset.scene_at(point.x, point.y, z) or None

    def neighbour(self, scene, point):
        """Path of the scene at `point`, given in `scene`'s coordinates, or
        None: the scene to load when the player walks out of `scene`."""
        return self.scene_at(self.to_world(scene, point))

    def bounds(self, scene):
        """(left, top, right, bottom) of `scene` in its own coordinates. In a
        side-view world the vertical axis is -z."""
        return tuple(self._asset.scene_bounds(self._file(scene)))

    @property
    def scenes(self):
        """Paths of the world's scenes."""
        import json
        return json.loads(self._asset.scenes_json())

def world(path):
    """The `.world` asset at `path`, e.g. genie.world('worlds/main.world')."""
    return World(path)

class _App:
    def quit(self):
        """End the game: closes the player (GameShell). Ignored, with a log
        line, while playing inside the editor, like Unity's Application.Quit."""
        _genie.quit()

app = _App()

class _Platform:
    """What the game runs on (docs/platforms.md)."""

    def __init__(self):
        self._info = None

    def _get(self, key):
        if self._info is None:
            import json
            self._info = json.loads(_genie.platform_json())
        return self._info[key]

    @property
    def os(self):
        """'windows', 'linux', 'macos', 'android', 'ios' or 'browser'."""
        return self._get('os')

    @property
    def mobile(self):
        """True on a phone or tablet, in its browser too."""
        return self._get('mobile')

    @property
    def touch(self):
        """True when the main pointer is a finger."""
        return self._get('touch')

    @property
    def quality(self):
        """'low', 'medium' or 'high'."""
        return self._get('quality')

    @property
    def cpu_cores(self):
        """Logical cores; 0 if unknown."""
        return self._get('cpu_cores')

    @property
    def memory_mb(self):
        """System memory; 0 if unknown."""
        return self._get('memory_mb')

    @property
    def tags(self):
        """The tags that apply, as in genie.project's "platforms"."""
        return list(self._get('tags'))

    def has(self, tag):
        """True when the tag applies; ValueError for one that does not exist."""
        if tag not in self._get('all_tags'):
            raise ValueError('unknown platform tag: ' + str(tag))
        return tag in self._get('tags')

    def setting(self, path, default=None):
        """The project setting at a dotted path ('game.max_enemies'), with the
        platform's own values applied; default when it is not set. Reads
        game.* (your own), video.*, render.*, audio.* and controls.*."""
        import json
        v = json.loads(_genie.config_json(str(path)))
        return default if v is None else v

platform = _Platform()

def open_url(url):
    """Open a web address (https:// or http://, else ValueError) in the
    player's browser. False when that is not possible here."""
    return _genie.open_url(url)

audio = _genie.manager('audio')
input = _genie.manager('input')
nav = _genie.manager('nav')
physics = _genie.manager('physics')
assets = _genie.manager('assets')
animation = _genie.manager('animation')
class _Vision:
    """What viewers see (spec/52_visibility): points are world (x, y) pairs
    of the active scene, ``channel`` picks which viewers answer."""

    def can_see(self, x, y, channel=1):
        """True if a viewer of ``channel`` sees the point now."""
        return bool(_genie.manager('vision').can_see(x, y, channel))

    def why(self, x, y, channel=1):
        """'visible', 'out_of_range', 'out_of_view', 'blocked' or 'dark'."""
        return _genie.manager('vision').why(x, y, channel)

    def visibility_of(self, obj, channel=1):
        """Fraction (0..1) of ``obj`` (a Ref or object id) that is seen."""
        return _genie.manager('vision').visibility_of(int(_Ui._oid(obj)), channel)

    def line_of_sight(self, x0, y0, x1, y1, mask=1):
        """True if no occluder of ``mask`` crosses the segment."""
        return bool(_genie.manager('vision').line_of_sight(x0, y0, x1, y1, mask))

    def light_level(self, x, y):
        """The illumination level at the point."""
        return _genie.manager('vision').light_level(x, y)

    def reveal(self, map_obj, cells):
        """Mark cells [x0, y0, ...] of a vision map (a Ref or object id) as
        explored."""
        _genie.manager('vision').reveal(int(_Ui._oid(map_obj)), [int(c) for c in cells])

    def clear(self, map_obj=None):
        """Forget the cells of a vision map, or of every map."""
        _genie.manager('vision').clear(0 if map_obj is None else int(_Ui._oid(map_obj)))

vision = _Vision()


class _Packages:
    """Package mounting (spec/36_asset_packages), for content chosen at run
    time. Each mount() is one reference; unmount() drops one. In the editor
    and an unbuilt project only references are counted."""

    def mount(self, name):
        _genie.manager('packages').mount(name)

    def unmount(self, name):
        _genie.manager('packages').unmount(name)

    def download(self, name):
        """Start downloading a package ahead of need (a built game with a
        packages_url); returns at once. See download_status()."""
        import json
        return json.loads(_genie.manager('packages').download(name))

    def download_status(self, name):
        """{'state': 'idle'|'downloading'|'ready'|'failed',
        'progress': 0..1, 'error': str}"""
        import json
        return json.loads(_genie.manager('packages').download_status(name))

    def mounted(self):
        """[{'name': str, 'references': int}, ...] sorted by name."""
        import json
        return json.loads(_genie.manager('packages').mounted_json())

    def find_package(self, path):
        """The package holding `path`, or ''."""
        return _genie.manager('packages').find_package(path)

packages = _Packages()

class _I18n:
    """Localization (spec/44_game_ui section 8): the shipped .lang tables,
    the current language and translation. Texts whose content is '$$KEY'
    update by themselves; scripts call tr() for strings they build."""

    def _mgr(self):
        m = _genie.manager('localization')
        if m is None:
            raise RuntimeError('no localization manager')
        return m

    def tr(self, text, *args):
        """Translate `text` ('$$KEY' or plain text, returned unchanged),
        filling {0}, {1}, ... (and {0:n} numbers, {0:p} percents) from args."""
        return self._mgr().translate(str(text), '\x1f'.join([str(a) for a in args]))

    def trn(self, key, count, *args):
        """The plural form of `key` ('$$KEY' or 'KEY') for `count`; {0} is
        the count, args follow from {1}."""
        return self._mgr().translate_plural(str(key), int(count), '\x1f'.join([str(a) for a in args]))

    @property
    def language(self):
        """The current language code ('en', 'es-MX', ...)."""
        return self._mgr().language()

    def set_language(self, code):
        """Switch language (saved as the player's choice); every '$$KEY'
        text updates and Behaviour.on_language_changed(code) runs. Raises
        ValueError for a malformed code."""
        try:
            self._mgr().set_language(str(code))
        except RuntimeError as e:
            raise ValueError(str(e))

    def languages(self):
        """[{'code': str, 'name': str}, ...] in shipping order."""
        import json
        return json.loads(self._mgr().languages_json())

i18n = _I18n()

class _Ui:
    """Game UI queries (spec/44_game_ui section 6)."""

    def is_pointer_over_ui(self):
        """True while the pointer is over an interactable or input-blocking
        UI element this frame; world clicks are suppressed then."""
        return bool(_genie.manager('ui').pointer_over_ui())

    def focus(self, obj):
        """Give gamepad/keyboard focus to ``obj`` (an object Ref, object id
        or None to clear it), on the next UI pass."""
        _genie.manager('ui').request_focus(int(_Ui._oid(obj)))

    def focused(self):
        """The object id of the focused widget, or None."""
        oid = int(_genie.manager('ui').focused())
        return oid or None

    def open(self, panel):
        """Open the panel object ``panel`` (Ref or id; it needs a
        UiPanelComponent) on the next UI pass; a panel already open pops
        back to it."""
        _genie.manager('ui').request_open(int(_Ui._oid(panel)))

    def close(self, panel):
        """Close ``panel`` and the panels above it, on the next UI pass."""
        _genie.manager('ui').request_close(int(_Ui._oid(panel)))

    def top_panel(self):
        """The object id of the top open panel, or None."""
        oid = int(_genie.manager('ui').top_panel())
        return oid or None

    @staticmethod
    def _oid(obj):
        # Object ids are unsigned 32-bit; engine int arguments are signed.
        oid = 0 if obj is None else (obj if isinstance(obj, int) else obj.object_id)
        oid = int(oid) & 0xFFFFFFFF
        return oid - 0x100000000 if oid >= 0x80000000 else oid

    def back(self):
        """Close the top panel of the front-most canvas (the Back action),
        on the next UI pass."""
        _genie.manager('ui').back()

ui = _Ui()


class _Camera:
    """The Game view's camera: exact screen <-> ground conversion, with the
    camera's ground perspective included (spec/49_fake_perspective)."""

    def screen_to_world(self, x, y):
        """The ground point (x, y) under a screen position of the Game view."""
        r = _genie.manager('ui').screen_to_world(x, y)
        return (r.x, r.y)

    def world_to_screen(self, x, y):
        """The screen position of the ground point (x, y)."""
        r = _genie.manager('ui').world_to_screen(x, y)
        return (r.x, r.y)

    @property
    def direction(self):
        """Where the Game view looks: "North", "East", "South" or "West"."""
        return str(_genie.manager('ui').view_direction())

    @property
    def pitch(self):
        """How the Game view looks at the scene: "Top", "Side" or
        "Isometric"."""
        return str(_genie.manager('ui').view_pitch())

    @property
    def view_size(self):
        """How much the Game view shows, (width, height) in world units at the
        camera's own depth; None before its first frame. With ``video.fit``
        "expand" it depends on the player's screen: use it to keep the camera
        inside a level."""
        r = _genie.manager('ui').view_size()
        return (r.x, r.y) if r.x > 0 else None

    def view_to_world(self, dx, dy):
        """A screen direction as a world direction, so that "up" on a stick
        or key moves up the screen in every view direction. Lengths are
        ground lengths: an isometric view draws depth at half its size."""
        r = _genie.manager('ui').view_to_world(dx, dy)
        return (r.x, r.y)

    def world_to_view(self, dx, dy):
        """A world direction as a screen direction."""
        r = _genie.manager('ui').world_to_view(dx, dy)
        return (r.x, r.y)

    def pointer_world(self):
        """The ground point under the mouse (or touch), or None when it is
        not over the Game view."""
        r = _genie.manager('ui').pointer_world()
        return (r.x, r.y) if r.inside else None

    def pointer_cast(self, scene, from_x, from_y, ignore=None, include_triggers=False):
        """Ray cast on the ground from (from_x, from_y) to the point under
        the mouse, exact under perspective. Returns what
        ``genie.physics.ray_cast`` returns, or None when the pointer is not
        over the Game view."""
        p = self.pointer_world()
        if p is None:
            return None
        if ignore is None:
            return physics.ray_cast(scene, from_x, from_y, p[0], p[1],
                                    include_triggers=include_triggers)
        return physics.ray_cast(scene, from_x, from_y, p[0], p[1],
                                ignore=ignore, include_triggers=include_triggers)


camera = _Camera()

class _Settings:
    """The player's settings (bool, number or string values), persisted by
    the engine in settings.json; keys such as ``audio.music_volume``,
    ``locale.language`` and ``ui.scale`` are applied by the engine
    (spec/44_game_ui section 8.2)."""

    def get(self, key, default=None):
        import json
        v = json.loads(_genie.manager('settings').get_json(str(key)))
        return default if v is None else v

    def set(self, key, value):
        """Set a setting; returns True when it changed."""
        import json
        if not isinstance(value, (bool, int, float, str)):
            raise TypeError('settings values are bool, int, float or str')
        return bool(_genie.manager('settings').set_json(str(key), json.dumps(value)))

    def keys(self):
        import json
        return json.loads(_genie.manager('settings').keys_json())

settings = _Settings()

class _Cursor:
    """The mouse cursor over the game (docs/scripting.md)."""

    def set(self, path):
        """Show the `.cursor` asset at `path`, e.g. genie.cursor.set('cursors/hand.cursor').
        An animated cursor starts from its first frame, unless it is the one
        in use already. None: the system's cursor."""
        _genie.manager('cursor').set_cursor('' if path is None else str(path))

    def reset(self):
        """Back to the system's cursor."""
        _genie.manager('cursor').set_cursor('')

    @property
    def path(self):
        """The cursor in use; '' is the system's."""
        return _genie.manager('cursor').cursor()

    @property
    def mode(self):
        """Who draws the cursor: 'None' (there is none), 'System' or 'Sprite'
        (the engine, into the picture, so post effects change it too)."""
        return _genie.manager('cursor').mode()

    @mode.setter
    def mode(self, value):
        _genie.manager('cursor').set_mode(str(value))

cursor = _Cursor()

class _Storage:
    """Save data: JSON-compatible values (bool/int/float/str/list/dict),
    persisted per session by save(). Scripts never see a file path."""

    def get(self, key, default=None):
        return _genie.__storage__.get(str(key), default)

    def set(self, key, value):
        _genie.__storage__[str(key)] = value

    def delete(self, key):
        _genie.__storage__.pop(str(key), None)

    def keys(self):
        return list(_genie.__storage__.keys())

    def save(self):
        import json
        _genie.storage_write(json.dumps(_genie.__storage__))

storage = _Storage()

def _object_ids(objects):
    if objects is None:
        return []
    if isinstance(objects, Ref):
        objects = [objects]
    return list(objects)

class _Globals:
    """The global tree (spec/43_persistence section 3.1): objects that
    survive scene loading, for data that belongs to the playthrough
    (inventory, health, quest flags). Only scripts run there."""

    @property
    def scene(self):
        """The global scene, a Ref."""
        return _genie.global_scene()

    def find(self, name):
        return _genie.find_object(name, '__global')

    def find_all(self, name):
        return _genie.find_objects(name, '__global')

    def find_by_tag(self, tag):
        return _genie.find_by_tag(tag, '__global')

    def objects_with(self, component_class):
        return _genie.objects_with(component_class, '__global')

    def spawn(self, name, components=None, parent=None, layer=None):
        """Create a global object now (see genie.scene.spawn)."""
        if parent is not None:
            return scene.spawn(name, None, components, parent)
        return scene.spawn(name, None, components, None, '__global', layer)

    def instantiate(self, prefab, parent=None, name=None, layer=None):
        if parent is not None:
            return scene.instantiate(prefab, None, parent, name)
        return scene.instantiate(prefab, None, None, name, '__global', layer)

globals = _Globals()

class _Save:
    """Saving and loading game progress (spec/43_persistence). Both run in
    the background; results arrive in Behaviour.on_game_saved(slot, error)
    and on_game_loaded(slot, error). Slots are names of 1-64 characters
    A-Z a-z 0-9 _ -."""

    def save(self, slot, objects=None, scene=False, globals=True, meta=None):
        """Save `objects` (Refs or ids of subtree roots in the active
        scene), the whole active `scene`, and the global tree (`globals`).
        `meta` is a dict of bool/int/float/str shown by list()."""
        return _genie.save_game(str(slot), _object_ids(objects), bool(scene), bool(globals), meta)

    def load(self, slot, loading_scene=None, reload_scene=False):
        """Restore a save. Loads the saved level first when it is not the
        active one (showing `loading_scene` meanwhile)."""
        return _genie.load_game(str(slot), loading_scene, bool(reload_scene))

    def list(self):
        """[{'slot', 'created', 'play_time', 'active_scene', 'meta', ...}],
        newest first."""
        return _genie.list_saves()

    def info(self, slot):
        return _genie.save_info(str(slot))

    def exists(self, slot):
        return _genie.save_exists(str(slot))

    def delete(self, slot):
        _genie.delete_save(str(slot))

    def reset_globals(self):
        """Start a new game: re-seed the global tree next frame."""
        _genie.reset_globals()

    def stash(self, key, objects):
        """Keep copies of `objects` in the global tree under `key`, e.g. a
        level's dynamic content before leaving it."""
        _genie.stash(str(key), _object_ids(objects))

    def unstash(self, key):
        """Put a stash back into the active scene (next frames)."""
        return _genie.unstash(str(key))

    def has_stash(self, key):
        return _genie.has_stash(str(key))

    def clear_stash(self, key=None):
        _genie.clear_stash('' if key is None else str(key))

save = _Save()

class _Net:
    """HTTP access, limited to `scripting.net.allowed_hosts` (empty by
    default, so every request raises PermissionError)."""

    def get(self, url, on_done):
        _genie.net_request('GET', url, '', on_done)

    def post(self, url, body, on_done):
        _genie.net_request('POST', url, str(body), on_done)

net = _Net()

class _Multiplayer:
    """The network session (spec/39_networking section 12.2). `genie.net`
    is the HTTP API; this is multiplayer. Offline: not active, the local app
    is the host and peer 1."""

    @property
    def active(self):
        return _genie.mp_state(0)

    @property
    def is_host(self):
        return _genie.mp_state(1)

    @property
    def local_peer(self):
        return _genie.mp_state(2)

    @property
    def sender(self):
        """Inside a remote call: the calling peer; otherwise the local peer."""
        return _genie.mp_state(3)

    def peers(self):
        """[{'id': int, 'name': str, 'rtt_ms': float}, ...], this app included."""
        return _genie.mp_peers()

    def host(self, port, mode='client_server'):
        _genie.mp_host(int(port), str(mode))

    def connect(self, address, port):
        _genie.mp_connect(str(address), int(port))

    def disconnect(self):
        _genie.mp_disconnect()

    def predicted(self, obj):
        """True when this app runs `obj` ahead of the host
        (spec/46_network_prediction); False offline and on the host."""
        return _genie.mp_predicted(obj)

    def broadcast(self, target, name, *args, **kwargs):
        """Call the `@genie.rpc` method `name` on `target`'s scripts on every
        app, this one included. Allowed on the host and on the target's
        authority."""
        params = {}
        for i in range(len(args)):
            params[str(i)] = args[i]
        for k, v in kwargs.items():
            params[k] = v
        _genie.mp_broadcast(target, name, params)

multiplayer = _Multiplayer()

# -- Runtime helpers (called by the engine, not by scripts) --------------------

_BASES = (Behaviour, ServerBehaviour, OwnerBehaviour)

def _role(cls):
    """0: every app, 1: the host (ServerBehaviour), 2: the owner."""
    if issubclass(cls, ServerBehaviour):
        return 1
    if issubclass(cls, OwnerBehaviour):
        return 2
    return 0

def _find_behaviour(module, class_name):
    found = []
    for name, value in module.__dict__.items():
        if isinstance(value, type) and value not in _BASES and issubclass(value, Behaviour):
            if class_name and name != class_name:
                continue
            if value.__module__ == module.__name__ or class_name:
                found.append(value)
    return found

_CALLBACKS = ['on_create', 'on_enable', 'on_start', 'on_tick', 'on_late_tick', 'on_disable', 'on_param_changed',
              'on_destroy', 'on_enter', 'on_exit', 'on_collide', 'on_contact', 'on_collide_end',
              'on_animation_start', 'on_animation_end', 'on_became_visible',
              'on_became_hidden', 'on_sprite_points', 'on_particles_done', 'on_path_end', 'on_click',
              'on_pointer_enter', 'on_pointer_exit', 'on_message',
              'on_load_started', 'on_load_progress', 'on_load_finished', 'on_net_changed',
              'on_save', 'on_restore', 'on_game_saved', 'on_game_loaded',
              'on_language_changed', 'on_ui_click', 'on_ui_state_changed',
              'on_ui_focus_changed', 'on_ui_panel_opened', 'on_ui_panel_closed',
              'on_value_changed', 'on_value_committed', 'on_ui_submit',
              'on_toggle', 'on_submit', 'on_scrolled', 'on_level_changed',
              'on_falling', 'on_landed']

def _callbacks(cls):
    return [c for c in _CALLBACKS if hasattr(cls, c)]

def _param_kind(default):
    for t, kind in _ASSET_KINDS:
        if isinstance(default, t):
            return kind
    if isinstance(default, bool):
        return 'bool'
    if isinstance(default, int):
        return 'int'
    if isinstance(default, float):
        return 'float'
    if isinstance(default, str):
        return 'str'
    if isinstance(default, vec2):
        return 'vec2'
    if isinstance(default, vec3):
        return 'vec3'
    return None

def _own_params(cls):
    """{name: Param} declared by @p cls itself. The first call replaces each
    Param on the class with its default, so scripts only see plain values."""
    own = cls.__dict__.get('__genie_params__', None)
    if own is None:
        own = {}
        for name, value in list(cls.__dict__.items()):
            if isinstance(value, Param):
                own[name] = value
        for name, param in own.items():
            setattr(cls, name, param.default)
        cls.__genie_params__ = own
    return own

def _is_number(value):
    return isinstance(value, (int, float)) and not isinstance(value, bool)

def _param_options(options, kind, default):
    """[(label, value)] of a Param's options (value: the index for a str)."""
    out = []
    if kind == 'int' and isinstance(options, dict):
        for label, value in options.items():
            out.append((label, value))
    elif kind in ('int', 'str') and isinstance(options, (list, tuple)):
        for label in options:
            out.append((label, len(out)))
    else:
        raise TypeError('options needs a list of str for a str or int default, or a dict for an int')
    if len(out) == 0:
        raise ValueError('options is empty')
    found = False
    for label, value in out:
        if not isinstance(label, str) or label == '' or '\n' in label:
            raise TypeError('options must be non-empty, single-line str')
        if not isinstance(value, int) or isinstance(value, bool):
            raise TypeError('the values of options must be int')
        if default == (label if kind == 'str' else value):
            found = True
    if not found:
        raise ValueError('the default ' + repr(default) + ' is not one of options')
    return out

def _param_attributes(param, kind, default):
    """[(attribute, *arguments)] of @p param for the engine
    (script_runtime.cpp add_param_attribute()); raises on a wrong use."""
    out = []
    for text in (param.name, param.hint, param.category):
        if not isinstance(text, str):
            raise TypeError('name, hint and category must be str')
    if param.hint:
        out.append(('hint', param.hint))
    if param.category:
        out.append(('category', param.category))
    if param.range is not None:
        if kind not in ('int', 'float'):
            raise TypeError('range needs an int or float default')
        r = param.range
        if not isinstance(r, (tuple, list)) or len(r) != 2 or not _is_number(r[0]) or not _is_number(r[1]):
            raise TypeError('range must be (min, max)')
        if r[0] >= r[1]:
            raise ValueError('range must have min < max')
        out.append(('range', float(r[0]), float(r[1])))
    if param.step is not None:
        if kind != 'float':
            raise TypeError('step needs a float default')
        if not _is_number(param.step) or param.step <= 0:
            raise ValueError('step must be a number > 0')
        out.append(('step', float(param.step)))
    if param.options is not None:
        out.append(('options', _param_options(param.options, kind, default)))
    if param.color:
        if kind != 'vec3':
            raise TypeError('color needs a vec3 default')
        out.append(('color',))
    if param.multiline:
        if kind != 'str':
            raise TypeError('multiline needs a str default')
        out.append(('multiline', int(param.multiline)))
    if param.angle:
        if kind != 'float':
            raise TypeError('angle needs a float default')
        out.append(('angle',))
    if param.hidden:
        out.append(('hidden',))
    return out

def _param_schema(cls):
    """[(name, kind, default, caption, attributes)] of the class's
    parameters, base classes first, in declaration order. Raises for a wrong
    Param."""
    chain = []
    c = cls
    while c is not None and c not in _BASES and c is not object:
        chain.insert(0, c)
        c = c.__base__
    names = []
    params = {}  # a subclass overriding just the value keeps the attributes
    for c in chain:
        own = _own_params(c)
        for name in own:
            if name not in c.__annotations__ or name.startswith('_'):
                raise TypeError('Param ' + name + ': declare it as `name: type = Param(...)`, ' +
                                'with a name not starting with "_"')
            params[name] = own[name]
        for name in c.__annotations__:
            if name not in names and not name.startswith('_'):
                names.append(name)
    out = []
    for name in names:
        if not hasattr(cls, name):
            continue
        default = getattr(cls, name)
        kind = _param_kind(default)
        param = params.get(name, None)
        if param is not None and kind != _param_kind(param.default):
            param = None
        if kind is None:
            if param is not None:
                raise TypeError('Param ' + name + ': unsupported default ' + repr(default))
            continue
        if kind in ('sound', 'scene', 'script', 'asset'):
            default = str(default)
        caption = name
        attributes = []
        if param is not None:
            try:
                attributes = _param_attributes(param, kind, default)
            except (TypeError, ValueError) as e:
                raise TypeError('Param ' + name + ': ' + str(e))
            caption = param.name or name
        out.append((name, kind, default, caption, attributes))
    return out

def _netvar_schema(cls):
    """[(name, kind, default)] of the class's NetVars; kind 'object' for a
    default of None."""
    out = []
    seen = []
    c = cls
    while c is not None and c not in _BASES and c is not object:
        ann = c.__annotations__
        for name in ann:
            if name in seen or name.startswith('_'):
                continue
            seen.append(name)
            marker = getattr(cls, name, None)
            if not isinstance(marker, NetVar):
                continue
            default = marker.default
            if default is None:
                out.append((name, 'object', None))
                continue
            kind = _param_kind(default)
            if kind not in ('bool', 'int', 'float', 'str', 'vec2', 'vec3'):
                raise TypeError('NetVar ' + name + ': unsupported kind of default ' + repr(default))
            out.append((name, kind, default))
        c = c.__base__
    return out

def _rpc_names(cls):
    out = []
    declared = getattr(cls, 'rpc', None)
    if isinstance(declared, (tuple, list)):
        for n in declared:
            out.append(str(n))
    c = cls
    while c is not None and c not in _BASES and c is not object:
        for name, value in c.__dict__.items():
            if name in out:
                continue
            for fn in _RPCS:
                if value is fn:
                    out.append(name)
                    break
        c = c.__base__
    return out

def _saved_schema(cls):
    """[(name, default)] of the class's Saved variables."""
    out = []
    seen = []
    c = cls
    while c is not None and c not in _BASES and c is not object:
        ann = c.__annotations__
        for name in ann:
            if name in seen or name.startswith('_'):
                continue
            seen.append(name)
            marker = getattr(cls, name, None)
            if isinstance(marker, Saved):
                out.append((name, marker.default))
        c = c.__base__
    return out

def _make(cls, obj, scn, slot, params, saved):
    inst = cls()
    inst.object = obj
    inst.scene = scn
    inst.slot = slot
    for name, kind, default, caption, attributes in _param_schema(cls):
        if kind in ('sound', 'scene', 'script', 'asset'):
            setattr(inst, name, default)
    for name, value in params.items():
        setattr(inst, name, value)
    for name, default in _saved_schema(cls):
        setattr(inst, name, saved.get(name, default))
    return inst

def _saved_state(inst):
    """{name: value} of the instance's Saved variables."""
    out = {}
    for name, default in _saved_schema(type(inst)):
        out[name] = getattr(inst, name)
    return out

def _public_state(inst):
    out = {}
    for name, value in inst.__dict__.items():
        if name.startswith('_') or name in ('object', 'scene', 'slot'):
            continue
        if isinstance(value, (bool, int, float, str)):
            out[name] = value
    return out

def _carry_state(old, new):
    for name, value in old.__dict__.items():
        if name in ('object', 'scene', 'slot'):
            continue
        if name in new.__dict__ and type(new.__dict__[name]) is not type(value):
            continue
        setattr(new, name, value)
