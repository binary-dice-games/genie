"""Builds demo scenes over RMI and saves them into the demo project.

Bootstrap helper for spec/26_genie_app_and_demos/DESIGN.md section 6.3: each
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
from typing import Any, Dict, List, Optional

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


# Packages linked to each demo scene (spec/36_asset_packages section 3.4),
# besides the startup package "core" every scene can use. save() and
# link_packages.py apply it.
PACKAGES: Dict[str, List[str]] = {
    "audio": ["ambience"],
    "physics": ["sfx"],
    "triggers": ["sfx"],
    "video": ["video"],
    "tilemap": ["tilesets"],
    "tilemap_hex": ["tilesets"],
    "tilemap_iso": ["tilesets"],
    "tilemap_platformer": ["tilesets"],
}


def set_scene_packages(scene, names: List[str]) -> None:
    """Set a Scene object's ``"packages"`` list (an index-keyed array of
    package names)."""
    lst = Dynamic()
    for i, n in enumerate(names):
        lst[i] = n
    d = Dynamic()
    d["packages"] = lst
    try:
        scene.set(d)
    finally:
        d.release()
        lst.release()


class SceneBuilder:
    """One scene under construction: layers, objects and components."""

    def __init__(self, session: Session, name: str):
        self.s = session
        self._stamps = {}  # id(tilemap) -> (tilemap, [(group, x, y)]) for check_stamps()
        self.name = name
        self.scene = session.instantiate("Scene")
        self.layers: Dict[str, Any] = {}
        self._order = 0
        self._siblings = 0  # creation order, the objects' "sibling_order"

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
    def layer(self, name: str, order: Optional[int] = None, camera_distance: float = 1.0,
              sort_mode: Optional[str] = None):
        """The layer named ``name``, created (in call order) on first use.
        ``camera_distance`` != 1 makes it a parallax layer
        (spec/25_camera_parallax/DESIGN.md); ``sort_mode`` ("YSort", ...)
        orders its objects (spec/27_sprite_sorting/DESIGN.md)."""
        if name not in self.layers:
            lyr = self.s.instantiate("Layer")
            self.set(lyr, order=self._order if order is None else order)
            if camera_distance != 1.0:
                self.set(lyr, camera_distance=camera_distance)
            if sort_mode:
                self.set(lyr, sort_mode=K(sort_mode))
            self._order += 1
            # A string name (not K()) registers the readable key name,
            # which the layer then saves with the scene.
            self.call(self.scene, "add_layer", name=name, layer=lyr)
            self.layers[name] = lyr
        return self.layers[name]

    def obj(self, name: str, x: float = 0.0, y: float = 0.0, depth: float = 0.5,
            layer: str = "World", parent=None, rotation: float = 0.0, scale=None, sort_order: int = 0,
            sort_y: Optional[float] = None):
        """An Object with a PoseComponent, added to ``layer`` (or as a
        child of ``parent``). ``sort_y``: the y it is sorted by on a YSort
        layer instead of its own (an overlay such as a torch flame passes
        its prop's feet; sets the pose's "sort_offset")."""
        o = self.s.instantiate("Object", params={"name": name})
        # Siblings draw and list in creation order (a label made after its
        # button is drawn over it).
        self._siblings += 1
        self.set(o, sibling_order=self._siblings)
        pose = self.component(o, "PoseComponent")
        self.call(pose, "set_position", x=float(x), y=float(y))
        self.set(pose, depth=float(depth))
        if sort_order:
            self.set(pose, sort_order=int(sort_order))
        if sort_y is not None:
            self.set(pose, sort_offset=[0.0, float(sort_y) - float(y)])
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

    def tilemap(self, name: str, tileset: str, x: float = 0.0, y: float = 0.0, layer: str = "Ground",
                depth: float = 0.9, cell_size=None, collision: bool = True):
        """An object with a TilemapComponent drawing ``tileset``
        (spec/30_tilemaps). The baked tileset (build the demo assets
        first) is copied into this session and
        loaded so the map can be painted here with paint_group/place_stamp/
        set_tiles (the real auto-tiling); returns the component."""
        src = os.path.join(PROJECT, "resources", tileset)
        dst = os.path.join(self.s.resource_dir, tileset)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        shutil.copyfile(src, dst)
        self.call(self.s.find_manager("asset_manager"), "load_sync", path=tileset, **{"class": K("TilesetAsset")})
        o = self.obj(name, x, y, depth, layer=layer)
        fields = {"collision": collision}
        if cell_size is not None:
            fields["cell_size"] = [float(cell_size[0]), float(cell_size[1])]
        tm = self.component(o, "TilemapComponent", **fields)
        self.call(tm, "set_tileset", name=tileset)
        return tm

    def paint(self, tm, group: int, cells):
        """Paint terrain ``group`` over ``cells`` ([(x, y), ...]). Raises
        when a cell is left unresolved (no transition tile for its
        corners): demo maps must have continuous borders."""
        flat = [v for c in cells for v in c]
        for i in range(0, len(flat), 2048):  # keep RMI messages small
            r = self.call(tm, "paint_group", cells=flat[i:i + 2048], group=int(group))
            unresolved = list(r["unresolved"] or [])
            if unresolved:
                raise RuntimeError(f"paint_group {group}: unresolved cells {unresolved[:16]}")

    def stamp(self, tm, group: int, x: int, y: int, variant: int = 0):
        """Place stamp ``group`` anchored at cell (x, y); check_stamps()
        later verifies it is still whole."""
        self.call(tm, "place_stamp", x=int(x), y=int(y), group=int(group), variant=int(variant))
        self._stamps.setdefault(id(tm), (tm, []))[1].append((group, x, y))

    def check_stamps(self):
        """Raises unless every stamp() placed is still intact (no later
        stamp or paint broke it)."""
        for tm, placed in self._stamps.values():
            for group, x, y in placed:
                found = self.call(tm, "stamp_at", x=int(x), y=int(y))["stamp"]
                if not found or int(found[0]) != int(group):
                    raise RuntimeError(f"stamp {group} at ({x}, {y}) is broken")

    def tile_id(self, tileset: str, image: str) -> int:
        """Id of the tile showing atlas ``image`` in the baked ``tileset``
        (generated ids are hashes of the image names)."""
        from bison.dynamic import deserialize, key as bkey
        with open(os.path.join(PROJECT, "resources", tileset), "rb") as f:
            baked = f.read()
        # A baked file (spec/40_binary_baked_assets): a 12-byte header, then
        # a serialized dynamic whose keys are hashes in its JSON form.
        payload = deserialize(baked[12:])
        try:
            data = json.loads(payload.to_json())
        finally:
            payload.release()
        h = lambda name: f"#{bkey(name)}"  # noqa: E731
        return next(int(t[h("id")]) for t in data[h("tiles")].values() if t[h("image")] == image)

    def tiles(self, tm, cells, ids):
        """Exact tile ids at ``cells``."""
        self.call(tm, "set_tiles", cells=[v for c in cells for v in c], ids=[float(i) for i in ids])

    def set_tags(self, obj, tags: str):
        self.set(obj, tags=tags)

    # ── Common recipes ───────────────────────────────────────────────────
    def sprite(self, name, material, x, y, w, h, depth=0.5, layer="World", parent=None, image_pivot=False, **pose):
        """A textured quad; ``image_pivot``: placed around its atlas image's
        pivot (MeshComponent "pivot_source" Image) instead of its centre."""
        o = self.obj(name, x, y, depth, layer=layer, parent=parent, **pose)
        mesh = {"pivot_source": K("Image")} if image_pivot else {}
        self.component(o, "MeshComponent", width=float(w), height=float(h), **mesh)
        m = self.component(o, "MaterialComponent")
        self.call(m, "set_material_name", name=material)
        return o

    def animated(self, name, image, animation, x, y, w, h, depth=0.5, frame_rate=8.0,
                 loop=True, emissive=0.0, layer="World", parent=None, playing=True, image_pivot=False,
                 **pose):
        o = self.obj(name, x, y, depth, layer=layer, parent=parent, **pose)
        mesh = {"pivot_source": K("Image")} if image_pivot else {}
        if emissive:
            mesh["emissive"] = float(emissive)
        self.component(o, "MeshComponent", width=float(w), height=float(h), **mesh)
        self.component(o, "AnimatedMeshComponent", image=image, animation=animation,
                       frame_rate=float(frame_rate), loop=loop, playing=playing)
        return o

    def text(self, name, string, x, y, w=600.0, h=40.0, font="fonts/Karla.ttf", size=0.0,
             color=(1.0, 1.0, 1.0, 1.0), depth=0.01, layer="UI", parent=None):
        """A text box whose TOP-LEFT corner is (x, y) (a TextComponent's box
        is centred on its object, so the object goes to the box centre)."""
        o = self.obj(name, x + w / 2, y + h / 2, depth, layer=layer, parent=parent)
        t = self.component(o, "TextComponent", text=string, width=float(w), height=float(h),
                           color=list(color), font_size=float(size))
        self.call(t, "set_font_name", name=font)
        return o

    def light(self, name, x, y, height=40.0, kind="Point", color=(1, 1, 1), intensity=1.0,
              range=300.0, elevation=0.0, rotation=0.0, layer="World", parent=None):
        """A light glowing at (x, y); a Point light stands on the floor
        ``height`` units below that."""
        o = self.obj(name, x, y, 0.5, layer=layer, parent=parent, rotation=rotation)
        self.component(o, "LightComponent", light_type=K(kind), color=list(color), floor_pivot=[0.0, float(height)],
                       intensity=float(intensity), range=float(range), elevation=float(elevation))
        return o

    def camera(self, name="Main Camera", x=0.0, y=0.0, size=180.0, pixel_snap=True,
               background=(0.05, 0.06, 0.08, 1.0), priority=0, parent=None, **post):
        # A high sort order keeps the camera's subtree (HUD images parented
        # to it) in front of everything on a YSort layer.
        o = self.obj(name, x, y, 0.0, parent=parent, sort_order=CAMERA_SORT_ORDER)
        self.component(o, "CameraComponent", orthographic_size=float(size), pixel_snap=pixel_snap,
                       background_color=list(background), priority=int(priority), **post)
        return o

    def script(self, obj, *scripts):
        """Attach a ScriptComponent running each script in its own slot: a
        sandbox path, or ``(path, {param: value}[, class_name])`` (the class
        name picks one Behaviour of a file that defines several)."""
        sc = self.component(obj, "ScriptComponent")
        for entry in scripts:
            if isinstance(entry, str):
                path, params, klass = entry, None, ""
            else:
                path, params, klass = (tuple(entry) + ("",))[:3]
            index = self.call(sc, "add_slot", script=path, class_name=klass)["index"]
            for pname, value in (params or {}).items():
                self.call(sc, "set_param", index=int(index), name=pname, value=value)
        return sc

    # ── Materials ────────────────────────────────────────────────────────
    def mat(self, atlas: str, image: str, emissive: float = 0.0, color=(1.0, 1.0, 1.0, 1.0), shader: str = "") -> str:
        """The material for ``textures/<atlas>.atlas#<image>``, written as a
        source asset (``materials/<atlas>-<image>[-glow].material`` + meta)
        on first use; returns its baked path for MaterialComponent."""
        name = f"{atlas}-{image}" + ("-glow" if emissive else "") + ("" if tuple(color) == (1.0, 1.0, 1.0, 1.0)
                                                                     else "-" + "".join(f"{int(c * 255):02x}" for c in color)) \
            + ("-" + os.path.basename(shader).split(".")[0] if shader else "")
        path = os.path.join(PROJECT, "assets", "materials", name + ".material")
        if not os.path.exists(path):
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "w") as f:
                json.dump({"image": f"textures/{atlas}.atlas#{image}", "color": list(color), "shader_name": shader,
                           "emissive": emissive}, f, indent=2)
                f.write("\n")
            with open(os.path.splitext(path)[0] + ".meta", "w") as f:
                json.dump({"toolchain": "material", "sources": [{"role": "material", "path": name + ".material"}]}, f)
                f.write("\n")
        return f"materials/{name}.mat"

    def image(self, name, atlas, image, x, y, w=None, h=None, depth=0.5, emissive=0.0, layer="World",
              parent=None, size=None, sort_y=None, **pose):
        """A static sprite of atlas image ``image`` at its native size (from
        SIZES, or explicit w/h), CENTRED at (x, y). An image with an atlas
        pivot (a standing prop, see image_pivot()) gets its object origin
        at that pivot -- its feet -- and keeps the same on-screen position;
        a flat image (FLAT) sorts behind standing ones."""
        if w is None:
            w, h = SIZES.get((atlas, image), SIZES.get((atlas, image.split("_")[0]), (32, 32)))
        x, y, pivot = place(atlas, image, x, y, w, h)
        if (atlas, image) in FLAT:
            pose.setdefault("sort_order", -1)
        return self.sprite(name, self.mat(atlas, image, emissive), x, y, w, h, depth=depth, layer=layer,
                           parent=parent, image_pivot=pivot, sort_y=sort_y, **pose)

    def anim(self, name, atlas, base, animation, x, y, depth=0.5, frame_rate=8.0, loop=True, emissive=0.0,
             layer="World", parent=None, w=None, h=None, playing=True, sort_y=None, **pose):
        """An animated sprite, CENTRED at (x, y) -- placed like image()."""
        if w is None:
            w, h = SIZES.get((atlas, base), (64, 64))
        x, y, pivot = place(atlas, base, x, y, w, h)
        if (atlas, base) in FLAT:
            pose.setdefault("sort_order", -1)
        return self.animated(name, f"textures/{atlas}.atlas#{base}", animation, x, y, w, h, depth=depth,
                             frame_rate=frame_rate, loop=loop, emissive=emissive, layer=layer, parent=parent,
                             playing=playing, image_pivot=pivot, sort_y=sort_y, **pose)

    # ── Output ───────────────────────────────────────────────────────────
    def register(self):
        """Register the scene with scene_manager now (prefab_manager's
        instantiate addresses scenes by name). save() does it otherwise."""
        if not getattr(self, "_registered", False):
            scenes = self.s.find_manager("scene_manager")
            self.call(scenes, "add", name=K(self.name), scene=self.scene)
            self._registered = True

    def save_prefab(self, rel_path: str) -> str:
        """Write the prefab the session holds at rel_path (resource-relative)
        into the demo project's assets as its JSON source, with a "prefab"
        meta; the session's own file is the baked binary."""
        prefabs = self.s.find_manager("asset_manager")
        r = self.call(prefabs, "load_sync", path=rel_path, **{"class": K("PrefabAsset")})
        asset = self.s.ref(r, "asset")
        text = self.call(asset, "get_text")["text"]
        dst = os.path.join(PROJECT, "assets", rel_path)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        with open(dst, "w") as f:
            f.write(text)
        with open(os.path.splitext(dst)[0] + ".meta", "w") as f:
            json.dump({"toolchain": "prefab", "sources": [{"role": "prefab", "path": os.path.basename(dst)}]}, f)
            f.write("\n")
        print(f"wrote {os.path.relpath(dst, REPO)}")
        return dst

    def save(self, rel_path: Optional[str] = None) -> str:
        """Register, save and copy the scene into the demo project's
        assets; returns the asset path written."""
        rel_path = rel_path or f"scenes/{self.name}.scene"
        if self.name in PACKAGES:
            set_scene_packages(self.scene, PACKAGES[self.name])
        self.register()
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


