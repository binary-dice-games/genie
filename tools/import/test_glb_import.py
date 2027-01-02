#!/usr/bin/env python3
# MIT License (c) 2026 Binary Dice Games
"""Tests of glb_import.py: planning and pixel work on synthetic arrays, and,
where Blender's ``bpy`` module is installed, real renders of a small cube
written here.

With GENIE_ASSET_PROCESSOR set to the genie_asset_processor binary, the
rendered sources are also baked.
"""

import contextlib
import importlib.util
import io
import itertools
import json
import math
import os
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

try:
    import numpy as np
    from PIL import Image

    import glb_import as glb
    import import_request
except ImportError as e:  # pragma: no cover
    print(f"skipped: {e}")
    sys.exit(77)

HAS_BLENDER = all(importlib.util.find_spec(m) for m in ("bpy", "OpenEXR"))

# Faces of the test cube in glTF axes (y up, front +z).
RIGHT, LEFT, FRONT, BACK, TOP, BOTTOM = (1, 0, 0), (0, 1, 1), (0, 1, 0), (1, 0, 1), (0, 0, 1), (1, 1, 0)
FACES = [((1, 0, 0), RIGHT), ((-1, 0, 0), LEFT), ((0, 0, 1), FRONT), ((0, 0, -1), BACK), ((0, 1, 0), TOP),
         ((0, -1, 0), BOTTOM)]


def cube_glb(clips=()):
    """A GLB of a one metre cube standing on its origin, each face its own
    colour. @p clips are ``(name, [(second, (x, y, z))])`` translations."""
    data, views, accessors, primitives, materials = b"", [], [], [], []

    def add(values, layout, component, kind, count, **extra):
        nonlocal data
        chunk = struct.pack("<" + layout, *values)
        views.append({"buffer": 0, "byteOffset": len(data), "byteLength": len(chunk)})
        data += chunk + b"\0" * (-len(chunk) % 4)
        accessors.append({"bufferView": len(views) - 1, "componentType": component, "count": count, "type": kind,
                          **extra})
        return len(accessors) - 1

    for normal, color in FACES:
        axis = [abs(v) for v in normal].index(1)
        u = np.roll([1, 0, 0], axis + 1)
        v = np.cross(normal, u)
        corners = [(np.array(normal) + s * u + t * v) / 2 + (0, 0.5, 0) for s, t in ((-1, -1), (1, -1), (1, 1), (-1, 1))]
        position = add(np.ravel(corners), "12f", 5126, "VEC3", 4, min=np.min(corners, 0).tolist(),
                       max=np.max(corners, 0).tolist())
        normals = add(normal * 4, "12f", 5126, "VEC3", 4)
        indices = add((0, 1, 2, 0, 2, 3), "6H", 5123, "SCALAR", 6)
        materials.append({"pbrMetallicRoughness": {"baseColorFactor": [*color, 1], "metallicFactor": 0}})
        primitives.append({"attributes": {"POSITION": position, "NORMAL": normals}, "indices": indices,
                           "material": len(materials) - 1})
    animations = []
    for name, keys in clips:
        times = add([k[0] for k in keys], f"{len(keys)}f", 5126, "SCALAR", len(keys), min=[keys[0][0]],
                    max=[keys[-1][0]])
        moves = add([v for k in keys for v in k[1]], f"{3 * len(keys)}f", 5126, "VEC3", len(keys))
        animations.append({"name": name, "samplers": [{"input": times, "output": moves}],
                           "channels": [{"sampler": 0, "target": {"node": 0, "path": "translation"}}]})
    document = {"asset": {"version": "2.0"}, "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0}],
                "meshes": [{"primitives": primitives}], "materials": materials, "accessors": accessors,
                "bufferViews": views, "buffers": [{"byteLength": len(data)}]}
    if animations:
        document["animations"] = animations
    text = json.dumps(document).encode()
    text += b" " * (-len(text) % 4)
    return (struct.pack("<III", 0x46546C67, 2, 12 + 8 + len(text) + 8 + len(data)) +
            struct.pack("<II", len(text), 0x4E4F534A) + text + struct.pack("<II", len(data), 0x004E4942) + data)


