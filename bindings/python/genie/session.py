"""Pythonic ``ctypes`` wrapper around ``genie_client_c.h`` -- genie's C ABI.

Layered on bison's own Python bindings (vendored at
``extern/wish/extern/bison/bindings/python``): scenes and everything inside
them (layers, objects, components) are returned here as plain
``bison.Dynamic`` instances (``__getitem__``/``__setitem__``/``call()`` all
work unchanged), since genie's shared library re-exports the bison C ABI
alongside its own -- see :mod:`genie._native`.

Quick start::

    from genie import Session

    with Session() as s:
        scene_mgr = s.find_manager("scene_manager")
        result = scene_mgr.call("create", {"name": "Fixture"})
        scene = result["scene"]
        ...
"""

import ctypes
from typing import Any, Optional

from . import _native as _n
from bison import Dynamic
from bison.dynamic import BisonError, key
from bison.rmi import _as_params

__all__ = ["GenieError", "Session", "GenieObject", "key", "set_key_field", "get_key_field", "find_object"]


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


# ─── bison::key_t-typed field access ─────────────────────────────────────────
#
# bison.Dynamic's __setitem__/__getitem__ (bindings/python/bison/dynamic.py in
# the bison repo) has no case for a field the C++ side declares as
# `bison::key_t` (e.g. every scene object's "id") -- a plain Python `int`
# there is always written/read as an int32 field (bison_set_int/get_int), a
# different bison field-variant type than key_t. Use these two module-level
# helpers instead wherever a key_t-typed field is involved, built on the
# bison_set_key/bison_get_key signatures genie._native supplements bison's
# own binding with (see that module's docstring).


def set_key_field(obj: Dynamic, name: str, value: Any) -> None:
    """Set a ``bison::key_t``-valued field on *obj* (e.g. an object's ``"id"``).

    *value* is either an already-hashed int (e.g. from :func:`key` or a
    previous :func:`get_key_field`) or a name string to hash.
    """
    lib = _n.get_lib()
    v = value if isinstance(value, int) else key(str(value))
    rc = lib.bison_set_key(obj._handle, key(name), v)
    if rc != 0:  # bison_error's BISON_OK
        raise BisonError(rc, f"set_key_field[{name}]")


def get_key_field(obj: Dynamic, name: str) -> Optional[int]:
    """Read a ``bison::key_t``-valued field on *obj*, as its raw hash, or
    ``None`` if the field isn't key_t-typed (or isn't set)."""
    lib = _n.get_lib()
    out = _n.Hash(0)
    if lib.bison_get_key(obj._handle, key(name), ctypes.byref(out)) != 0:  # bison_error's BISON_OK
        return None
    return out.value


def find_object(scene: Dynamic, obj_id: Any) -> Optional[Dynamic]:
    """O(1) lookup of an object inside *scene* by its stable ``"id"`` field.

    Thin wrapper over ``genie_find_object()`` -- requires
    ``Scene::reindex_objects()`` to have been called since the last
    structural change to *scene*'s object tree (already true immediately
    after :meth:`Session.load_scene`/:meth:`Session.find_scene` -- loading
    reindexes automatically).

    *obj_id* is either an already-hashed int (e.g. from :func:`key` or
    :func:`get_key_field`) or a name string to hash.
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
    """RAII wrapper around a ``genie_handle`` -- a headless, in-process genie
    session (scene graph, assets, physics, ... -- no window, no render
    backend, no ``--renderer`` choice; see ``genie_create()``'s own doc
    comment).

    Unlike ``wish.Client`` (which only connects to an already-running
    ``wish server``), constructing a :class:`Session` boots a full
    in-process ``genie::standalone`` synchronously -- every call below is
    immediately usable, with no ``run()``/session callback needed.
    """

    __slots__ = ("_lib", "_handle")

    def __init__(self):
        self._lib = _n.get_lib()
        h = self._lib.genie_create()
        if not h:
            raise MemoryError("genie_create failed")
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
