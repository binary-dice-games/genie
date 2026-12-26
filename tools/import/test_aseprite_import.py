#!/usr/bin/env python3
# MIT License (c) 2026 Binary Dice Games
"""Tests of aseprite_import.py on small .aseprite files built here from the
published file format.

With GENIE_ASSET_PROCESSOR set to the genie_asset_processor binary, the
imported sources are also baked.
"""

import contextlib
import io
import json
import os
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

try:
    import aseprite_import
    from PIL import Image
except ImportError as e:  # pragma: no cover
    print(f"skipped: {e}")
    sys.exit(77)

RED, GREEN, BLUE, CLEAR = (255, 0, 0, 255), (0, 255, 0, 255), (0, 0, 255, 255), (0, 0, 0, 0)


def string(text):
    return struct.pack("<H", len(text)) + text.encode()


def chunk(kind, body):
    return struct.pack("<IH", len(body) + 6, kind) + body


def layer(name, flags=1, kind=0, level=0, blend=0, opacity=255):
    return chunk(0x2004, struct.pack("<HHHHHHB3x", flags, kind, level, 0, 0, blend, opacity) + string(name))


def cel(index, pixels, size=(2, 2), x=0, y=0, opacity=255):
    head = struct.pack("<HhhBHh5xHH", index, x, y, opacity, 2, 0, *size)
    return chunk(0x2005, head + zlib.compress(bytes(v for p in pixels for v in p)))


def linked(index, frame):
    return chunk(0x2005, struct.pack("<HhhBHh5xH", index, 0, 0, 255, 1, 0, frame))


def tags(*entries):
    body = struct.pack("<H8x", len(entries))
    for name, first, last, direction in entries:
        body += struct.pack("<HHBH10x", first, last, direction, 0) + string(name)
    return chunk(0x2018, body)


def pivot_slice(name, x, y, px, py):
    return chunk(0x2022, struct.pack("<III", 1, 2, 0) + string(name)
                 + struct.pack("<IiiIIii", 0, x, y, 2, 2, px, py))


def ase(frames, size=(2, 2), depth=32):
    """@p frames: ``[(duration ms, [chunk])]``."""
    body = b""
    for duration, chunks in frames:
        data = b"".join(chunks)
        body += struct.pack("<IHHH2xI", len(data) + 16, 0xF1FA, len(chunks), duration, len(chunks)) + data
    header = struct.pack("<IHHHHHI10xB", 128 + len(body), 0xA5E0, len(frames), *size, depth, 3, 0)
    return header.ljust(128, b"\0") + body


class ImportTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.dir = self.temp.name
        self.assets = os.path.join(self.dir, "assets")

    def write(self, name, data):
        path = os.path.join(self.dir, name)
        with open(path, "wb") as f:
            f.write(data)
        return path

    def load(self, relative):
        with open(os.path.join(self.assets, relative), encoding="utf-8") as f:
            return json.load(f)

    def pixel(self, atlas, name, xy=(0, 0)):
        with Image.open(os.path.join(self.assets, "textures", atlas, name + ".png")) as image:
            return image.convert("RGBA").getpixel(xy)

    def files(self, atlas):
        return sorted(os.listdir(os.path.join(self.assets, "textures", atlas)))

    def hero(self):
        return self.write("my_hero.aseprite", ase([
            (100, [layer("body"), layer("hidden", flags=0), cel(0, [RED] * 4), cel(1, [BLUE] * 4),
                   tags(("walk", 0, 2, 2), ("hit back", 1, 2, 1)), pivot_slice("pivot", 0, 1, 1, 1)]),
            (200, [cel(0, [GREEN] * 4)]),
            (100, [linked(0, 0)]),
        ]))

    def test_tags_durations_directions_and_pivot(self):
        aseprite_import.import_files([self.hero()], self.assets)
        # walk is ping-pong (0 1 2 1); the 200 ms frame is two 100 ms frames.
        walk = [self.pixel("my-hero", f"my-hero_color_walk_{i:02}") for i in range(1, 7)]
        self.assertEqual(walk, [RED, GREEN, GREEN, RED, GREEN, GREEN])
        back = [self.pixel("my-hero", f"my-hero_color_hit-back_{i:02}") for i in range(1, 4)]
        self.assertEqual(back, [RED, GREEN, GREEN])
        self.assertEqual(len(self.files("my-hero")), 10)
        self.assertEqual(self.pixel("my-hero", "my-hero_color"), RED)
        self.assertEqual(self.load("textures/my-hero.meta")["pivots"],
                         [{"image": "my-hero", "pivot_px": [1.0, 2.0]}])
        components = {c["class"]: c["fields"] for c in self.load("prefabs/my-hero.prefab")["root"]["components"]}
        animated = components["AnimatedSpriteComponent"]
        self.assertEqual((animated["image"], animated["animation"], animated["frame_rate"]),
                         ("textures/my-hero.atlas#my-hero", "walk", 10.0))
        self.assertEqual(components["SpriteComponent"]["width"], 2.0)

    def test_layers_opacity_offsets_blending_and_normal_map(self):
        grey = (128, 128, 128, 255)
        source = self.write("orb.ase", ase([(100, [
            layer("base"), layer("shade", blend=1), layer("group", kind=1, opacity=0), layer("in", level=1),
            layer("normal", flags=0),
            cel(0, [grey] * 4), cel(1, [grey], size=(1, 1)), cel(3, [RED] * 4), cel(4, [BLUE], size=(1, 1), x=1),
        ])]))
        aseprite_import.import_files([source], self.assets, prefabs=False)
        self.assertEqual(self.files("orb"), ["orb_color.png", "orb_normal.png"])
        self.assertEqual(self.pixel("orb", "orb_color"), (64, 64, 64, 255))  # multiplied
        self.assertEqual(self.pixel("orb", "orb_color", (1, 1)), grey)  # transparent group adds nothing
        self.assertEqual(self.pixel("orb", "orb_normal", (1, 0)), BLUE)
        self.assertEqual(self.pixel("orb", "orb_normal"), (128, 128, 255, 255))  # unpainted: flat
        self.assertFalse(os.path.exists(os.path.join(self.assets, "prefabs")))

    def test_indexed_without_tags(self):
        palette = chunk(0x2019, struct.pack("<III8x", 2, 0, 1) + struct.pack("<HBBBB", 0, 9, 9, 9, 255)
                        + struct.pack("<HBBBB", 0, *RED))
        data = struct.pack("<HhhBHh5xHH", 0, 0, 0, 255, 0, 0, 2, 1) + bytes([1, 0])
        source = self.write("coin.ase", ase([(50, [palette, layer("a"), chunk(0x2005, data)]),
                                             (50, [linked(0, 0)])], size=(2, 1), depth=8))
        aseprite_import.import_files([source], self.assets)
        self.assertEqual(self.pixel("coin", "coin_color_default_02"), RED)
        self.assertEqual(self.pixel("coin", "coin_color_default_02", (1, 0))[3], 0)

    def test_several_files_share_an_atlas(self):
        still = self.write("normal.ase", ase([(100, [layer("a"), cel(0, [GREEN] * 4)])]))
        aseprite_import.import_files([self.hero(), still], self.assets, name="actors")
        self.assertIn("normal-sprite_color.png", self.files("actors"))
        components = self.load("prefabs/normal-sprite.prefab")["root"]["components"]
        # A still image is a plain sprite: an animated one would draw nothing.
        self.assertEqual([c["class"] for c in components], ["PoseComponent", "SpriteComponent"])
        self.assertEqual(components[1]["fields"]["image"], "textures/actors.atlas#normal-sprite")

    def test_reimport_and_refusal(self):
        source = self.hero()
        aseprite_import.import_files([source], self.assets)
        info = self.load("textures/my-hero.info")
        info["description"] = "edited"
        aseprite_import.write_json(os.path.join(self.assets, "textures/my-hero.info"), info)
        self.write("my_hero.aseprite", ase([(100, [layer("body"), cel(0, [BLUE] * 4)])]))
        aseprite_import.import_files([source], self.assets)
        self.assertEqual(self.files("my-hero"), ["my-hero_color.png"])  # stale frames removed
        self.assertEqual(self.load("textures/my-hero.info")["description"], "edited")

        aseprite_import.write_json(os.path.join(self.assets, "prefabs/other.meta"), {})
        other = self.write("other.ase", ase([(100, [layer("a"), cel(0, [RED] * 4)])]))
        with self.assertRaises(aseprite_import.ImportError_):
            aseprite_import.import_files([other], self.assets)
        self.assertFalse(os.path.exists(os.path.join(self.assets, "textures/other")))

    def request(self, source, **request):
        """Runs the importer the way the asset pipeline does."""
        report = os.path.join(self.dir, "report.json")
        path = self.write("request.json", json.dumps({
            "sources": [source], "name": "actors", "options": {}, "base_dir": self.dir, "assets": self.assets,
            "report": report, **request}).encode())
        code = aseprite_import.main(["--request", path])
        if code:
            return code, None
        with open(report, encoding="utf-8") as f:
            return code, [os.path.basename(p) for p in json.load(f)["inputs"]]

    def test_request(self):
        hero, still = self.hero(), self.write("orb.ase", ase([(100, [layer("a"), cel(0, [RED] * 4)])]))
        code, inputs = self.request(hero, sources=[hero, still], options={"no_prefab": True})
        self.assertEqual((code, inputs), (0, ["my_hero.aseprite", "orb.ase"]))
        self.assertIn("orb_color.png", self.files("actors"))
        self.assertFalse(os.path.exists(os.path.join(self.assets, "prefabs")))
        for options in ({"force": True}, {"name": "x"}, {"no_prefab": {}}, {"no_prefab": ["--assets=x"]}, {"a b": 1}):
            self.assertEqual(self.request(hero, options=options)[0], 1, options)
        for options in ({"unknown": 1}, {"no_pref": True}):  # refused by the importer's own parser
            with self.assertRaises(SystemExit), contextlib.redirect_stderr(io.StringIO()):
                self.request(hero, options=options)

    def test_a_missing_module_has_its_own_exit_code(self):
        self.write("PIL.py", b"raise ImportError('no PIL')")
        script = os.path.join(os.path.dirname(os.path.abspath(__file__)), "aseprite_import.py")
        done = subprocess.run([sys.executable, script, "--request", "none"], capture_output=True, text=True,
                              env={**os.environ, "PYTHONPATH": self.dir}, check=False)
        self.assertEqual(done.returncode, 3)
        self.assertIn("pip install Pillow", done.stderr)

    def test_bad_input(self):
        for data in (b"nonsense", ase([(100, [layer("a")])])[:140]):
            with self.assertRaises(aseprite_import.ImportError_):
                aseprite_import.import_files([self.write("bad.ase", data)], self.assets)
        self.assertEqual(aseprite_import.main([os.path.join(self.dir, "no.ase"), "--assets", self.assets]), 1)

    @unittest.skipUnless(os.environ.get("GENIE_ASSET_PROCESSOR"), "GENIE_ASSET_PROCESSOR not set")
    def test_output_bakes(self):
        aseprite_import.import_files([self.hero()], self.assets)
        resources = os.path.join(self.dir, "resources")
        subprocess.run([os.environ["GENIE_ASSET_PROCESSOR"], f"--assets_dir={self.assets}",
                        f"--output_dir={resources}"], check=True)
        for baked in ("textures/my-hero.atlas", "prefabs/my-hero.prefab"):
            self.assertTrue(os.path.exists(os.path.join(resources, baked)), baked)

    @unittest.skipUnless(os.environ.get("GENIE_ASSET_PROCESSOR"), "GENIE_ASSET_PROCESSOR not set")
    def test_import_section(self):
        """The asset pipeline imports by itself (spec/65_import_pipeline)."""
        self.hero()
        resources = os.path.join(self.dir, "resources")

        def bake(*flags):
            done = subprocess.run([os.environ["GENIE_ASSET_PROCESSOR"], f"--assets_dir={self.assets}",
                                   f"--output_dir={resources}", f"--python={sys.executable}", *flags],
                                  capture_output=True, text=True, check=False)
            return done.returncode, done.stdout + done.stderr

        aseprite_import.write_json(os.path.join(self.assets, "textures/hero.meta"), {
            "import": {"importer": "aseprite", "sources": ["../../my_hero.aseprite"], "options": {"no_prefab": False}}})
        self.assertEqual(bake("--imports=check")[0], 1)
        code, output = bake()
        self.assertEqual(code, 0, output)
        self.assertIn("1 of 1 imports run", output)
        for baked in ("textures/hero.atlas", "prefabs/my-hero.prefab"):
            self.assertTrue(os.path.exists(os.path.join(resources, baked)), baked)
        self.assertEqual(self.load("textures/hero.meta")["import"]["importer"], "aseprite")
        self.assertEqual(bake("--imports=check")[0], 0)

        # A pivot added in the editor survives new art, which moves the ground pivot.
        meta = self.load("textures/hero.meta")
        meta["pivots"].append({"image": "my-hero", "name": "fist", "pivot_px": [1.0, 1.0]})
        aseprite_import.write_json(os.path.join(self.assets, "textures/hero.meta"), meta)
        self.write("my_hero.aseprite", ase([(100, [layer("body"), cel(0, [BLUE] * 4),
                                                   pivot_slice("pivot", 0, 0, 1, 1)])]))
        code, output = bake()
        self.assertEqual(code, 0, output)
        self.assertEqual(self.files("hero"), ["my-hero_color.png"])  # frames of the old art are gone
        self.assertEqual(self.load("textures/hero.meta")["pivots"],
                         [{"image": "my-hero", "pivot_px": [1.0, 1.0]},
                          {"image": "my-hero", "name": "fist", "pivot_px": [1.0, 1.0]}])



if __name__ == "__main__":
    unittest.main()
