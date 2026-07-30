"""Pythonic ``ctypes`` bindings for the genie client C ABI (``genie_client_c.h``).

Layered on bison's own Python bindings (vendored at
``extern/wish/extern/bison/bindings/python``): scenes and everything inside
them are plain ``bison.Dynamic`` instances -- see :mod:`bison` for their API.

Quick start::

    from genie import Session

    with Session() as s:
        scene_mgr = s.find_manager("scene_manager")
        result = scene_mgr.call("create", {"name": "Fixture"})
        scene = result["scene"]
        print(scene.size())   # 0 -- an empty, freshly-created scene
"""

from .session import GenieError, GenieObject, Session, find_object, get_key_field, key, set_key_field

__all__ = [
    "Session",
    "GenieObject",
    "GenieError",
    "key",
    "set_key_field",
    "get_key_field",
    "find_object",
]
