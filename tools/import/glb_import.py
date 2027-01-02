#!/usr/bin/env python3
# MIT License (c) 2026 Binary Dice Games
"""Render 3D models (.glb, .gltf) into genie sprites and tilesets
(docs/importing.md, design in spec/62_glb_import/DESIGN.md).

    python tools/import/glb_import.py fox.glb --assets path/to/project/assets --height 2

Every animation frame is rendered from the chosen view, turned to each
direction, as colour, normal and depth images:

    textures/<name>/*.png            sprite frames, ``<clip>-<direction>``
    textures/<name>.meta/.info       texture_atlas toolchain
    prefabs/<name>.prefab/...        object that plays the first animation
    textures/<name>-tiles/*.png      the same cut into tiles
    textures/<name>-tiles.meta/...   texture_atlas toolchain, with slices
    tilesets/<name>.meta/.info       tileset toolchain, one stamp per animation

With ``--output building`` they are the pictures of one building of a tilemap
instead (spec/75_buildings/DESIGN.md section 7.4).

Needs Blender as a Python module (about 1 GB), which wants Python 3.13:
``pip install bpy numpy Pillow OpenEXR``.
"""

import argparse
import contextlib
import json
import math
import os
import re
import sys
import struct
import tempfile
import urllib.parse

import import_request

try:
    import numpy as np
    from PIL import Image
except ImportError as error:
    if __name__ != "__main__":
        raise
    import_request.missing_module(error, "bpy numpy Pillow OpenEXR")

IMPORT_TAG = "imported:glb"
CHANNEL_WORDS = ("color", "albedo", "normal", "depth")
MAX_CANVAS = 2048  # pixels; larger ones are most likely a wrong --height
MAX_BUILDING = 32  # cells along an edge, as the engine's

# Screen units down per unit of ground depth, and up per unit of height, in
# genie's own drawing of each view (spec/61_isometric_view/DESIGN.md).
VIEWS = {"isometric": (0.5, 1.0), "top": (1.0, 1.0), "overhead": (1.0, 0.0), "side": (0.0, 1.0)}

# Where the model faces on the screen, 22.5 degrees apart; a model faces the
# viewer unturned. The names are src/math/direction_set.hpp's.
DIRECTIONS = ["down", "down-by-right", "down-right", "right-by-down", "right", "right-by-up", "up-right",
              "up-by-right", "up", "up-by-left", "up-left", "left-by-up", "left", "left-by-down", "down-left",
              "down-by-left"]

FAINT_SHADOW = 0.04  # darkness left out, or the sky's share would fill the canvas
SUBTEXELS = 4  # samples per texel side when projecting onto a block
ROOT_HALF = math.sqrt(0.5)
DEVICES = ("auto", "gpu", "cpu")
GPU_BACKENDS = ("OPTIX", "CUDA", "HIP", "ONEAPI", "METAL")  # the faster first


class ImportError_(Exception):
    """A malformed or unsupported input."""


class MissingModule(ImportError_):
    """Blender is not installed."""


def warn(message):
    print(f"warning: {message}", file=sys.stderr)


def sanitize(name, fallback="model"):
    """A name safe in atlas source files: ``_`` separates the channel token
    and ``@``/``,`` are reserved for slices."""
    return re.sub(r"[^A-Za-z0-9-]+", "-", name).strip("-") or fallback


def unique(name, used):
    candidate, n = name, 1
    while candidate.lower() in used:
        n += 1
        candidate = f"{name}-{n}"
    used.add(candidate.lower())
    return candidate


# ── Planning (no Blender) ────────────────────────────────────────────────────

class Projection:
    """The camera of one view.

    @c elevation is in radians. @c stretch scales the picture vertically: 1
    keeps the model's own proportions, while with @p match_grid ground and
    heights both fall exactly where genie draws them. @c ground and @c height
    are the resulting screen units per unit of depth and height.
    """

    def __init__(self, view, match_grid=False):
        ground, height = VIEWS[view]
        self.view = view
        if match_grid:
            self.elevation = math.atan2(ground, height)
            self.stretch = math.hypot(ground, height)
        else:
            # Isometric cells must stay 2:1 even so: that is 30 degrees.
            self.elevation = math.radians(30) if view == "isometric" else math.atan2(ground, height)
            self.stretch = 1.0
        self.ground = math.sin(self.elevation) * self.stretch
        self.height = math.cos(self.elevation) * self.stretch
        # Axes in model space: x right, y away from the viewer, z up.
        self.right = np.array([1.0, 0.0, 0.0])
        self.up = np.array([0.0, math.sin(self.elevation), math.cos(self.elevation)])
        self.back = np.array([0.0, -math.cos(self.elevation), math.sin(self.elevation)])  # to the camera


