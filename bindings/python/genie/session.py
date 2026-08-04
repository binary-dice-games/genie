"""Pythonic ``ctypes`` wrapper around ``genie_client_c.h`` -- genie's C ABI.

Layered on bison's own Python bindings (vendored at
``extern/wish/extern/bison/bindings/python``): scenes and everything inside
them (layers, objects, components) are returned here as plain
``bison.Dynamic`` instances (``__getitem__``/``__setitem__``/``call()`` all
work unchanged, including ``bison::key_t``-typed fields such as every scene
object's ``"id"`` -- see :meth:`bison.Dynamic.set_key`), since genie's shared
library re-exports the bison C ABI alongside its own -- see
:mod:`genie._native`.

Quick start::

    from genie import Session

    with Session() as s:
        scene_mgr = s.find_manager("scene_manager")
        result = scene_mgr.call("create", {"name": "Fixture"})
        scene = result["scene"]
        ...
"""

import ctypes
import json
import time
from typing import Any, Callable, List, Optional, Tuple

from . import _native as _n
from bison import Dynamic
from bison.dynamic import key
from bison.rmi import _as_params

__all__ = ["GenieError", "Session", "GenieObject", "key", "find_object"]


class GenieError(RuntimeError):
    """Raised when a ``genie_*`` C API call returns a non-zero error code.

    *detail*, when non-empty, is the underlying ``genie_last_error()`` text
    (the ``std::exception::what()`` of whatever C++ exception was caught at
    the ABI boundary) appended to the generic per-code message.
    """

    def __init__(self, code: int, context: str = "", detail: str = ""):
        msg = _n.GENIE_ERROR_MESSAGES.get(code, f"Unknown error {code}")
        if detail:
            msg = f"{msg} ({detail})"
        super().__init__(f"{context}: {msg}" if context else msg)
        self.code = code


def _check(rc: int, context: str = "", last_error=None) -> None:
    if rc != _n.GENIE_OK:
        raise GenieError(rc, context, last_error() if last_error else "")


def find_object(scene: Dynamic, obj_id: Any) -> Optional[Dynamic]:
    """O(1) lookup of an object inside *scene* by its stable ``"id"`` field.

    Thin wrapper over ``genie_find_object()`` -- requires
    ``Scene::reindex_objects()`` to have been called since the last
    structural change to *scene*'s object tree (already true immediately
    after :meth:`Session.load_scene`/:meth:`Session.find_scene` -- loading
    reindexes automatically).

    *obj_id* is either an already-hashed int (e.g. from :func:`key`, or read
    back from an object's own ``"id"`` field via plain item access -- see
    :meth:`bison.Dynamic.set_key`) or a name string to hash.
    """
    lib = _n.get_lib()
    hashed = obj_id if isinstance(obj_id, int) else key(str(obj_id))
    out = _n.Handle(0)
    _check(lib.genie_find_object(scene._handle, hashed, ctypes.byref(out)), "find_object")
    return Dynamic(_handle=out.value) if out.value else None


class GenieObject:
    """A live handle to a session-tracked genie object (``genie_object_handle``).

    Returned by :meth:`Session.instantiate` / :meth:`Session.find_manager`.
    Built directly on ``genie_object_get()``/``_set()``/``_call()``/
    ``_release()``, never the lower-level ``rmi_proxy_*()`` functions
    ``genie_object_handle`` happens to reuse internally -- see
    ``genie_client_c.h``'s own top comment on why that distinction is kept
    even though the two are interchangeable today.

    ``obj["field"]`` / ``obj["field"] = value`` project/patch a single
    field; ``obj.call("method_name", {...})`` invokes a method by name.
    """

    __slots__ = ("_lib", "_handle")

    def __init__(self, handle: int):
        self._lib = _n.get_lib()
        self._handle = _n.ObjectHandle(handle)

    def __enter__(self) -> "GenieObject":
        return self

    def __exit__(self, *_exc) -> None:
        self.release()

    def release(self) -> None:
        if self._handle:
            self._lib.genie_object_release(self._handle)
            self._handle = _n.ObjectHandle(0)

    def __del__(self):
        try:
            self.release()
        except Exception:
            pass

    def get(self, projection: Optional[dict] = None, timeout_ms: int = -1) -> Dynamic:
        """Fetch a full snapshot, or a projected subset of fields."""
        out = _n.Handle(0)
        with _as_params(projection) as ph:
            _check(self._lib.genie_object_get(self._handle, ph, ctypes.byref(out), timeout_ms), "object.get")
        return Dynamic(_handle=out.value)

    def set(self, fields: dict, timeout_ms: int = -1) -> None:
        """Apply a partial field update without resetting unspecified fields."""
        with _as_params(fields) as ph:
            _check(self._lib.genie_object_set(self._handle, ph, timeout_ms), "object.set")

    def __getitem__(self, name: str) -> Any:
        return self.get({name: True})[name]

    def __setitem__(self, name: str, value: Any) -> None:
        self.set({name: value})

    def call(self, name: str, params: Any = None, timeout_ms: int = -1) -> Dynamic:
        """Invoke a named method with *params* (dict or ``bison.Dynamic``)."""
        out = _n.Handle(0)
        with _as_params(params) as ph:
            _check(
                self._lib.genie_object_call(self._handle, key(name), ph, ctypes.byref(out), timeout_ms),
                f"object.call({name!r})",
            )
        return Dynamic(_handle=out.value)

    def __getattr__(self, name: str):
        # Only reached when normal attribute lookup fails, so this never
        # shadows a real method/slot (get/set/call/release/...).
        if name.startswith("_"):
            raise AttributeError(name)

        def bound_method(**kwargs: Any) -> Dynamic:
            return self.call(name, kwargs)

        return bound_method


