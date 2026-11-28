"""Builds demo scenes over RMI and saves them into the demo project.

Bootstrap helper for spec/25_genie_app_and_demos/DESIGN.md section 6.3: each
``<scene>.py`` script next to this module builds one scene in a headless
genie ``Session`` (the Python binding, so the scene is built exactly the way
any genie client would build it) and calls :meth:`SceneBuilder.save`, which
writes ``projects/demo/assets/scenes/<name>.scene`` plus its ``"copy"`` meta.

The saved ``.scene`` files are the source of truth afterwards and are edited
in the editor. Re-running a bootstrap script OVERWRITES editor changes to
that scene.

Run from the repository root with the binding on the path, e.g.::

    GENIE_LIB=build/src/libgenie_client.so \\
    PYTHONPATH=bindings/python:extern/wish/extern/bison/bindings/python \\
    python3 tools/demo_content/scenes/hub.py
"""

import json
import os
import shutil
from typing import Any, Dict, Optional

from bison import Dynamic
from genie import Session, key

REPO = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
PROJECT = os.path.join(REPO, "projects", "demo")


class K:
    """A ``bison::key_t`` field value (enum-like fields such as
    ``light_type``), sent with ``Dynamic.set_key`` instead of as a string."""

    def __init__(self, name: str):
        self.name = name


def _dynamic(values: Dict[str, Any]) -> Dynamic:
    d = Dynamic()
    for k, v in values.items():
        if isinstance(v, K):
            d.set_key(k, key(v.name))
        elif hasattr(v, "id") and hasattr(v, "call"):  # a GenieObject
            d.set_key(k, v.id)
        elif isinstance(v, (list, tuple)):
            d[k] = [float(x) for x in v]
        else:
            d[k] = v
    return d