CUBE = np.array(list(itertools.product((-0.5, 0.5), (-0.5, 0.5), (0.0, 1.0))))


def flat(shape, color, cover=1.0):
    h, w = shape
    normal = np.zeros((h, w, 3))
    normal[..., 2] = 1
    return glb.Frame(np.full((h, w, 1), cover), np.tile(np.array(color, float), (h, w, 1)), normal,
                     np.full((h, w, 1), 0.5))


class QuietTest(unittest.TestCase):
    def test_python_output_does_not_reach_the_console_stream(self):
        # A Windows console stream cannot write while descriptor 1 is null.
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            with glb.quiet():
                self.assertIsNot(sys.stdout, out)
                print("noise")
            self.assertIs(sys.stdout, out)
        self.assertEqual(out.getvalue(), "")


class PlanningTest(unittest.TestCase):
    def test_names_are_safe_for_atlases(self):
        self.assertEqual(glb.sanitize("My_model@1,2"), "My-model-1-2")
        self.assertEqual(glb.sanitize("__"), "model")

    def test_projections_draw_the_ground_like_genie(self):
        for view, (ground, height) in glb.VIEWS.items():
            exact = glb.Projection(view, match_grid=True)
            self.assertAlmostEqual(exact.ground, ground)
            self.assertAlmostEqual(exact.height, height)
        natural = glb.Projection("isometric")
        self.assertAlmostEqual(natural.ground, 0.5)  # cells stay 2:1
        self.assertAlmostEqual(natural.height, math.sqrt(3) / 2)
        self.assertEqual(natural.stretch, 1.0)

    def test_directions_are_where_the_model_faces_on_the_screen(self):
        front = np.array([[0.0, -1.0, 0.0]])
        for direction in glb.DIRECTIONS:
            x, y, _ = glb.turned(front, glb.yaw_of(direction))[0]
            words = [(abs(y), "down" if y < 0 else "up"), (abs(x), "right" if x > 0 else "left")]
            words = [word for word in words if word[0] > 0.1]
            if len(words) == 2 and abs(words[0][0] - words[1][0]) > 0.1:
                words = [(0, "-by-".join(word for _, word in sorted(words, reverse=True)))]
            self.assertEqual("-".join(word for _, word in words), direction)
        self.assertEqual(glb.directions_of("isometric", 1), ["down-left"])
        self.assertEqual(set(glb.directions_of("isometric", 4)), {"down-left", "down-right", "up-right", "up-left"})
        self.assertEqual(glb.directions_of("top", 4), ["down", "right", "up", "left"])
        self.assertEqual(glb.directions_of("top", 8),
                         ["down", "down-right", "right", "up-right", "up", "up-left", "left", "down-left"])
        self.assertEqual(glb.directions_of("isometric", 16), glb.DIRECTIONS)

    def test_a_loop_leaves_out_its_repeated_last_pose(self):
        self.assertEqual(glb.frame_times(0, 24, 4, 24, True), [0, 6, 12, 18])
        self.assertEqual(glb.frame_times(0, 24, 4, 24, False), [0, 6, 12, 18, 24])
        self.assertEqual(glb.frame_times(3, 3, 12, 24, True), [3])

    def test_canvas_holds_the_model_and_centres_its_origin(self):
        projection = glb.Projection("side")
        canvas = glb.plan_canvas(CUBE + [0.25, 0, 0], projection, 32, pad=2)
        self.assertEqual((canvas.width, canvas.height), (52, 36))  # 24 + 2 either side
        self.assertEqual(canvas.pivot, (26, 34))

    def test_a_cube_fills_one_cell(self):
        cube = glb.turned(CUBE, glb.yaw_of("down-left"))
        self.assertEqual(glb.plan_block(cube, glb.Projection("isometric", True), 1), (1, 1, 1))
        self.assertEqual(glb.plan_block(cube * [1, 1, 2.2], glb.Projection("isometric"), 1), (1, 1, 2))
        self.assertEqual(glb.plan_block(cube * [1, 1, 2.2], glb.Projection("isometric", True), 1), (1, 1, 3))

    def test_a_building_stands_on_the_near_corner_of_its_box(self):
        # 3 x 2 cells and a little over one level, 32 pixels per diamond.
        house = CUBE * [2.6, 1.9, 1.1]
        box = glb.building_box(house, 1)
        self.assertEqual(box, [3, 2, 2])
        isometric = glb.Projection("isometric", True)
        for direction, across in (("down-left", 1), ("down-right", -1), ("up-right", 1), ("up-left", -1)):
            canvas, pivot = glb.plan_building(house, isometric, glb.yaw_of(direction), box, 1, 32 * math.sqrt(0.5))
            self.assertAlmostEqual(pivot[0] - canvas.pivot[0], across * 8, msg=direction)
            self.assertAlmostEqual(pivot[1] - canvas.pivot[1], 20, msg=direction)
            self.assertLess(pivot[1], canvas.height)
        # A corner half a pixel off moves the picture, not the corner.
        canvas, pivot = glb.plan_building(house, isometric, glb.yaw_of("down-left"), box, 1, 12 * math.sqrt(0.5))
        self.assertAlmostEqual(canvas.pivot[1] % 1, 0.5)
        self.assertEqual(pivot[1] % 1, 0)
        top = glb.Projection("top", True)
        for direction, down in (("down", 16), ("right", 24), ("up", 16), ("left", 24)):
            canvas, pivot = glb.plan_building(house, top, glb.yaw_of(direction), box, 1, 16)
            self.assertEqual((pivot[0] - canvas.pivot[0], pivot[1] - canvas.pivot[1]), (0, down), direction)

    def test_extremes_keep_the_bounds(self):
        points = np.random.default_rng(1).normal(size=(500, 3))
        axes = glb.bounding_axes(glb.Projection("isometric"), [0.0, 1.0], [glb.sun_vector(30, 40)])
        few = glb.extremes(points, axes)
        self.assertLess(len(few), 40)
        for axis in axes:
            self.assertAlmostEqual((few @ axis).max(), (points @ axis).max())
            self.assertAlmostEqual((few @ axis).min(), (points @ axis).min())