# Native pixel sizes of the atlas images the scenes place (tools/demo_content/sprites).
SIZES = {
    ("terrain", "chunk-meadow"): (512, 512), ("terrain", "chunk-village"): (512, 512),
    ("terrain", "chunk-forest"): (512, 512), ("terrain", "chunk-shore"): (512, 512),
    ("terrain", "chunk-dungeon"): (512, 512), ("terrain", "pool-water"): (128, 128),
    ("terrain", "pool-lava"): (128, 128),
    ("environment", "oak"): (96, 128), ("environment", "oak-b"): (96, 128), ("environment", "pine"): (64, 128),
    ("environment", "bush"): (48, 40), ("environment", "bush-berries"): (48, 40),
    ("environment", "rock-small"): (32, 24), ("environment", "rock-large"): (64, 48),
    ("environment", "flowers"): (32, 32), ("environment", "fence"): (64, 40), ("environment", "sign"): (40, 48),
    ("environment", "house"): (192, 192), ("environment", "well"): (64, 72), ("environment", "statue"): (48, 96),
    ("environment", "pillar"): (32, 96), ("environment", "chest"): (40, 40), ("environment", "door"): (64, 64),
    ("environment", "pot"): (32, 32), ("environment", "barrel"): (32, 40), ("environment", "crate"): (32, 32),
    ("environment", "plate"): (32, 32), ("environment", "lever"): (32, 32), ("environment", "crystal"): (32, 48),
    ("environment", "brazier"): (32, 40), ("environment", "torch"): (16, 48), ("environment", "campfire"): (48, 32),
    ("environment", "flame"): (16, 32), ("environment", "bonfire"): (24, 48),
    ("characters", "hero"): (64, 64), ("characters", "villager"): (64, 64), ("characters", "merchant"): (64, 64),
    ("characters", "sage"): (64, 64),
    ("enemies", "slime"): (48, 48), ("enemies", "bat"): (48, 48), ("enemies", "plant"): (48, 64),
    ("enemies", "wisp"): (32, 48), ("enemies", "knight"): (64, 64), ("enemies", "golem"): (128, 128),
    ("ui", "panel"): (48, 48), ("ui", "dialog"): (96, 48), ("ui", "logo"): (196, 54),
    ("ui", "button-normal"): (48, 16), ("ui", "button-hover"): (48, 16),
}

