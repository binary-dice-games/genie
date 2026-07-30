"""Pythonic ``ctypes`` bindings for the genie client C ABI (``genie_client_c.h``).

Layered on bison's own Python bindings (vendored at
``extern/wish/extern/bison/bindings/python``): scenes and everything inside
them are plain ``bison.Dynamic`` instances -- see :mod:`bison` for their API,
including ``bison::key_t``-typed fields (e.g. every scene object's ``"id"``)
via ``Dynamic.set_key()``/plain item access.

Quick start::

    from genie import Session

    with Session() as s:
        scene_mgr = s.find_manager("scene_manager")
        result = scene_mgr.call("create", {"name": "Fixture"})
        scene = result["scene"]
        print(scene.size())   # 0 -- an empty, freshly-created scene
"""

from .session import GenieError, GenieObject, Session, find_object, key

__all__ = [
    "Session",
    "GenieObject",
    "GenieError",
    "key",
    "find_object",
]
