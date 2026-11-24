"""Pythonic ``ctypes`` bindings for the genie client C ABI (``genie_client_c.h``).

A :class:`Session` runs a genie server in-process and drives it as an RMI
client. Engine objects are :class:`GenieObject` handles to the live server
objects; ``bison.Dynamic`` (see :mod:`bison`) only carries params, patches
and results.

Quick start::

    from genie import Session, key

    with Session() as s:
        scene_mgr = s.find_manager("scene_manager")
        scene = s.ref(scene_mgr.call("create", {"name": "Fixture"}), "scene")
        layer = s.instantiate("Layer")
        scene.call("add_layer", {"name": "L", "layer": layer})
"""

from .session import GenieError, GenieObject, Session, key

__all__ = [
    "Session",
    "GenieObject",
    "GenieError",
    "key",
]