# Depth bands (spec/26 DESIGN 5.3). Layers are kept apart by per-layer depth
# slices (spec/27_sprite_sorting); within the World layer, YSort orders
# standing sprites, so their depth only feeds lighting.
DEPTH_HUD, DEPTH_OVERHEAD, DEPTH_GROUND = 0.02, 0.06, 0.93

# The camera's sort order (camera()).
CAMERA_SORT_ORDER = 1000

# Flat images lying on the ground: drawn behind standing sprites on a YSort
# layer (pose "sort_order" -1).
FLAT = {("environment", "flowers"), ("environment", "plate")}

_PIVOTS: Dict[str, Dict[str, Any]] = {}


def image_pivot(atlas: str, image: str):
    """The normalized atlas pivot of base image ``image`` from the atlas
    .meta's "pivots" (written by tools/demo_content/pixelkit.py's
    feet_pivots()), or None for a centred image."""
    if atlas not in _PIVOTS:
        meta_path = os.path.join(PROJECT, "assets", "textures", atlas + ".meta")
        entries = {}
        if os.path.exists(meta_path):
            with open(meta_path) as f:
                for e in json.load(f).get("pivots", []):
                    entries[e["image"]] = e
        _PIVOTS[atlas] = entries
    e = _PIVOTS[atlas].get(image) or _PIVOTS[atlas].get(image.split("_")[0])
    if not e:
        return None
    if "pivot" in e:
        return tuple(e["pivot"])
    w, h = SIZES[(atlas, e["image"])]
    return e["pivot_px"][0] / w, e["pivot_px"][1] / h