class SceneBuilder:
    """One scene under construction: layers, objects and components."""

    def __init__(self, session: Session, name: str):
        self.s = session
        self.name = name
        self.scene = session.instantiate("Scene")
        self.layers: Dict[str, Any] = {}
        self._order = 0

    # ── RMI helpers ──────────────────────────────────────────────────────
    def call(self, obj, method: str, **params):
        d = _dynamic(params)
        try:
            return obj.call(method, d)
        finally:
            d.release()

    def set(self, obj, **fields):
        d = _dynamic(fields)
        try:
            obj.set(d)
        finally:
            d.release()

    # ── Structure ────────────────────────────────────────────────────────
    def layer(self, name: str, order: Optional[int] = None):
        """The layer named ``name``, created (in call order) on first use."""
        if name not in self.layers:
            lyr = self.s.instantiate("Layer")
            self.set(lyr, order=self._order if order is None else order)
            self._order += 1
            # A string name (not K()) registers the readable key name,
            # which the layer then saves with the scene.
            self.call(self.scene, "add_layer", name=name, layer=lyr)
            self.layers[name] = lyr
        return self.layers[name]

    def obj(self, name: str, x: float = 0.0, y: float = 0.0, depth: float = 0.5,
            layer: str = "World", parent=None, rotation: float = 0.0, scale=None):
        """An Object with a PoseComponent, added to ``layer`` (or as a
        child of ``parent``)."""
        o = self.s.instantiate("Object", params={"name": name})
        pose = self.component(o, "PoseComponent")
        self.call(pose, "set_position", x=float(x), y=float(y))
        self.set(pose, depth=float(depth))
        if rotation:
            self.call(pose, "set_rotation", radians=float(rotation))
        if scale is not None:
            self.call(pose, "set_scale", x=float(scale[0]), y=float(scale[1]))
        if parent is not None:
            self.call(parent, "add_child", name=K(name), child=o)
        else:
            self.call(self.layer(layer), "add_object", name=K(name), object=o)
        return o

    def component(self, obj, klass: str, **fields):
        """Attach a new ``klass`` component with ``fields`` to ``obj``."""
        c = self.s.instantiate(klass)
        if fields:
            self.set(c, **fields)
        self.call(obj, "set_component", **{"class": K(klass), "component": c})
        return c

    # ── Common recipes ───────────────────────────────────────────────────
    def sprite(self, name, material, x, y, w, h, depth=0.5, layer="World", parent=None, **pose):
        o = self.obj(name, x, y, depth, layer=layer, parent=parent, **pose)
        self.component(o, "MeshComponent", width=float(w), height=float(h))
        m = self.component(o, "MaterialComponent")
        self.call(m, "set_material_name", name=material)
        return o

    def animated(self, name, image, animation, x, y, w, h, depth=0.5, frame_rate=8.0,
                 loop=True, emissive=0.0, layer="World", parent=None):
        o = self.obj(name, x, y, depth, layer=layer, parent=parent)
        self.component(o, "MeshComponent", width=float(w), height=float(h))
        self.component(o, "AnimatedMeshComponent", image=image, animation=animation,
                       frame_rate=float(frame_rate), loop=loop, emissive=float(emissive))
        return o

    def text(self, name, string, x, y, w=600.0, h=40.0, font="fonts/Karla.ttf", size=0.0,
             color=(1.0, 1.0, 1.0, 1.0), depth=0.01, layer="UI", parent=None):
        o = self.obj(name, x, y, depth, layer=layer, parent=parent)
        t = self.component(o, "TextComponent", text=string, width=float(w), height=float(h),
                           color=list(color), font_size=float(size))
        self.call(t, "set_font_name", name=font)
        return o

    def light(self, name, x, y, depth=60.0, kind="Point", color=(1, 1, 1), intensity=1.0,
              range=300.0, elevation=0.0, rotation=0.0, layer="World", parent=None):
        o = self.obj(name, x, y, depth, layer=layer, parent=parent, rotation=rotation)
        self.component(o, "LightComponent", light_type=K(kind), color=list(color),
                       intensity=float(intensity), range=float(range), elevation=float(elevation))
        return o

    def camera(self, name="Main Camera", x=0.0, y=0.0, size=180.0, pixel_snap=True,
               background=(0.05, 0.06, 0.08, 1.0), priority=0, parent=None, **post):
        o = self.obj(name, x, y, 0.0, parent=parent)
        self.component(o, "CameraComponent", orthographic_size=float(size), pixel_snap=pixel_snap,
                       background_color=list(background), priority=int(priority), **post)
        return o

    def script(self, obj, *scripts):
        """Attach a ScriptComponent running each script (sandbox path,
        optionally ``(path, {param: value})``) in its own slot."""
        sc = self.component(obj, "ScriptComponent")
        for entry in scripts:
            path, params = (entry, None) if isinstance(entry, str) else entry
            index = self.call(sc, "add_slot", script=path)["index"]
            for pname, value in (params or {}).items():
                self.call(sc, "set_param", index=int(index), name=pname, value=value)
        return sc

    # ── Output ───────────────────────────────────────────────────────────
    def save(self, rel_path: Optional[str] = None) -> str:
        """Register, save and copy the scene into the demo project's
        assets; returns the asset path written."""
        rel_path = rel_path or f"scenes/{self.name}.scene"
        scenes = self.s.find_manager("scene_manager")
        self.call(scenes, "add", name=K(self.name), scene=self.scene)
        src = os.path.join(self.s.resource_dir, rel_path)
        os.makedirs(os.path.dirname(src), exist_ok=True)
        self.s.save_scene(self.name, rel_path)
        dst = os.path.join(PROJECT, "assets", rel_path)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copyfile(src, dst)
        meta = os.path.splitext(dst)[0] + ".meta"
        with open(meta, "w") as f:
            json.dump({"toolchain": "copy", "sources": [{"role": "file", "path": os.path.basename(dst)}]}, f)
            f.write("\n")
        print(f"wrote {os.path.relpath(dst, REPO)}")
        return dst


def build(name: str, fn) -> str:
    """Run ``fn(SceneBuilder)`` in a fresh headless session and save."""
    with Session() as s:
        b = SceneBuilder(s, name)
        fn(b)
        return b.save()