class Session:
    """RAII wrapper around a ``genie_handle`` -- an in-process genie session
    (scene graph, assets, physics, ...).

    By default (``renderer=None``) this is headless -- no window, no render
    backend, no ``--renderer`` choice; see ``genie_create()``'s own doc
    comment. Pass ``renderer="sdl3_gpu"`` or ``"sdl3_gl"`` to instead open a
    real, visible rendering window (``genie_create_windowed()``) -- the same
    process then owns both scene-building (the object-model methods below)
    and, via the automation methods further down, introspecting/driving
    whatever that window renders. No transport, no second client: unlike
    wish's own native SDL3 automation (which rides an existing RMI
    client<->server connection), genie has no such connection to ride --
    every automation call below reaches directly into the session's active
    renderer in this same process.

    Unlike ``wish.Client`` (which only connects to an already-running
    ``wish server``), constructing a :class:`Session` boots a full
    in-process ``genie::standalone`` synchronously -- every call below is
    immediately usable, with no ``run()``/session callback needed.
    """

    __slots__ = ("_lib", "_handle")

    def __init__(
        self,
        renderer: Optional[str] = None,
        title: str = "genie",
        width: int = 1280,
        height: int = 720,
        font_size: int = 16,
    ):
        self._lib = _n.get_lib()
        if renderer is None:
            h = self._lib.genie_create()
            if not h:
                raise MemoryError("genie_create failed")
        else:
            h = self._lib.genie_create_windowed(renderer.encode(), title.encode(), width, height, font_size)
            if not h:
                raise GenieError(
                    _n.GENIE_ERR_EXCEPTION, f"Session(renderer={renderer!r})", "genie_create_windowed failed"
                )
        self._handle = _n.SessionHandle(h)

    def __enter__(self) -> "Session":
        return self

    def __exit__(self, *_exc) -> None:
        self.destroy()

    def destroy(self) -> None:
        """Free the session. Any object/scene handle obtained from it must
        be released first."""
        if self._handle:
            self._lib.genie_destroy(self._handle)
            self._handle = _n.SessionHandle(0)

    def __del__(self):
        try:
            self.destroy()
        except Exception:
            pass

    def last_error(self) -> str:
        """Return the last error message recorded for this session."""
        msg = self._lib.genie_last_error(self._handle)
        return msg.decode() if msg else ""

    # ── Generic object model ────────────────────────────────────────────────

    def instantiate(self, klass_name: str, ns_name: str = "genie", params: Optional[dict] = None) -> GenieObject:
        """Instantiate a registered genie (or wish) class by name.

        *ns_name* is ``"genie"`` for genie's own classes, ``"wish"`` for
        ``Viewport`` (see src/server/DESIGN.md's "Class registration").
        """
        ns_key = key(ns_name) if ns_name else 0
        klass_key = key(klass_name)
        with _as_params(params) as ph:
            h = self._lib.genie_instantiate(self._handle, ns_key, klass_key, ph)
        if not h:
            raise GenieError(_n.GENIE_ERR_EXCEPTION, f"instantiate({klass_name!r}, {ns_name!r})", self.last_error())
        return GenieObject(h)

    def find_manager(self, name: str) -> GenieObject:
        """Reach one of genie's per-session singleton managers by its plain,
        friendly name (e.g. ``"scene_manager"``) -- see ``genie_client_c.h``'s
        ``genie_find_manager()`` for the full list."""
        h = self._lib.genie_find_manager(self._handle, name.encode())
        if not h:
            raise GenieError(_n.GENIE_ERR_NOT_FOUND, f"find_manager({name!r})", self.last_error())
        return GenieObject(h)

    # ── Scene lifecycle ─────────────────────────────────────────────────────
    #
    # Once you have a scene, everything reachable inside it (layers, objects,
    # components) is an ordinary bison.Dynamic tree, walked with
    # __getitem__/__setitem__/call() like any other object -- see
    # find_object() above for the one further convenience this binding adds
    # on top of that.

    def load_scene(self, path: str, name: str) -> Dynamic:
        """Load a scene from a sandboxed path and register it under *name*,
        replacing any scene already registered under that name."""
        out = _n.Handle(0)
        _check(
            self._lib.genie_load_scene(self._handle, path.encode(), name.encode(), ctypes.byref(out)),
            f"load_scene({path!r})",
            self.last_error,
        )
        return Dynamic(_handle=out.value)

    def unload_scene(self, name: str) -> None:
        """Remove a previously loaded scene; a no-op if *name* was never loaded."""
        _check(self._lib.genie_unload_scene(self._handle, name.encode()), f"unload_scene({name!r})", self.last_error)

    def save_scene(self, name: str, path: str) -> None:
        """Save a previously loaded scene to a sandboxed path."""
        _check(
            self._lib.genie_save_scene(self._handle, name.encode(), path.encode()),
            f"save_scene({name!r})",
            self.last_error,
        )

    def find_scene(self, name: str) -> Optional[Dynamic]:
        """Look up a previously loaded scene by its ``load_scene()`` name;
        ``None`` if not currently loaded."""
        out = _n.Handle(0)
        _check(
            self._lib.genie_find_scene(self._handle, name.encode(), ctypes.byref(out)),
            f"find_scene({name!r})",
            self.last_error,
        )
        return Dynamic(_handle=out.value) if out.value else None

    # ── Automation ───────────────────────────────────────────────────────────
    #
    # Only meaningful for a windowed Session (``renderer="sdl3_gpu"``/
    # ``"sdl3_gl"``, see __init__) whose renderer implements native
    # automation -- every method below raises GenieError(code=GENIE_ERR_NOT_FOUND)
    # against a headless Session or a build without WISH_ENABLE_AUTOMATION.
    # Mirrors wish.Client's own native-automation API shape (get_tree,
    # get_widget, click, type_text, drag, screenshot, wait_for, get_logs), and
    # wish.automation.AutomationClient's browser-based API before that, so a
    # script can move between them with minimal changes.

    def get_tree(self, root: str = "") -> dict:
        """Return a tree/hit-test snapshot: ``{"request_id", "widgets": [...]}``.

        Each widget dict has ``path``, ``class``, ``rect``
        (``{"x0","y0","x1","y1"}`` or ``None`` if never rendered this frame),
        ``hovered``, ``active``, ``visible``, plus whichever of
        ``label``/``text``/``value``/``title``/``checked``/``selected``/``hint``
        the widget has. *root* restricts the snapshot to that dot-path and its
        descendants; empty (the default) returns the whole tree.
        """
        out = ctypes.c_char_p()
        _check(
            self._lib.genie_automation_get_tree(self._handle, root.encode(), ctypes.byref(out)),
            f"get_tree({root!r})",
            self.last_error,
        )
        try:
            return json.loads(out.value.decode("utf-8"))
        finally:
            self._lib.bison_free_string(out)

    def get_widgets(self, root: str = "") -> List[dict]:
        """Convenience: ``get_tree(root)["widgets"]``."""
        return self.get_tree(root)["widgets"]

    def get_widget(self, path: str) -> Optional[dict]:
        """Return one widget's current state by its exact dot-path, or
        ``None`` if no widget in the tree has that path."""
        for w in self.get_widgets(path):
            if w["path"] == path:
                return w
        return None

    def get_logs(self) -> List[dict]:
        """Return the session's buffered automation log entries, oldest
        first: ``[{"seq", "timestamp", "level", "message"}, ...]``."""
        out = ctypes.c_char_p()
        _check(self._lib.genie_automation_get_logs(self._handle, ctypes.byref(out)), "get_logs", self.last_error)
        try:
            return json.loads(out.value.decode("utf-8"))["logs"]
        finally:
            self._lib.bison_free_string(out)

    def screenshot(self) -> bytes:
        """Capture the next rendered frame and return it as PNG bytes."""
        out_data = ctypes.c_char_p()
        out_len = ctypes.c_size_t(0)
        _check(
            self._lib.genie_automation_screenshot(self._handle, ctypes.byref(out_data), ctypes.byref(out_len)),
            "screenshot",
            self.last_error,
        )
        try:
            return ctypes.string_at(out_data, out_len.value)
        finally:
            self._lib.bison_free_string(out_data)

    def _widget_center(self, path: str) -> Tuple[float, float]:
        w = self.get_widget(path)
        if w is None:
            raise GenieError(_n.GENIE_ERR_NOT_FOUND, f"_widget_center({path!r})", f"no widget at path {path!r}")
        rect = w.get("rect")
        if rect is None:
            raise GenieError(
                _n.GENIE_ERR_NOT_FOUND,
                f"_widget_center({path!r})",
                f"widget {path!r} was never rendered (rect is null)",
            )
        return ((rect["x0"] + rect["x1"]) / 2.0, (rect["y0"] + rect["y1"]) / 2.0)

    def mouse_move(self, x: float, y: float) -> None:
        """Inject a synthetic mouse-move event at window-relative (x, y)."""
        _check(self._lib.genie_automation_mouse_move(self._handle, x, y), "mouse_move", self.last_error)

    def mouse_button(self, button: int, down: bool) -> None:
        """Inject a synthetic mouse-button press/release. *button*: 0 = left,
        1 = right, 2 = middle."""
        _check(
            self._lib.genie_automation_mouse_button(self._handle, button, 1 if down else 0),
            "mouse_button",
            self.last_error,
        )

    def key_event(self, keycode: int, down: bool) -> None:
        """Inject a synthetic key press/release. *keycode* is a platform
        keycode (``SDL_Keycode``)."""
        _check(
            self._lib.genie_automation_key_event(self._handle, keycode, 1 if down else 0),
            "key_event",
            self.last_error,
        )

    def text_input(self, text: str) -> None:
        """Inject synthetic text input (e.g. for typing into an InputText)."""
        _check(self._lib.genie_automation_text_input(self._handle, text.encode()), "text_input", self.last_error)

    def click(self, path: str, button: int = 0) -> None:
        """Click a widget's center: a real synthetic mouse move+down+up,
        indistinguishable from user input. Raises if *path* doesn't exist or
        was never rendered (``rect`` is ``None``)."""
        x, y = self._widget_center(path)
        self.mouse_move(x, y)
        self.mouse_button(button, True)
        self.mouse_button(button, False)

    def type_text(self, path: str, text: str) -> None:
        """Focus-click *path*, then type *text* as synthetic input."""
        self.click(path)
        self.text_input(text)

    def drag(self, from_path: str, to_path: str, steps: int = 10) -> None:
        """Real press/move/release drag between two widgets' centers -- for
        an element with a ``drag_type`` field dropped onto one with a
        matching ``drop_type`` (see ``docs/ui-elements.md``'s "Drag and
        drop" section)."""
        fx, fy = self._widget_center(from_path)
        tx, ty = self._widget_center(to_path)
        self.mouse_move(fx, fy)
        self.mouse_button(0, True)
        for i in range(1, steps + 1):
            t = i / steps
            self.mouse_move(fx + (tx - fx) * t, fy + (ty - fy) * t)
        self.mouse_button(0, False)

    def wait_for(
        self, predicate: Callable[["Session"], bool], timeout: float = 5.0, interval: float = 0.05
    ) -> None:
        """Poll ``predicate(self)`` until it returns truthy, or raise
        :class:`TimeoutError` after *timeout* seconds.

        *predicate* is a plain Python callable -- typically calling
        :meth:`get_tree`/:meth:`get_widget` and checking a field -- since
        there is no JS engine to delegate a string predicate to (mirrors
        wish.Client's own native-automation ``wait_for()``).
        """
        deadline = time.monotonic() + timeout
        while True:
            if predicate(self):
                return
            if time.monotonic() >= deadline:
                raise TimeoutError(f"wait_for() timed out after {timeout}s")
            time.sleep(interval)