def place(atlas: str, image: str, x: float, y: float, w: float, h: float):
    """(origin x, origin y, uses image pivot) for a sprite centred at
    (x, y): the origin moves to the image's pivot, so the sprite stays put."""
    p = image_pivot(atlas, image)
    if p is None:
        return x, y, False
    return x - w / 2 + p[0] * w, y - h / 2 + p[1] * h, True


def feet_y(atlas: str, image: str, y: float, h: Optional[float] = None) -> float:
    """The feet y of image ``image`` centred at y (where a flame or fire
    drawn over it should sort, via ``sort_y``)."""
    if h is None:
        h = SIZES[(atlas, image)][1]
    p = image_pivot(atlas, image)
    return y - h / 2 + (p[1] if p else 0.5) * h


def demo_frame(b: "SceneBuilder", title: str, help_text: str, size: float = 180.0, music: str = "",
               daylight: bool = True, follow: str = "", bounds=None):
    """Layers, camera (with the Demo script and an optional Follow), HUD
    title/help text parented to the camera, and default lighting."""
    b.layer("Ground")
    b.layer("World", sort_mode="YSort")
    cam = b.camera(size=size)
    scripts = ["scripts/common/demo.py"]
    if follow:
        params = {"target": follow}
        if bounds:
            params.update({"min_x": float(bounds[0]), "min_y": float(bounds[1]), "max_x": float(bounds[2]),
                           "max_y": float(bounds[3])})
        scripts.append(("scripts/common/follow.py", params))
    if music:
        scripts.append(("scripts/common/music.py", {"track": music}))
    b.script(cam, *scripts)
    half_w, half_h = size * 16 / 9, size
    k = size / 180.0  # HUD text keeps its on-screen size at any camera size
    b.text("Title", title, -half_w + 10 * k, -half_h + 8 * k, w=half_w * 2 - 20 * k, h=20 * k,
           font="fonts/GenieSpritePx.ttf", size=20 * k, color=(1.0, 0.9, 0.55, 1.0), parent=cam)
    b.text("Help", help_text, -half_w + 10 * k, half_h - 34 * k, w=half_w * 2 - 20 * k, h=30 * k,
           font="fonts/GenieSpritePx.ttf", size=10 * k, color=(0.85, 0.9, 1.0, 1.0), parent=cam)
    if daylight:
        b.light("Ambient", 0, 0, kind="Ambient", color=(0.75, 0.78, 0.85), intensity=0.75)
        b.light("Sun", 0, 0, kind="Directional", color=(1.0, 0.95, 0.85), intensity=0.6, elevation=55,
                rotation=-0.6)
    return cam