def directions_of(view, count):
    """The names of @p count directions, the first one being the front. The
    isometric view's four are the axes of its cells."""
    if count >= 8:
        return DIRECTIONS[::len(DIRECTIONS) // count]
    if view == "isometric":
        return ["down-left", "down-right", "up-right", "up-left"][:count]
    return ["down", "right", "up", "left"][:count]


def yaw_of(direction):
    """Turn about the vertical axis, in radians, that makes a model face
    @p direction."""
    return math.radians(360.0 / len(DIRECTIONS) * DIRECTIONS.index(direction))


def turned(points, yaw):
    c, s = math.cos(yaw), math.sin(yaw)
    return np.stack([points[:, 0] * c - points[:, 1] * s, points[:, 0] * s + points[:, 1] * c, points[:, 2]], 1)


def extremes(points, axes):
    """The points of @p points that lie furthest each way along each of
    @p axes: all that is needed to bound them along those axes."""
    along = points @ np.asarray(axes).T
    return points[np.unique(np.concatenate([along.argmin(0), along.argmax(0)]))]


def bounding_axes(projection, yaws, suns=()):
    """The axes, in the unturned model's space, along which canvases, depth and
    blocks are measured."""
    axes = [np.array([0.0, 0.0, 1.0]), np.array([1.0, 0.0, 0.0]), np.array([0.0, 1.0, 0.0])]
    for yaw in yaws:
        seen = [projection.right, projection.up, projection.back, np.array([ROOT_HALF, -ROOT_HALF, 0.0]),
                np.array([ROOT_HALF, ROOT_HALF, 0.0])]
        for sun in suns:  # where the shadow of (x, y, z) falls: x - z * sun.x / sun.z, ...
            seen += [np.array([1.0, 0.0, -sun[0] / sun[2]]), np.array([0.0, 1.0, -sun[1] / sun[2]])]
        axes += [turned(axis[None], -yaw)[0] for axis in seen]
    return axes


class Canvas:
    """An image size and the pixel the model's origin falls on."""

    def __init__(self, width, height, pivot):
        self.width, self.height, self.pivot = width, height, pivot

    def __repr__(self):
        return f"{self.width}x{self.height} pivot {self.pivot}"


def plan_canvas(points, projection, pixels, pad=2):
    """The smallest canvas, centred on the origin, that holds @p points (already
    turned) at @p pixels per unit."""
    x = points @ projection.right * pixels
    y = points @ projection.up * projection.stretch * pixels
    half = math.ceil(max(np.abs(x).max(), 0.5) + pad)
    top, bottom = math.ceil(max(y.max(), 0.0) + pad), math.ceil(max(-y.min(), 0.0) + pad)
    bottom += (top + bottom) % 2
    return Canvas(2 * half, top + bottom, (half, top))


def plan_block(points, projection, cells):
    """The box ``(width, depth, height)`` in cells, centred on the origin, that
    holds @p points (already turned) at @p cells per unit in the isometric view.

    Heights are those of the picture, so with natural proportions the box is a
    little lower than the model."""
    x = (points[:, 0] - points[:, 1]) * ROOT_HALF * cells  # along the map's x axis
    y = -(points[:, 0] + points[:, 1]) * ROOT_HALF * cells
    size = [2 * np.abs(x).max(), 2 * np.abs(y).max(), points[:, 2].max() * projection.height * cells]
    return tuple(max(1, math.ceil(s - 1e-3)) for s in size)


def building_box(points, cells):
    """The box ``[width, depth, levels]`` in cells that holds @p points, an
    unturned model standing on the ground, at @p cells per unit."""
    size = [*np.ptp(points[:, :2], axis=0), points[:, 2].max()]
    return [max(1, math.ceil(s * cells - 1e-3)) for s in size]


def plan_building(points, projection, yaw, box, cells, pixels, pad=2):
    """The canvas of a building seen turned by @p yaw, and the pixel of it that
    stands on the near corner (isometric) or the middle of the near edge of its
    @p box, which is centred on the origin (spec/75_buildings section 3.5).

    The origin can fall between two pixels, so that the corner is a whole one."""
    w, d = box[0] / cells / 2, box[1] / cells / 2
    corners = turned(np.array([[-w, -d, 0], [w, -d, 0], [w, d, 0], [-w, d, 0]], float), yaw)
    across = corners @ projection.right * pixels
    down = -(corners @ projection.up) * projection.stretch * pixels
    isometric = projection.view == "isometric"
    near = (float(across[down.argmax()]) if isometric else 0.0, float(down.max()))
    canvas = plan_canvas(np.concatenate([turned(points, yaw), corners]), projection, pixels, pad)
    shift = round(-near[1] % 1.0, 3) % 1.0
    if shift:
        canvas.height += 2
        canvas.pivot = (canvas.pivot[0], canvas.pivot[1] + shift)
    return canvas, [float(round(canvas.pivot[0] + near[0])), float(round(canvas.pivot[1] + near[1]))]


def frame_times(first, last, fps, clip_fps, loops):
    """Times (in Blender frames) of a clip sampled at @p fps. A looping clip's
    last pose is its first one again, so it is left out."""
    steps = max(1, round((last - first) / clip_fps * fps))
    if last <= first:
        return [first]
    return [first + i * (last - first) / steps for i in range(steps if loops else steps + 1)]


# ── Pixels (no Blender) ──────────────────────────────────────────────────────

def srgb(linear):
    linear = np.clip(linear, 0.0, 1.0)
    return np.where(linear <= 0.0031308, linear * 12.92, 1.055 * linear ** (1 / 2.4) - 0.055)


class Frame:
    """One picture as float arrays: @c cover ``(h, w, 1)`` 0 or 1, @c color
    ``(h, w, 3)`` sRGB in 0..1, @c normal ``(h, w, 3)`` in image axes (x right,
    y down, z to the viewer) and @c depth ``(h, w, 1)``, 0 far to 1 near."""

    def __init__(self, cover, color, normal, depth):
        self.cover, self.color, self.normal, self.depth = cover, color, normal, depth

    def gathered(self, gather, count):
        """Reduces the picture: @p gather sums the @p count samples of every
        output pixel. Only covered samples weigh in, and a pixel is opaque when
        at least half of them are."""
        hits = gather(self.cover)
        some = np.maximum(hits, 1)
        keep = hits * 2 >= count
        normal = gather(self.normal * self.cover)
        length = np.linalg.norm(normal, axis=-1, keepdims=True)
        normal = normal / np.maximum(length, 1e-6)
        return Frame(keep.astype(np.float32), np.where(keep, gather(self.color * self.cover) / some, 0),
                     np.where(keep & (length > 1e-6), normal, [0, 0, 1]),
                     np.where(keep, gather(self.depth * self.cover) / some, 0))

    def placed(self, canvas, target):
        """The picture of @p canvas on another one, with the pivots aligned."""
        dx, dy = target.pivot[0] - canvas.pivot[0], target.pivot[1] - canvas.pivot[1]
        x0, y0 = max(dx, 0), max(dy, 0)
        x1, y1 = min(dx + canvas.width, target.width), min(dy + canvas.height, target.height)

        def move(source, empty):
            out = np.empty((target.height, target.width, source.shape[-1]), source.dtype)
            out[:] = empty
            if x1 > x0 and y1 > y0:
                out[y0:y1, x0:x1] = source[y0 - dy:y1 - dy, x0 - dx:x1 - dx]
            return out

        return Frame(move(self.cover, 0), move(self.color, 0), move(self.normal, [0, 0, 1]), move(self.depth, 0))

    def images(self):
        """``{channel: image}`` in genie's conventions."""
        color = np.concatenate([self.color, self.cover], -1)
        return {
            "color": Image.fromarray((np.clip(color, 0, 1) * 255).round().astype(np.uint8), "RGBA"),
            "normal": Image.fromarray(np.clip(self.normal * 127.5 + 128, 0, 255).astype(np.uint8), "RGB"),
            "depth": Image.fromarray((np.clip(self.depth[..., 0], 0, 1) * 65535).round().astype(np.uint16)),
        }


def block_sum(array, n):
    """Sums @p array over ``n x n`` squares."""
    h, w, c = array.shape
    return array.reshape(h // n, n, w // n, n, c).sum((1, 3))


def reduced(frame, supersample):
    return frame.gathered(lambda a: block_sum(a, supersample), supersample ** 2)


def block_sheet(frame, pivot, cell, box, tile):
    """The unfolded faces of a block stamp (DESIGN section 5) that show
    @p frame, an isometric picture with its origin at pixel @p pivot and
    @p cell pixels per map cell.

    @param box   ``(width, depth, height)`` in cells, centred on the origin.
    @param tile  Texels per cell of the result.
    """
    width, depth, height = box
    n = SUBTEXELS * tile

    def face(cols, rows, place):
        across, down = np.meshgrid((np.arange(cols * n) + 0.5) / n, (np.arange(rows * n) + 0.5) / n)
        return np.stack(np.broadcast_arrays(*place(across, down)))

    where = np.full((3, (depth + height) * n, (width + depth) * n), np.nan)
    where[:, :depth * n, :width * n] = face(width, depth, lambda i, j: (i - width / 2, j - depth / 2, float(height)))
    where[:, depth * n:, :width * n] = face(width, height, lambda i, j: (i - width / 2, depth / 2, height - j))
    where[:, depth * n:, width * n:] = face(depth, height, lambda i, j: (width / 2, depth / 2 - i, height - j))
    x, y, z = where
    u = np.floor((x - y) * ROOT_HALF * cell + pivot[0])
    v = np.floor(((x + y) * ROOT_HALF * 0.5 - z) * cell + pivot[1])
    h, w = frame.cover.shape[:2]
    inside = (u >= 0) & (v >= 0) & (u < w) & (v < h)  # NaN: the corner without a face
    row, col = np.where(inside, v, 0).astype(int), np.where(inside, u, 0).astype(int)
    return frame.gathered(lambda a: block_sum(a[row, col] * inside[..., None], SUBTEXELS), SUBTEXELS ** 2)


# ── Lights ───────────────────────────────────────────────────────────────────

def sun_vector(azimuth, elevation):
    """Unit vector toward a sun: @p azimuth in degrees from the viewer, negative
    to the left; axes as in Projection."""
    azimuth, elevation = math.radians(azimuth), math.radians(elevation)
    return np.array([math.sin(azimuth) * math.cos(elevation), -math.cos(azimuth) * math.cos(elevation),
                     math.sin(elevation)])


def load_rig(lights, sun):
    """The light rig as a dict: ``--lights sun`` with @p sun ``(azimuth,
    elevation)``, ``model``, or a JSON file (docs/importing.md)."""
    sky = {"color": [0.75, 0.85, 1.0], "strength": 0.45}
    if lights == "model":
        return {"model": True, "sky": {"color": [1.0, 1.0, 1.0], "strength": 0.1}, "lights": []}
    if lights == "sun":
        rig = {"sky": sky, "lights": [{"type": "sun", "azimuth": sun[0], "elevation": sun[1], "strength": 3.0,
                                       "color": [1.0, 0.95, 0.85]}]}
    else:
        import_request.note_input(lights)
        try:
            with open(lights, encoding="utf-8") as f:
                rig = json.load(f)
        except (OSError, ValueError) as e:
            raise ImportError_(f"{lights}: {e}") from e
        if not isinstance(rig, dict) or not isinstance(rig.get("lights", []), list):
            raise ImportError_(f"{lights}: expected an object with \"sky\" and \"lights\"")
        rig = {"sky": {**sky, "strength": 0.0, **rig.get("sky", {})}, "lights": rig.get("lights", [])}
    for light in rig["lights"]:
        if light.get("type") not in ("sun", "point"):
            raise ImportError_(f"light type {light.get('type')!r} is not \"sun\" or \"point\"")
        if light["type"] == "sun" and not 5 <= light.setdefault("elevation", 45) <= 90:
            raise ImportError_("a sun's elevation must be between 5 and 90 degrees")
        if light["type"] == "point" and len(light.get("position", ())) != 3:
            raise ImportError_("a point light needs a \"position\" [right, toward the viewer, up] in metres")
    return rig


def suns_of(rig):
    return [sun_vector(l.get("azimuth", 0), l["elevation"]) for l in rig["lights"] if l["type"] == "sun"]


def referenced_files(source):
    """The files model @p source names: a `.gltf` keeps its buffers and textures
    beside it. Empty for a file that cannot be read; loading it reports that."""
    try:
        with open(source, "rb") as f:
            data = f.read(20)
            if data[:4] == b"glTF":
                data = f.read(struct.unpack_from("<I", data, 12)[0])
            else:
                data += f.read()
        document = json.loads(data)
        entries = document.get("buffers", []) + document.get("images", [])
        uris = [e["uri"] for e in entries if "uri" in e]
    except (OSError, ValueError, struct.error, AttributeError, TypeError):
        return []
    folder = os.path.dirname(os.path.abspath(source))
    return [os.path.normpath(os.path.join(folder, urllib.parse.unquote(u))) for u in uris if not u.startswith("data:")]


# ── Rendering (Blender) ──────────────────────────────────────────────────────

@contextlib.contextmanager
def quiet():
    """Hides what Blender prints on the standard output, from native code and
    from Python."""
    sys.stdout.flush()
    saved = os.dup(1)
    with open(os.devnull, "w", encoding="utf-8") as null:
        os.dup2(null.fileno(), 1)
        try:
            # sys.stdout too: a Windows console stream fails to write (WinError
            # 1) once its descriptor is the null device.
            with contextlib.redirect_stdout(null):
                yield
        finally:
            os.dup2(saved, 1)
            os.close(saved)


class Model:
    """A loaded model on a turntable, posed and rendered through Blender.

    @c clips maps a clip's name to ``(first, last)`` in Blender frames.
    """

    def __init__(self, path):
        try:
            import bpy  # first: it provides addon_utils
            import addon_utils
            import OpenEXR
        except ImportError as e:
            raise MissingModule(f"{e}; run: pip install bpy numpy Pillow OpenEXR (bpy wants Python 3.13)") from e
        self.bpy, self.exr = bpy, OpenEXR
        with quiet():
            bpy.ops.wm.read_factory_settings(use_empty=True)
            # default_set: or the add-on has no preferences, where GPUs are.
            addon_utils.enable("cycles", default_set=True)
            addon_utils.enable("io_scene_gltf2")
            try:
                bpy.ops.import_scene.gltf(filepath=os.path.abspath(path))
            except RuntimeError as e:
                raise ImportError_(f"{path}: {e}") from e
        self.scene = bpy.context.scene
        self.layer = self.scene.view_layers[0]
        # The importer adds helper meshes (bone shapes) to a hidden collection.
        self.meshes = [o for o in self.scene.objects if o.type == "MESH" and
                       any(c.name != "glTF_not_exported" for c in o.users_collection)]
        self.lights = [o for o in self.scene.objects if o.type == "LIGHT"]
        if not self.meshes:
            raise ImportError_(f"{path}: the file has no meshes")
        self.table = bpy.data.objects.new("turntable", None)
        self.scene.collection.objects.link(self.table)
        for obj in list(self.scene.objects):
            if obj.parent is None and obj is not self.table:
                world = obj.matrix_world.copy()
                obj.parent = self.table
                obj.matrix_world = world
        self.offset = np.zeros(3)
        self._read_clips()
        self._add_albedo_output()

    # Animation. The importer makes an NLA track per clip on every object and
    # shape key block the clip moves.

    def _read_clips(self):
        self.animated = [i for i in [*self.scene.objects, *self.bpy.data.shape_keys] if i.animation_data]
        self.tracks, self.clips = {}, {}
        for owner in self.animated:
            for track in reversed(owner.animation_data.nla_tracks):  # the file's order
                for strip in track.strips:
                    self.tracks.setdefault(track.name, {})[owner] = (strip.action, strip.action_slot)
                    first, last = strip.action.frame_range
                    old = self.clips.get(track.name, (first, last))
                    self.clips[track.name] = (min(old[0], first), max(old[1], last))
            owner.animation_data.use_nla = False
            owner.animation_data.action = None
        self.rest = [(t, t.location.copy(), t.rotation_quaternion.copy(), t.rotation_euler.copy(), t.scale.copy())
                     for t in self._movable()]

    def _movable(self):
        for obj in self.scene.objects:
            if obj is not self.table:
                yield obj
                if obj.pose:
                    yield from obj.pose.bones

    def use_clip(self, name):
        """Starts clip @p name (None: the pose in the file) from the rest pose,
        so nothing of the former clip stays."""
        for owner in self.animated:
            owner.animation_data.action = None
        for thing, location, quaternion, euler, scale in self.rest:
            thing.location, thing.rotation_quaternion = location, quaternion
            thing.rotation_euler, thing.scale = euler, scale
        for owner, (action, slot) in self.tracks.get(name, {}).items():
            owner.animation_data.action = action
            owner.animation_data.action_slot = slot

    def go_to(self, time):
        whole = math.floor(time)
        self.scene.frame_set(whole, subframe=time - whole)

    def points(self):
        """Every vertex of the current pose, unturned, in metres: x right, y away
        from the viewer, z up."""
        graph = self.bpy.context.evaluated_depsgraph_get()
        clouds = []
        for obj in self.meshes:
            posed = obj.evaluated_get(graph)
            mesh = posed.to_mesh()
            flat = np.empty(len(mesh.vertices) * 3)
            mesh.vertices.foreach_get("co", flat)
            matrix = np.array(posed.matrix_world)
            clouds.append(flat.reshape(-1, 3) @ matrix[:3, :3].T + matrix[:3, 3])
            posed.to_mesh_clear()
        out = np.concatenate(clouds)
        if not len(out):
            raise ImportError_("the model has no vertices")
        return out

    def place(self, yaw, offset):
        """Turns the model by @p yaw after moving it by @p offset."""
        from mathutils import Matrix, Vector
        self.table.matrix_world = Matrix.Rotation(yaw, 4, "Z") @ Matrix.Translation(Vector(offset))

    # Set-up.

    def _add_albedo_output(self):
        """Links every material's colour to an extra render output, which no
        light changes."""
        output = self.layer.aovs.add()
        output.name, output.type = "albedo", "COLOR"
        for material in self.bpy.data.materials:
            tree = material.node_tree
            if not tree:
                continue
            found = None
            for kind, name in (("BSDF_PRINCIPLED", "Base Color"), ("EMISSION", "Color"), ("BACKGROUND", "Color")):
                node = next((n for n in tree.nodes if n.type == kind), None)  # the latter two: unlit materials
                if node:
                    found = node.inputs[name]
                    break
            if found is None:
                warn(f"material '{material.name}' has no base colour; it is rendered black")
                continue
            aov = tree.nodes.new("ShaderNodeOutputAOV")
            aov.aov_name = "albedo"
            if found.is_linked:
                tree.links.new(found.links[0].from_socket, aov.inputs["Color"])
            else:
                aov.inputs["Color"].default_value = found.default_value

    def _use_gpu(self):
        """Enables the GPUs of the first backend that has any.
        @return Their names with the backend's, or None."""
        with quiet():  # backends without a driver complain
            preferences = self.bpy.context.preferences.addons["cycles"].preferences
            for backend in GPU_BACKENDS:
                try:
                    found = [d for d in preferences.get_devices_for_type(backend) if d.type == backend]
                except (TypeError, ValueError):  # not in this build of Blender
                    continue
                if not found:
                    continue
                preferences.compute_device_type = backend
                for d in preferences.devices:
                    d.use = d.type == backend
                return f"{', '.join(d.name for d in found)} ({backend})"
        return None

    def set_up(self, bake, samples, rig, size, device="auto"):
        """Prepares rendering. @p rig is None without lights; @p size is the
        model's height, which sets how far creases darken; @p device is one of
        DEVICES.
        @return What renders: ``CPU``, or the GPU's name.
        @raises ImportError_ if @p device is ``gpu`` and there is none."""
        bpy, scene = self.bpy, self.scene
        self.bake = bake
        scene.render.engine = "CYCLES"
        cycles = scene.cycles
        gpu = None if device == "cpu" else self._use_gpu()
        if device == "gpu" and not gpu:
            raise ImportError_("--device gpu: Blender finds no GPU it can render on")
        cycles.device = "GPU" if gpu else "CPU"
        cycles.samples = 1 if bake == "albedo" else samples
        cycles.use_adaptive_sampling = cycles.use_denoising = False
        cycles.max_bounces, cycles.diffuse_bounces = (3, 2) if rig else (0, 0)
        cycles.transparent_max_bounces = 16
        cycles.pixel_filter_type, cycles.filter_width = "BOX", 0.01
        scene.render.use_persistent_data = True
        scene.render.film_transparent = True
        scene.render.resolution_percentage = 100
        self.layer.use_pass_combined = self.layer.use_pass_normal = self.layer.use_pass_z = True
        self.layer.use_pass_ambient_occlusion = bake == "ao"
        world = bpy.data.worlds.new("sky")
        scene.world = world
        world.light_settings.distance = max(size * 0.35, 1e-4)
        if not world.node_tree:
            world.use_nodes = True
        sky = next(n for n in world.node_tree.nodes if n.type == "BACKGROUND")
        own = bool(rig and rig.get("model"))
        if own and not self.lights:
            raise ImportError_("--lights model: the file has no lights (KHR_lights_punctual)")
        for light in self.lights:
            light.hide_render = not own
        sky.inputs[0].default_value = (*(rig["sky"]["color"] if rig else (0, 0, 0)), 1)
        sky.inputs[1].default_value = rig["sky"]["strength"] if rig else 0.0
        for spec in rig["lights"] if rig else ():
            self._add_light(spec)
        self.floor = None
        settings = scene.render.image_settings
        with contextlib.suppress(AttributeError, TypeError):
            settings.media_type = "MULTI_LAYER_IMAGE"
        settings.file_format, settings.color_depth = "OPEN_EXR_MULTILAYER", "32"
        data = bpy.data.cameras.new("camera")
        self.camera = bpy.data.objects.new("camera", data)
        scene.collection.objects.link(self.camera)
        scene.camera = self.camera
        data.type, data.sensor_fit = "ORTHO", "HORIZONTAL"
        return gpu or "CPU"

    def _add_light(self, spec):
        from mathutils import Vector
        kind = spec["type"].upper()
        data = self.bpy.data.lights.new(spec["type"], kind)
        light = self.bpy.data.objects.new(spec["type"], data)
        self.scene.collection.objects.link(light)
        data.color = spec.get("color", [1, 1, 1])
        if kind == "SUN":
            data.energy, data.angle = spec.get("strength", 3.0), math.radians(spec.get("angle", 8.0))
            toward = Vector(sun_vector(spec.get("azimuth", 0), spec["elevation"]))
            light.rotation_euler = toward.to_track_quat("Z", "Y").to_euler()
        else:
            data.energy, data.shadow_soft_size = spec.get("strength", 100.0), spec.get("radius", 0.1)
            right, toward, up = spec["position"]
            light.location = (right, -toward, up)

    def look(self, projection, canvas, pixels, depth_range, supersample):
        """Aims the camera so the origin falls on the canvas's pivot at
        @p pixels per metre, and renders @p supersample times as large."""
        from mathutils import Matrix, Vector
        self.projection, self.depth_range, self.supersample = projection, depth_range, supersample
        render = self.scene.render
        render.resolution_x = canvas.width * supersample
        render.resolution_y = canvas.height * supersample
        render.pixel_aspect_x, render.pixel_aspect_y = projection.stretch, 1.0
        far, near = depth_range
        self.distance = near + max(near - far, 1.0)
        data = self.camera.data
        data.ortho_scale = canvas.width / pixels
        data.clip_start, data.clip_end = 1e-3, self.distance - far + max(near - far, 1.0) * 10
        up = (canvas.pivot[1] - canvas.height / 2) / pixels / projection.stretch
        at = projection.back * self.distance + projection.up * up
        axes = Matrix([projection.right, projection.up, projection.back]).transposed().to_4x4()
        self.camera.matrix_world = Matrix.Translation(Vector(at)) @ axes

    # Rendering.

    def _render(self):
        with tempfile.TemporaryDirectory() as folder:
            path = os.path.join(folder, "frame.exr")
            self.scene.render.filepath = path
            with quiet():
                self.bpy.ops.render.render(write_still=True)
            channels = {}
            for part in self.exr.File(path, separate_channels=True).parts:
                channels.update({name.lower(): c.pixels for name, c in part.channels.items()})

        def layer(names, parts):
            for name in names:
                found = [next((v for k, v in channels.items() if k.endswith(f"{name}{p and '.'}{p}")), None)
                         for p in parts]
                if all(f is not None for f in found):
                    return np.stack(found, -1)
            raise ImportError_(f"Blender rendered no {names[0]} (got {', '.join(channels)})")

        return layer

    def render(self):
        """The current pose as a Frame, `supersample` times the canvas."""
        layer = self._render()
        cover = (layer(["combined"], "a") > 0.5).astype(np.float32)
        if self.bake == "lit":
            color = srgb(layer(["combined"], "rgb"))
        else:
            color = srgb(layer(["albedo"], "rgb"))
        if self.bake == "ao":
            color = color * np.clip(layer(["ambient occlusion", "ao"], "rgb")[..., :1], 0, 1)
        p = self.projection
        normal = layer(["normal"], "xyz") @ np.stack([p.right, -p.up, p.back]).T
        normal[..., 2] = np.maximum(normal[..., 2], 0)
        z = layer(["depth.z", "depth.v", "z.z"], [""])
        far, near = self.depth_range
        depth = np.where(cover > 0, (self.distance - z - far) / max(near - far, 1e-6), 0)
        return Frame(cover, color, normal, depth)

    def render_shadow(self):
        """The alpha ``(h, w, 1)`` of the shadow on the ground, reduced to the
        canvas."""
        bpy = self.bpy
        if self.floor is None:
            bpy.ops.mesh.primitive_plane_add(size=100 * self.camera.data.ortho_scale)
            self.floor = bpy.context.object
            self.floor.is_shadow_catcher = True
        self.floor.hide_render = False
        for mesh in self.meshes:
            mesh.visible_camera = False
        try:
            alpha = self._render()(["combined"], "a")
        finally:
            self.floor.hide_render = True
            for mesh in self.meshes:
                mesh.visible_camera = True
        return block_sum(alpha, self.supersample) / self.supersample ** 2


# ── Output ───────────────────────────────────────────────────────────────────

def write_json(path, document):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(document, f, indent=2)
        f.write("\n")


def write_info(path, description, kind):
    """Writes an ``.info`` sidecar; an existing one (maybe edited) is kept."""
    if not os.path.exists(path):
        write_json(path, {"format": 1, "description": description, "tags": [f"kind:{kind}", IMPORT_TAG],
                          "authored_by": "human"})


def is_imported(assets, relative):
    try:
        with open(os.path.join(assets, relative + ".info"), encoding="utf-8") as f:
            return IMPORT_TAG in json.load(f).get("tags", [])
    except (OSError, ValueError):
        return False


def check_targets(assets, targets):
    """@raises ImportError_ if an asset of @p targets, ``(folder, name)``,
    exists and is not this tool's."""
    for folder, name in targets:
        relative = f"{folder}/{name}"
        if is_imported(assets, relative):
            continue
        for existing in {"textures": (".meta", ""), "prefabs": (".meta", ".prefab"), "tilesets": (".meta",)}[folder]:
            if os.path.exists(os.path.join(assets, relative + existing)):
                raise ImportError_(f"{relative + existing} already exists; pass --name or --force")


class Writer:
    """Writes asset sources below @p assets and remembers their paths."""

    def __init__(self, assets):
        self.assets, self.written = assets, []

    def json(self, relative, document):
        write_json(os.path.join(self.assets, relative), document)
        self.written.append(relative)

    def info(self, relative, description, kind):
        write_info(os.path.join(self.assets, relative), description, kind)
        self.written.append(relative)

    def atlas(self, name, images, extra, filtering, description):
        """The images ``{file stem: image}`` and `.meta` of atlas @p name;
        images of an earlier import that are gone now are removed."""
        folder = os.path.join(self.assets, "textures", name)
        ours = is_imported(self.assets, f"textures/{name}")
        os.makedirs(folder, exist_ok=True)
        if ours:
            for file in os.listdir(folder):
                if file.endswith(".png") and file[:-4] not in images:
                    os.remove(os.path.join(folder, file))
        for stem, image in sorted(images.items()):
            image.save(os.path.join(folder, stem + ".png"))
            self.written.append(f"textures/{name}/{stem}.png")
        self.json(f"textures/{name}.meta",
                  {"toolchain": "texture_atlas", "sources": [{"role": "images", "path": name}], "output_name": name,
                   "filter": filtering, "padding": 2, **extra})
        self.info(f"textures/{name}.info", description, "atlas")


def direction_sets(sheets, labels):
    """The atlas's ``"directions"``: one set per animation @p labels of each of
    the sprites @p sheets, also with a single direction, so that playing
    ``walk`` shows the side a view sees. Every direction is rendered on its
    own, so none is mirrored."""
    return [{"image": f"{sheet}_{label}"} for sheet in sheets for label in labels]


def sprite_components(atlas, image, canvas, scale, animation, fps, emissive):
    """@p animation, a direction set, "" makes a still sprite: genie shows an
    animated one only while it has an animation."""
    reference = f"textures/{atlas}.atlas#{image}"
    # Manual, or the size would be the image's pixels whatever the scale.
    sprite = {"image": reference, "size_mode": "Manual", "width": canvas.width * scale,
              "height": canvas.height * scale, "pivot_source": "Image"}
    if emissive:
        sprite["emissive"] = emissive
    components = [{"class": "PoseComponent", "fields": {"position": [0.0, 0.0, 0.0], "facing": "South"}},
                  {"class": "SpriteComponent", "fields": sprite}]
    if animation:
        components.append({"class": "AnimatedSpriteComponent", "fields": {
            "image": reference, "animation": animation, "frame_rate": float(fps), "loop": True, "playing": True}})
    return components


def build_prefab(name, canvas, shadow_canvas, scale, animation, fps, emissive):
    """An object that plays @p animation; with a shadow, one with the two
    children ``Shadow`` and ``Sprite``, drawn in that order."""
    def node(label, components, children=()):
        return {"class": "Object", "fields": {"name": label}, "components": components, "children": list(children)}

    body = sprite_components(name, name, canvas, scale, animation, fps, emissive)
    if shadow_canvas is None:
        return {"genie_prefab": 1, "root": node(name, body)}
    shadow = sprite_components(name, f"{name}-shadow", shadow_canvas, scale, animation, fps, 1.0)
    return {"genie_prefab": 1, "root": node(name, body[:1], [node("Shadow", shadow), node("Sprite", body)])}


# ── Import ───────────────────────────────────────────────────────────────────

class Stamps:
    """Collects the tile sheets of one view."""

    def __init__(self, projection, tile, supersample, canvas, box, extent):
        """@param box     Of the isometric view: ``{direction: cells}``.
        @param extent  Of the others: pixels ``(half width, up, down)`` that
                       hold every picture."""
        self.view, self.tile, self.supersample = projection.view, tile, supersample
        self.canvas, self.box = canvas, box
        self.images, self.stamps = {}, []
        if box is None:
            half, up, down = extent
            columns = math.ceil(2 * half / tile)
            if self.view == "overhead":
                rows = math.ceil(2 * max(up, down) / tile)
                pivot = rows * tile // 2
            else:  # standing on the bottom row
                rows = math.ceil((up + down) / tile)
                pivot = rows * tile - down
            self.sheet = Canvas(columns * tile, rows * tile, (columns * tile // 2, pivot))

    def add(self, name, clip, direction, number, large, small):
        """One frame; @p number is None for a still."""
        if self.box is None:
            sheet = small.placed(self.canvas, self.sheet)
        else:
            pivot = [p * self.supersample for p in self.canvas.pivot]
            sheet = block_sheet(large, pivot, self.tile * self.supersample, self.box[direction], self.tile)
        suffix = "" if number is None else f"_{clip}_{number:02}"
        for channel, image in sheet.images().items():
            self.images[f"{name}_{channel}{suffix}"] = image
        if any(stamp["name"] == name for stamp in self.stamps):
            return
        if self.box is None:
            columns, rows = self.sheet.width // self.tile, self.sheet.height // self.tile
            self.stamps.append({"name": name, "anchor": [columns // 2, rows // 2 if self.view == "overhead" else rows - 1]})
        else:
            width, depth, _ = self.box[direction]
            self.stamps.append({"name": name, "block_depth": depth, "anchor": [width // 2, depth // 2]})


def import_building(model, writer, name, file_name, clip, times, seen, projections, hull, offset, cells, grid, fps,
                    filtering, supersample, set_up, log):
    """Renders the model as the building @p name: one picture per view and
    direction of @p seen, and the tileset entry with its box.
    @param times  Of the frames of @p clip, or one for a still.
    @param grid   Pixels per cell, ``tile_size`` and ``isometric_width``.
    @return The paths written."""
    box = building_box(hull, cells)
    if max(box) > MAX_BUILDING:
        raise ImportError_(f"the building would be {box[0]}x{box[1]} cells and {box[2]} levels, more than {MAX_BUILDING}: "
                           "set --height to its height in cells")
    plans = []
    for view, directions in seen.items():
        projection = projections[view]
        pixels = cells * (grid["isometric_width"] * ROOT_HALF if view == "isometric" else grid["tile_size"])
        for direction in directions:
            canvas, pivot = plan_building(hull, projection, yaw_of(direction), box, cells, pixels)
            if max(canvas.width, canvas.height) > MAX_CANVAS:
                raise ImportError_(f"the {view} view needs images of {canvas.width}x{canvas.height} pixels: set --height "
                                   "to the model's height in cells")
            plans.append((view, direction, projection, pixels, canvas, pivot))

    log(f"rendering on {set_up()}")
    log(f"a building of {box[0]}x{box[1]} cells and {box[2]} levels")
    model.use_clip(clip)
    names = {view: name if len(seen) == 1 else f"{name}-{view}" for view in seen}
    moves = len(times) > 1
    label = sanitize(clip or "", "clip").lower()
    images, pivots = {}, []
    for view, direction, projection, pixels, canvas, pivot in plans:
        log(f"  {view} {direction}: {len(times)} frames of {canvas.width}x{canvas.height} pixels")
        along = turned(hull, yaw_of(direction)) @ projection.back
        model.place(yaw_of(direction), offset)
        for number, time in enumerate(times, 1):
            model.go_to(time)
            model.look(projection, canvas, pixels, (float(along.min()), float(along.max())), supersample)
            for channel, image in reduced(model.render(), supersample).images().items():
                images[f"{names[view]}_{channel}_{label}-{direction}_{number:02}" if moves else
                       f"{names[view]}-{direction}_{channel}"] = image
        pivots.append({"image": names[view] + (f"_{label}" if moves else "") + f"-{direction}", "pivot_px": pivot})

    tiles = f"{name}-tiles"
    ours = is_imported(writer.assets, f"tilesets/{name}")
    writer.atlas(tiles, images, {"pivots": pivots, "directions": [
        {"image": f"{image}_{label}" if moves else image} for image in names.values()]}, filtering,
                  f"Building rendered from {file_name}.")
    relative = f"tilesets/{name}.meta"
    document = {}
    if ours:  # keep what was added to it
        with contextlib.suppress(OSError, ValueError), open(os.path.join(writer.assets, relative), encoding="utf-8") as f:
            document = json.load(f)
    used = {"tile_size": [grid["tile_size"]] * 2}
    if "isometric" in seen:
        used["isometric_width"] = grid["isometric_width"]
    document.update({"toolchain": "tileset",
                     "sources": [{"role": "images", "path": f"../textures/{tiles}"},
                                 {"role": "atlas", "path": f"../textures/{tiles}.meta"}],
                     "output_name": name, "atlas": f"textures/{tiles}.atlas", "grid": used, "frame_rate": float(fps)})
    buildings = document.setdefault("buildings", [])
    entry = next((b for b in buildings if b.get("name") == name), None)
    if entry is None:
        entry = {"name": name}
        buildings.append(entry)
    if entry.get("box") != box:
        entry.pop("solid", None)  # of another size
    entry.update({"box": box, "images": [{view: names[view] for view in seen}]})
    writer.json(relative, document)
    writer.info(f"tilesets/{name}.info", f"Building of {box[0]}x{box[1]} cells and {box[2]} levels rendered from "
                f"{file_name}, for the {', '.join(seen)} view{'s' if len(seen) > 1 else ''}.", "tileset")
    return writer.written


def import_file(source, assets, *, name=None, views=("isometric",), directions=None, output="both", tile_size=32,
                isometric_width=None, cell_size=32.0, height=None, cells_per_meter=1.0, fps=12.0, animations=None, bake="ao", lights="sun",
                sun=(-50.0, 45.0), shadow=False, match_grid=False, center=False, filtering="nearest", supersample=4,
                samples=8, device="auto", force=False, log=print):
    """Imports model @p source into the @p assets source tree; the options are
    those of the command line. @return The paths written, relative to
    @p assets.
    @raises ImportError_ on unsupported input, or an existing asset of the same
    name that this tool did not create (unless @p force)."""
    if device not in DEVICES:
        raise ImportError_(f"--device must be one of {', '.join(DEVICES)}")
    if tile_size < 8 or tile_size % 2:
        raise ImportError_("--tile-size must be even and at least 8")
    for value, option in ((fps, "--fps"), (cell_size, "--cell-size"), (cells_per_meter, "--cells-per-meter"),
                          (supersample, "--supersample"), (samples, "--samples"),
                          (1 if height is None else height, "--height")):
        if value <= 0:
            raise ImportError_(f"{option} must be positive")
    isometric_width = isometric_width or 2 * tile_size
    if output == "building":
        if directions not in (None, 1, 4):
            raise ImportError_("a building is drawn from 1 or 4 directions")
        if "overhead" in views:
            raise ImportError_("no view of a building is drawn from straight above: use --view top")
        if isometric_width < 8 or isometric_width % 4:
            raise ImportError_("--isometric-width must be a multiple of 4")
        # One box must fit the pictures of every view.
        match_grid = center = True
    if not os.path.isfile(source):
        raise ImportError_(f"{source}: no such file")
    for path in [source, *referenced_files(source)]:
        import_request.note_input(path)
    name = sanitize(name or os.path.splitext(os.path.basename(source))[0])
    if name.lower() in CHANNEL_WORDS:  # would be read as the channel token
        name += "-model"
    names = {view: name if len(views) == 1 else f"{name}-{view}" for view in views}
    targets = []
    for own in names.values():
        if output in ("both", "sprite"):
            targets += [("textures", own), ("prefabs", own)]
        if output in ("both", "tileset"):
            targets += [("textures", f"{own}-tiles"), ("tilesets", own)]
    if output == "building":
        targets = [("textures", f"{name}-tiles"), ("tilesets", name)]
    if not force:  # before the work, not after
        check_targets(assets, targets)
    rig = load_rig(lights, sun) if bake == "lit" or shadow else None

    model = Model(source)
    clips, used = {}, set()
    for clip in model.clips:
        if animations is None or clip in animations:
            clips[clip] = unique(sanitize(clip, "clip").lower(), used)
    for missing in set(animations or ()) - set(model.clips):
        raise ImportError_(f"no animation '{missing}'; the file has: {', '.join(model.clips) or 'none'}")
    if output == "building" and len(clips) > 1:
        raise ImportError_(f"a building plays one animation: choose it with --animations ({', '.join(clips)})")
    count = directions or (4 if clips or output == "building" else 1)
    seen = {view: directions_of(view, count) for view in views}

    # Every pose, then the bounds of them all.
    projections = {view: Projection(view, match_grid) for view in views}
    suns = suns_of(rig) if shadow and rig else []
    axes = [axis for view in views
            for axis in bounding_axes(projections[view], [yaw_of(d) for d in seen[view]], suns)]
    clip_fps = model.scene.render.fps / model.scene.render.fps_base
    times, hull = {}, []
    for clip in clips or [None]:
        model.use_clip(clip)
        times[clip] = [0.0]
        if clip is not None:
            first, last = model.clips[clip]
            poses = []
            for time in (first, last):
                model.go_to(time)
                poses.append(model.points())
            loops = np.abs(poses[0] - poses[1]).max() < 0.02 * max(np.ptp(poses[0], axis=0).max(), 1e-9)
            times[clip] = frame_times(first, last, fps, clip_fps, loops)
        for time in times[clip]:
            model.go_to(time)
            hull.append(extremes(model.points(), axes))
    hull = np.concatenate(hull)
    low, high = hull.min(0), hull.max(0)
    offset = np.array([0.0, 0.0, -low[2]])
    if center:
        offset[:2] = -(low + high)[:2] / 2
    hull = hull + offset
    tall = max(high[2] - low[2], 1e-6)
    cells = height / tall if height else cells_per_meter
    if output == "building":
        clip = next(iter(clips), None)
        return import_building(model, Writer(assets), name, os.path.basename(source), clip, times[clip], seen, projections,
                               hull, offset, cells, {"tile_size": tile_size, "isometric_width": isometric_width}, fps,
                               filtering, supersample, lambda: model.set_up(bake, samples, rig, tall, device), log)
    pixels = cells * tile_size
    scale = cell_size / tile_size
    plans = {}
    for view in views:
        around = {d: turned(hull, yaw_of(d)) for d in seen[view]}
        everything = np.concatenate(list(around.values()))
        canvas = plan_canvas(everything, projections[view], pixels)
        if max(canvas.width, canvas.height) > MAX_CANVAS:
            raise ImportError_(f"the {view} view needs images of {canvas.width}x{canvas.height} pixels; the model is "
                               f"{tall:.4g} m tall: set --height to its height in cells")
        plans[view] = around, everything, canvas

    log(f"rendering on {model.set_up(bake, samples, rig, tall, device)}")
    writer = Writer(assets)
    file_name = os.path.basename(source)
    total = sum(len(t) for t in times.values()) * count
    for view in views:
        projection, own = projections[view], names[view]
        around, everything, canvas = plans[view]
        along = everything @ projection.back
        depth_range = (float(along.min()), float(along.max()))
        shade = None
        if shadow and output != "tileset":
            ground = [everything]
            for toward in suns:
                ground.append(np.stack([everything[:, 0] - everything[:, 2] * toward[0] / toward[2],
                                        everything[:, 1] - everything[:, 2] * toward[1] / toward[2],
                                        np.zeros(len(everything))], 1))
            if not suns:  # other lights throw it anywhere near
                ground.append(everything * [2, 2, 0])
            soft = tall * pixels * 0.12  # a sun's disc blurs the far end
            shade = plan_canvas(np.concatenate(ground), projection, pixels, pad=max(4, math.ceil(soft)))
        stamps = None
        if output != "sprite":
            box = {d: plan_block(around[d], projection, cells) for d in seen[view]} if view == "isometric" else None
            screen = everything @ projection.up * projection.stretch * pixels
            extent = (max(1, math.ceil(np.abs(everything[:, 0]).max() * pixels - 1e-3)),
                      max(1, math.ceil(max(screen.max(), 0) - 1e-3)), max(0, math.ceil(max(-screen.min(), 0) - 1e-3)))
            stamps = Stamps(projection, tile_size, supersample, canvas, box, extent)
        log(f"{view}: {total} frames of {canvas.width}x{canvas.height} pixels")

        images, played, sets = {}, [], []
        for clip in clips or [None]:
            model.use_clip(clip)
            for direction in seen[view]:
                model.place(yaw_of(direction), offset)
                still = clip is None and count == 1
                label = "still" if clip is None else clips[clip]
                animation = f"{label}-{direction}"
                if not still:
                    if label not in sets:
                        sets.append(label)
                    played.append(animation)
                    log(f"  {animation}: {len(times[clip])} frames")
                stamp = own if still else f"{own}-{direction}" if clip is None else f"{own}-{animation}"
                for number, time in enumerate(times[clip], 1):
                    model.go_to(time)
                    suffixes = [""] if still else [f"_{animation}_{number:02}"]
                    if not still and number == 1 and len(played) == 1:
                        suffixes.append("")  # the image shown when nothing plays
                    model.look(projection, canvas, pixels, depth_range, supersample)
                    large = model.render()
                    small = reduced(large, supersample)
                    if output != "tileset":
                        for channel, image in small.images().items():
                            for suffix in suffixes:
                                images[f"{own}_{channel}{suffix}"] = image
                    if stamps:
                        moving = len(times[clip]) > 1
                        stamps.add(stamp, label, direction, number if moving else None, large, small)
                    if shade:
                        # Soft and dark, it needs less detail than the model.
                        model.look(projection, shade, pixels, depth_range, max(1, supersample // 2))
                        alpha = np.clip((model.render_shadow() - FAINT_SHADOW) / (1 - FAINT_SHADOW), 0, 1)
                        dark = np.concatenate([np.zeros((*alpha.shape[:2], 3)), alpha * 255], -1)
                        for suffix in suffixes:
                            images[f"{own}-shadow_color{suffix}"] = Image.fromarray(
                                dark.round().astype(np.uint8), "RGBA")

        emissive = 1.0 if bake == "lit" else 0.0
        listed = ", ".join(played) or "none"
        if output != "tileset":
            pivots = [{"image": own, "pivot_px": [float(v) for v in canvas.pivot]}]
            sheets = [own]
            if shade:
                pivots.append({"image": f"{own}-shadow", "pivot_px": [float(v) for v in shade.pivot]})
                sheets.append(f"{own}-shadow")
            extra = {"pivots": pivots}
            if sets:
                extra["directions"] = direction_sets(sheets, sets)
            writer.atlas(own, images, extra, filtering, f"Sprite rendered from {file_name}, {view} view.")
            writer.json(f"prefabs/{own}.prefab",
                        build_prefab(own, canvas, shade, scale, sets[0] if sets else "", fps, emissive))
            writer.json(f"prefabs/{own}.meta",
                        {"toolchain": "prefab", "sources": [{"role": "prefab", "path": f"{own}.prefab"}]})
            writer.info(f"prefabs/{own}.info", f"Sprite rendered from {file_name}, {view} view. Animations: {listed}; "
                        f"{fps:g} frames per second.", "prefab")
        if stamps:
            tiles = f"{own}-tiles"
            slices = [{"image": s["name"], "tile_size": [tile_size, tile_size]} for s in stamps.stamps]
            writer.atlas(tiles, stamps.images, {"slices": slices}, filtering,
                         f"Tiles rendered from {file_name}, {view} view.")
            writer.json(f"tilesets/{own}.meta", {
                "toolchain": "tileset",
                "sources": [{"role": "images", "path": f"../textures/{tiles}"},
                            {"role": "atlas", "path": f"../textures/{tiles}.meta"}],
                "output_name": own, "atlas": f"textures/{tiles}.atlas",
                "grid": {"tile_size": [tile_size, tile_size]}, "frame_rate": float(fps), "stamps": stamps.stamps})
            writer.info(f"tilesets/{own}.info", f"Stamps rendered from {file_name} for the {view} view: " +
                        ", ".join(s["name"] for s in stamps.stamps) + ".", "tileset")
    return writer.written


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if len(argv) == 2 and argv[0] == "--request":
        return import_request.run(argv[1], main, {"lights": ("sun", "model")})
    parser = argparse.ArgumentParser(allow_abbrev=False, description="Render 3D models into genie sprites and tilesets.")
    parser.add_argument("input", help=".glb or .gltf file")
    parser.add_argument("--assets", required=True, help="the project's assets/ directory")
    parser.add_argument("--name", help="asset name (default: the file name)")
    parser.add_argument("--output", choices=("both", "sprite", "tileset", "building"), default="both",
                        help="a sprite and block stamps (default), one of them, or a building of a tilemap")
    parser.add_argument("--view", nargs="+", choices=tuple(VIEWS), default=["isometric"],
                        help="the genie views to render for (default: isometric)")
    parser.add_argument("--directions", type=int, choices=(1, 4, 8, 16),
                        help="ways the model faces (default: 4 if animated or a building, else 1)")
    parser.add_argument("--tile-size", type=int, default=32, help="pixels per map cell (default: 32)")
    parser.add_argument("--isometric-width", type=int, metavar="PIXELS",
                        help="with --output building: width of a cell's diamond (default: twice the tile size)")
    parser.add_argument("--cell-size", type=float, default=32.0,
                        help="world units per map cell, the scene's Cell Size (default: 32)")
    parser.add_argument("--height", type=float, help="the model's height in cells")
    parser.add_argument("--cells-per-meter", type=float, default=1.0, help="scale without --height (default: 1)")
    parser.add_argument("--fps", type=float, default=12.0, help="frames per second (default: 12)")
    parser.add_argument("--animations", nargs="+", metavar="NAME", help="only these clips of the file")
    parser.add_argument("--bake", choices=("albedo", "ao", "lit"), default="ao",
                        help="light in the colours: none, darkened creases (default) or all of it")
    parser.add_argument("--lights", default="sun", metavar="sun|model|FILE.json",
                        help="for --bake lit and --shadow: a sun, the file's own lights or a light file")
    parser.add_argument("--sun", type=float, nargs=2, default=(-50.0, 45.0), metavar=("AZIMUTH", "ELEVATION"),
                        help="degrees; azimuth from the viewer, negative to the left (default: -50 45)")
    parser.add_argument("--shadow", action="store_true", help="also render the shadow on the ground (sprites only)")
    parser.add_argument("--match-grid", action="store_true",
                        help="stretch heights to the cells of the grid instead of keeping natural proportions")
    parser.add_argument("--center", action="store_true", help="stand the model on its middle, not on its origin")
    parser.add_argument("--filter", choices=("nearest", "linear"), default="nearest", help="atlas filter")
    parser.add_argument("--supersample", type=int, default=4, help="rendered pixels per side of a pixel (default: 4)")
    parser.add_argument("--samples", type=int, default=8, help="light samples per rendered pixel (default: 8)")
    parser.add_argument("--device", choices=DEVICES, default="auto",
                        help="what renders: a GPU if there is one (auto, default), a GPU or fail, the CPU")
    parser.add_argument("--force", action="store_true", help="overwrite assets this tool did not create")
    args = vars(parser.parse_args(argv))
    args["views"] = list(dict.fromkeys(args.pop("view")))
    args["filtering"] = args.pop("filter")
    try:
        written = import_file(args.pop("input"), args.pop("assets"), **args)
    except MissingModule as e:
        print(f"error: {e}", file=sys.stderr)
        return import_request.EXIT_MISSING_MODULE
    except (ImportError_, ValueError, OSError) as e:
        print(f"error: {e}", file=sys.stderr)
        return 1
    print(f"wrote {sum(1 for p in written if p.endswith('.png'))} images and:")
    for path in written:
        if not path.endswith(".png"):
            print(f"  {path}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