class PixelTest(unittest.TestCase):
    def test_reduction_ignores_the_background(self):
        large = flat((4, 4), (1.0, 0.5, 0.0))
        large.cover[:, 1:2] = 0  # half of the left pixels
        large.cover[:, 3:] = 0
        large.cover[2:, 2:] = 0  # a quarter of the lower right one
        large.color[large.cover[..., 0] == 0] = 0
        small = glb.reduced(large, 2)
        self.assertEqual(small.cover[..., 0].tolist(), [[1, 1], [1, 0]])
        np.testing.assert_allclose(small.color[0, 0], (1.0, 0.5, 0.0))
        np.testing.assert_allclose(small.color[1, 1], 0)
        np.testing.assert_allclose(small.normal[1, 1], (0, 0, 1))

    def test_images_follow_genies_conventions(self):
        frame = flat((1, 2), (1.0, 0.0, 0.0))
        frame.normal[0, 1] = (0, 1, 0)  # down the screen
        images = frame.images()
        self.assertEqual(images["color"].getpixel((0, 0)), (255, 0, 0, 255))
        self.assertEqual(images["normal"].getpixel((0, 0)), (128, 128, 255))
        self.assertEqual(images["normal"].getpixel((1, 0)), (128, 255, 128))
        self.assertEqual(images["depth"].getpixel((0, 0)), 32768)

    def test_placing_aligns_the_pivots(self):
        source = flat((2, 2), (1, 1, 1))
        source.color[1, 1] = (0, 1, 0)
        out = source.placed(glb.Canvas(2, 2, (1, 1)), glb.Canvas(4, 3, (2, 2)))
        self.assertEqual(out.cover[..., 0].tolist(), [[0, 0, 0, 0], [0, 1, 1, 0], [0, 1, 1, 0]])
        np.testing.assert_allclose(out.color[2, 2], (0, 1, 0))

    def test_block_sheet_takes_a_picture_apart_into_the_faces_of_its_box(self):
        width, depth, height, cell = 2, 1, 1, 32
        pivot = (60, 60)
        picture = flat((100, 120), (0, 0, 0), cover=0.0)
        colors = {"top": (0, 0, 1), "south": (0, 1, 0), "east": (1, 0, 0)}
        for y, x in itertools.product(range(100), range(120)):  # what a camera sees of the box
            u, v = (x + 0.5 - pivot[0]) / cell / glb.ROOT_HALF, (y + 0.5 - pivot[1]) / cell / glb.ROOT_HALF

            def ground(z):  # the point of the plane at height z under the pixel
                total = 2 * (v + z / glb.ROOT_HALF)
                return (total + u) / 2, (total - u) / 2

            a, b = ground(height)
            if abs(a) <= width / 2 and abs(b) <= depth / 2:
                face = "top"
            else:  # on a side: x or y is known, the height follows
                h_south = -glb.ROOT_HALF * (v - (u + depth) / 2)  # y = depth / 2, x = u + y
                h_east = -glb.ROOT_HALF * (v - (width - u) / 2)  # x = width / 2, y = x - u
                if abs(u + depth / 2) <= width / 2 and 0 <= h_south <= height:
                    face = "south"
                elif abs(width / 2 - u) <= depth / 2 and 0 <= h_east <= height:
                    face = "east"
                else:
                    continue
            picture.cover[y, x], picture.color[y, x] = 1, colors[face]
        sheet = glb.block_sheet(picture, pivot, cell, (width, depth, height), 16)
        self.assertEqual(sheet.cover.shape, (32, 48, 1))
        for (row, col), face in {(0, 0): "top", (0, 1): "top", (1, 0): "south", (1, 1): "south", (1, 2): "east"}.items():
            inner = sheet.color[row * 16 + 2:row * 16 + 14, col * 16 + 2:col * 16 + 14]
            np.testing.assert_allclose(inner, np.broadcast_to(colors[face], inner.shape), err_msg=f"{face} {row},{col}")
        self.assertEqual(sheet.cover[:16, 32:].sum(), 0)  # on no face