def hero(b: "SceneBuilder", x: float, y: float, name: str = "Hero", physics: bool = True, listener: bool = False):
    """The controllable hero: animation + Mover script (+ a zero-gravity
    dynamic body so walls and crates block/push it)."""
    o = b.anim(name, "characters", "hero", "idle-down", x, y, frame_rate=9)
    if physics:
        b.component(o, "RigidbodyComponent", body_type=K("Dynamic"), shape=K("Circle"), radius=9.0,
                    gravity_scale=0.0, fixed_rotation=True, linear_damping=8.0, friction=0.0)
    if listener:
        b.component(o, "AudioListenerComponent")
    b.set_tags(o, "player")
    b.script(o, "scripts/common/mover.py")
    return o


def wall(b: "SceneBuilder", name: str, x: float, y: float, w: float, h: float, layer: str = "World"):
    # (x, y) is the collider centre.
    """An invisible static box collider (also blocks navigation)."""
    o = b.obj(name, x, y, 0.5, layer=layer)
    b.component(o, "RigidbodyComponent", body_type=K("Static"), shape=K("Box"), width=float(w), height=float(h))
    return o


def place_tree(b: "SceneBuilder", name: str, image: str, x: float, y: float, collider: bool = True):
    """A tree sprite plus a trunk collider at its feet."""
    o = b.image(name, "environment", image, x, y)
    if collider:
        h = SIZES[("environment", image)][1]
        wall(b, name + "Trunk", x, y + h / 2 - 8, 16, 10)
    return o


def build(name: str, fn) -> str:
    """Run ``fn(SceneBuilder)`` in a fresh headless session and save."""
    with Session() as s:
        b = SceneBuilder(s, name)
        fn(b)
        b.check_stamps()
        return b.save()