class RigTest(unittest.TestCase):
    def rig(self, text):
        with tempfile.TemporaryDirectory() as folder:
            path = os.path.join(folder, "rig.json")
            with open(path, "w", encoding="utf-8") as f:
                f.write(text)
            return glb.load_rig(path, (0, 45))

    def test_sun_directions(self):
        np.testing.assert_allclose(glb.sun_vector(0, 0), (0, -1, 0), atol=1e-9)  # behind the viewer
        self.assertLess(glb.sun_vector(-50, 45)[0], 0)  # from the left
        np.testing.assert_allclose(glb.sun_vector(10, 90), (0, 0, 1), atol=1e-9)

    def test_light_files(self):
        rig = self.rig('{"lights": [{"type": "sun", "azimuth": 20, "elevation": 30}]}')
        self.assertEqual(rig["sky"]["strength"], 0.0)
        self.assertEqual(len(glb.suns_of(rig)), 1)
        for bad in ("[]", "{", '{"lights": [{"type": "moon"}]}', '{"lights": [{"type": "sun", "elevation": 0}]}',
                    '{"lights": [{"type": "point"}]}'):
            with self.assertRaises(glb.ImportError_, msg=bad):
                self.rig(bad)


class RequestTest(unittest.TestCase):
    def test_files_a_model_names(self):
        with tempfile.TemporaryDirectory() as folder:
            path = os.path.join(folder, "fox.gltf")
            glb.write_json(path, {"buffers": [{"uri": "fox.bin"}, {"uri": "data:x;base64,"}, {"byteLength": 1}],
                                  "images": [{"uri": "maps/fur%20red.png"}, {"bufferView": 0}]})
            self.assertEqual(glb.referenced_files(path),
                             [os.path.join(folder, "fox.bin"), os.path.join(folder, "maps", "fur red.png")])
            path = os.path.join(folder, "cube.glb")
            with open(path, "wb") as f:
                f.write(cube_glb())
            self.assertEqual(glb.referenced_files(path), [])
            self.assertEqual(glb.referenced_files(os.path.join(folder, "none.glb")), [])

    def test_the_light_file_is_relative_to_the_meta(self):
        request = {"sources": ["fox.glb"], "name": "fox", "assets": "out", "base_dir": os.path.abspath("art"),
                   "options": {"lights": "rig.json", "view": ["top", "side"], "sun": [-50, 45], "shadow": True}}
        paths = {"lights": ("sun", "model")}
        self.assertEqual(import_request.arguments(request, paths)[3:],
                         ["--lights=" + os.path.abspath("art/rig.json"), "--view", "top", "side", "--sun", "-50", "45",
                          "--shadow"])
        request["options"] = {"lights": "model"}
        self.assertEqual(import_request.arguments(request, paths)[3:], ["--lights=model"])

    def test_the_registry_names_every_importer(self):
        folder = os.path.dirname(os.path.abspath(__file__))
        with open(os.path.join(folder, "importers.json"), encoding="utf-8") as f:
            for entry in json.load(f)["importers"]:
                self.assertTrue(os.path.isfile(os.path.join(folder, entry["script"])), entry)
                self.assertGreaterEqual(entry["version"], 1)


class OutputTest(unittest.TestCase):
    def test_a_shadow_is_drawn_before_the_sprite(self):
        canvas = glb.Canvas(20, 30, (10, 28))
        plain = glb.build_prefab("a", canvas, None, 0.5, "walk", 12, 0.0)["root"]
        self.assertEqual(plain["children"], [])
        self.assertEqual(plain["components"][0]["fields"]["facing"], "South")
        self.assertEqual(plain["components"][2]["fields"]["animation"], "walk")
        self.assertEqual(plain["components"][1]["fields"]["width"], 10.0)
        self.assertEqual(plain["components"][1]["fields"]["size_mode"], "Manual")  # or the width is ignored
        self.assertNotIn("emissive", plain["components"][1]["fields"])
        still = glb.build_prefab("a", canvas, None, 1, "", 12, 0.0)["root"]
        self.assertEqual(len(still["components"]), 2)  # an animated sprite without an animation is not drawn
        self.assertEqual(still["components"][1]["fields"]["image"], "textures/a.atlas#a")
        shaded = glb.build_prefab("a", canvas, canvas, 1, "walk", 12, 1.0)["root"]
        self.assertEqual([c["fields"]["name"] for c in shaded["children"]], ["Shadow", "Sprite"])
        self.assertEqual(len(shaded["components"]), 1)
        self.assertEqual(shaded["children"][1]["components"][1]["fields"]["emissive"], 1.0)

    def test_every_animation_is_a_direction_set(self):
        self.assertEqual(glb.direction_sets(["a", "a-shadow"], ["walk", "idle"]),
                         [{"image": "a_walk"}, {"image": "a_idle"},
                          {"image": "a-shadow_walk"}, {"image": "a-shadow_idle"}])

    def test_assets_of_others_are_not_overwritten(self):
        with tempfile.TemporaryDirectory() as assets:
            glb.check_targets(assets, [("tilesets", "a")])
            glb.write_json(os.path.join(assets, "tilesets/a.meta"), {})
            with self.assertRaises(glb.ImportError_):
                glb.check_targets(assets, [("tilesets", "a")])
            glb.write_info(os.path.join(assets, "tilesets/a.info"), "", "tileset")
            glb.check_targets(assets, [("tilesets", "a")])


@unittest.skipUnless(HAS_BLENDER, "bpy and OpenEXR are not installed")
class RenderTest(unittest.TestCase):
    def setUp(self):
        self.root = tempfile.TemporaryDirectory()
        self.assets = os.path.join(self.root.name, "assets")

    def tearDown(self):
        self.root.cleanup()

    def run_import(self, clips=(), **options):
        source = os.path.join(self.root.name, "cube.glb")
        with open(source, "wb") as f:
            f.write(cube_glb(clips))
        options = {"supersample": 4, "samples": 2, "log": lambda text: None, **options}
        return glb.import_file(source, self.assets, **options)

    def path(self, relative):
        return os.path.join(self.assets, relative)

    def json(self, relative):
        with open(self.path(relative), encoding="utf-8") as f:
            return json.load(f)

    def pixels(self, relative):
        with Image.open(self.path(relative)) as image:
            return np.array(image)

    def test_the_device_is_chosen_and_reported(self):
        lines = []
        self.run_import(device="cpu", log=lines.append)
        self.assertIn("rendering on CPU", lines)
        with mock.patch.object(glb.Model, "_use_gpu", return_value=None):
            self.run_import(device="auto", log=lines.append, force=True)
            self.assertEqual(lines.count("rendering on CPU"), 2)
            with self.assertRaisesRegex(glb.ImportError_, "no GPU"):
                self.run_import(device="gpu", force=True)

    def bake(self):
        processor = os.environ.get("GENIE_ASSET_PROCESSOR")
        if not processor:
            return None
        out = os.path.join(self.root.name, "resources")
        done = subprocess.run([processor, f"--assets_dir={self.assets}", f"--output_dir={out}"], capture_output=True,
                              text=True, check=False)
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)
        return out

    def test_a_cube_becomes_a_block_stamp_with_a_colour_per_face(self):
        written = self.run_import(match_grid=True, bake="albedo")
        self.assertIn("tilesets/cube.meta", written)
        sheet = self.pixels("textures/cube-tiles/cube_color.png")
        self.assertEqual(sheet.shape, (64, 64, 4))
        normals = self.pixels("textures/cube-tiles/cube_normal.png").astype(int)
        # Facing south: front to the left, the model's left hand side to the right.
        for (x, y), color, normal in (((16, 16), TOP, (0, -0.5, 1)), ((16, 48), FRONT, (-1, 1, 1)),
                                      ((48, 48), RIGHT, (1, 1, 1))):
            np.testing.assert_array_equal(sheet[y, x], [*(255 * c for c in color), 255])
            signs = (normals[y, x] - 128) / 127.5
            for axis, expected in enumerate(normal):
                self.assertGreaterEqual(signs[axis] * np.sign(expected) + (expected == 0), 0.3 if expected else 0.9)
        self.assertEqual(sheet[:32, 32:, 3].max(), 0)
        for part in (sheet[:32, :32], sheet[32:, :32], sheet[32:, 32:]):
            self.assertGreater((part[..., 3] > 0).mean(), 0.93)  # the cube fills its cell
        meta = self.json("tilesets/cube.meta")
        self.assertEqual(meta["stamps"], [{"name": "cube", "block_depth": 1, "anchor": [0, 0]}])
        out = self.bake()
        if out:
            self.assertTrue(os.path.exists(os.path.join(out, "tilesets/cube.tileset")))

    def test_sprite_canvas_pivot_and_depth(self):
        self.run_import(output="sprite", views=("side",), bake="albedo", cells_per_meter=2)
        color = self.pixels("textures/cube/cube_color.png")
        self.assertEqual(color.shape, (68, 68, 4))
        opaque = np.argwhere(color[..., 3] > 0)
        self.assertEqual((opaque.min(0).tolist(), opaque.max(0).tolist()), ([2, 2], [65, 65]))
        np.testing.assert_array_equal(color[34, 34], [0, 255, 0, 255])  # the front
        np.testing.assert_array_equal(self.pixels("textures/cube/cube_normal.png")[34, 34], (128, 128, 255))
        depth = self.pixels("textures/cube/cube_depth.png")
        self.assertGreater(depth[34, 34], 65000)  # the nearest there is
        self.assertEqual(depth[0, 0], 0)
        self.assertEqual(self.json("textures/cube.meta")["pivots"], [{"image": "cube", "pivot_px": [34.0, 66.0]}])
        fields = self.json("prefabs/cube.prefab")["root"]["components"][1]["fields"]
        self.assertEqual(fields["height"], 68.0)
        self.assertFalse(os.path.exists(self.path("tilesets")))

    def test_animations_become_stamps_and_sprite_animations(self):
        clips = [("Hop", [(0, (0, 0, 0)), (0.5, (0, 1, 0)), (1, (0, 0, 0))]), ("Go_up", [(0, (0, 0, 0)), (1, (0, 1, 0))])]
        self.run_import(clips, fps=2, supersample=2, tile_size=16, bake="albedo", directions=1)
        images = {f[:-4] for f in os.listdir(self.path("textures/cube")) if "_color" in f}
        self.assertEqual(images, {"cube_color", *(f"cube_color_{a}-down-left_{n:02}" for a, count in
                                                  (("hop", 2), ("go-up", 3)) for n in range(1, count + 1))})
        stamps = self.json("tilesets/cube.meta")["stamps"]
        self.assertEqual([s["name"] for s in stamps], ["cube-hop-down-left", "cube-go-up-down-left"])
        # Both clips share one canvas and one box, two cells tall.
        self.assertEqual(self.pixels("textures/cube-tiles/cube-hop-down-left_color_hop_01.png").shape, (48, 32, 4))
        prefab = self.json("prefabs/cube.prefab")["root"]
        self.assertEqual(prefab["components"][2]["fields"]["animation"], "hop")
        self.bake()

        # Importing again drops what is gone and keeps an edited .info.
        info = self.json("prefabs/cube.info")
        glb.write_json(self.path("prefabs/cube.info"), {**info, "description": "mine"})
        self.run_import(clips, fps=2, supersample=2, bake="albedo", directions=1, animations=["Go_up"])
        self.assertFalse([f for f in os.listdir(self.path("textures/cube")) if "hop" in f])
        self.assertEqual(self.json("prefabs/cube.info")["description"], "mine")

    def test_views_and_flat_stamps(self):
        self.run_import(views=("top", "overhead"), tile_size=16, bake="albedo")
        self.assertEqual(self.json("tilesets/cube-top.meta")["stamps"], [{"name": "cube-top", "anchor": [0, 1]}])
        sheet = self.pixels("textures/cube-top-tiles/cube-top_color.png")
        self.assertEqual(sheet.shape, (32, 16, 4))
        self.assertGreater(sheet[-1, 8, 3], 0)  # stands on the bottom row
        above = self.pixels("textures/cube-overhead-tiles/cube-overhead_color.png")
        self.assertEqual(above.shape, (16, 16, 4))
        np.testing.assert_array_equal(above[8, 8], [0, 0, 255, 255])

    def test_a_building_has_a_box_and_a_picture_per_direction(self):
        written = self.run_import(output="building", views=("isometric", "top"), tile_size=16, cells_per_meter=2,
                                  bake="albedo")
        self.assertIn("tilesets/cube.meta", written)
        meta = self.json("tilesets/cube.meta")
        self.assertEqual(meta["grid"], {"tile_size": [16, 16], "isometric_width": 32})
        self.assertEqual(meta["buildings"], [{"name": "cube", "box": [2, 2, 2],
                                              "images": [{"isometric": "cube-isometric", "top": "cube-top"}]}])
        pivots = {p["image"]: p["pivot_px"] for p in self.json("textures/cube-tiles.meta")["pivots"]}
        self.assertEqual(len(pivots), 8)
        fronts = {"down-left": (-4, -12), "down-right": (4, -12)}
        for direction, (x, y) in fronts.items():
            image = self.pixels(f"textures/cube-tiles/cube-isometric-{direction}_color.png")
            px, py = (int(v) for v in pivots[f"cube-isometric-{direction}"])
            np.testing.assert_array_equal(image[py + y, px + x, :3], [0, 255, 0], direction)  # the front
            opaque = np.argwhere(image[..., 3] > 0)
            self.assertEqual(opaque[:, 0].max(), py - 1, "the near corner is the lowest pixel")
            self.assertEqual(np.ptp(opaque[:, 1]) + 1, 64, "two diamonds")
        top = self.pixels("textures/cube-tiles/cube-top-down_color.png")
        px, py = (int(v) for v in pivots["cube-top-down"])
        opaque = np.argwhere(top[..., 3] > 0)
        self.assertEqual((opaque.min(0).tolist(), opaque.max(0).tolist()), ([py - 64, px - 16], [py - 1, px + 15]))
        np.testing.assert_array_equal(top[py - 16, px], [0, 255, 0, 255])
        out = self.bake()
        if out:
            self.assertTrue(os.path.exists(os.path.join(out, "tilesets/cube.tileset")))

        # Again: nothing changes, and what was added to the entry stays.
        meta["buildings"][0]["solid"] = ["##", "#."]
        meta["buildings"].append({"name": "shed", "box": [1, 1, 1]})
        glb.write_json(self.path("tilesets/cube.meta"), meta)
        self.run_import(output="building", views=("isometric", "top"), tile_size=16, cells_per_meter=2, bake="albedo")
        self.assertEqual(self.json("tilesets/cube.meta"), meta)
        np.testing.assert_array_equal(self.pixels("textures/cube-tiles/cube-top-down_color.png"), top)

    def test_a_building_plays_one_animation(self):
        clips = [("Hop", [(0, (0, 0, 0)), (0.5, (0, 1, 0)), (1, (0, 0, 0))]), ("Go", [(0, (0, 0, 0)), (1, (0, 1, 0))])]
        options = {"output": "building", "fps": 2, "supersample": 2, "tile_size": 16, "directions": 1}
        with self.assertRaisesRegex(glb.ImportError_, "one animation"):
            self.run_import(clips, **options)
        self.run_import(clips, animations=["Hop"], **options)
        self.assertEqual(self.json("tilesets/cube.meta")["buildings"][0]["box"], [1, 1, 2])
        images = {f for f in os.listdir(self.path("textures/cube-tiles")) if "_color" in f}
        self.assertEqual(images, {f"cube_color_hop-down-left_{n:02}.png" for n in (1, 2)})
        self.bake()

    def test_baked_light_and_shadow(self):
        self.run_import(output="sprite", bake="lit", shadow=True, samples=4)
        lit = self.pixels("textures/cube/cube_color.png").astype(int)
        opaque = lit[lit[..., 3] > 0][:, :3]
        self.assertGreater(len(np.unique(opaque, axis=0)), 10)  # not the plain colours
        shadow = self.pixels("textures/cube/cube-shadow_color.png")
        self.assertEqual(shadow[..., :3].max(), 0)
        pivot = self.json("textures/cube.meta")["pivots"][1]["pivot_px"]
        x = int(pivot[0])
        # The sun is to the left: the shadow falls to the right and fits.
        self.assertGreater(shadow[:, x:, 3].astype(int).sum(), 1.5 * shadow[:, :x, 3].astype(int).sum())
        self.assertLess(max(shadow[0, :, 3].max(), shadow[-1, :, 3].max(), shadow[:, -1, 3].max()), 64)
        root = self.json("prefabs/cube.prefab")["root"]
        self.assertEqual([c["fields"]["name"] for c in root["children"]], ["Shadow", "Sprite"])
        self.bake()

    def test_errors_write_nothing(self):
        for options in ({"animations": ["Walk"]}, {"cells_per_meter": 1000}, {"tile_size": 7}, {"height": 0},
                        {"bake": "lit", "lights": "model"}, {"output": "building", "directions": 8},
                        {"output": "building", "views": ("overhead",)}, {"output": "building", "isometric_width": 30},
                        {"output": "building", "cells_per_meter": 33}):
            with self.assertRaises(glb.ImportError_, msg=str(options)):
                self.run_import(**options)
            self.assertFalse(os.path.exists(self.assets), options)
        with contextlib.redirect_stderr(io.StringIO()) as err:
            self.assertEqual(glb.main(["missing.glb", "--assets", self.assets]), 1)
        self.assertIn("missing.glb", err.getvalue())


if __name__ == "__main__":
    unittest.main()
