#!/usr/bin/env python3
# MIT License (c) 2026 Binary Dice Games
"""Tests of tmx_import.py on small generated Tiled inputs.

With GENIE_ASSET_PROCESSOR set to the genie_asset_processor binary, the
imported sources are also baked.
"""

import base64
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
    import tmx_import
    from PIL import Image
except ImportError as e:  # pragma: no cover
    print(f"skipped: {e}")
    sys.exit(77)

RED, GREEN, BLUE, CLEAR = (255, 0, 0, 255), (0, 255, 0, 255), (0, 0, 255, 255), (0, 0, 0, 0)

# A 2 x 2 sheet with spacing 1: red/green split tile, green, blue, blank.
TSX_BODY = """<image source="sheet_color.png" width="9" height="9"/>
 <tile id="0"><properties><property name="footstep" value="stone"/></properties></tile>
 <tile id="1"><animation><frame tileid="1" duration="300"/><frame tileid="2" duration="150"/></animation></tile>
 <tile id="2"><objectgroup><object id="1" x="0" y="0" width="4" height="4"/></objectgroup></tile>"""
TSX_ATTRS = 'name="my_sheet" tilewidth="4" tileheight="4" spacing="1" tilecount="4" columns="2"'


def chunk_values(prefab_child):
    """The int arrays of a TilemapComponent's "chunks"."""
    for chunk in prefab_child["components"][1]["fields"]["chunks"]["$list"]:
        runs = (run.partition("*") for run in chunk["$ints"].split(" "))
        yield [int(value) for value, _, count in runs for _ in range(int(count or 1))]


def face_ids(prefab_child):
    """A TilemapComponent's "chunks" as {(face, level): {(x, y): id}}."""
    faces = {}
    for values in chunk_values(prefab_child):
        assert len(values) in (258, 260)
        key = tuple(values[2:4]) if len(values) == 260 else (0, 0)
        for i, tile in enumerate(values[-256:]):
            if tile:
                faces.setdefault(key, {})[(values[0] * 16 + i % 16, values[1] * 16 + i // 16)] = tile
    return faces


def chunk_ids(prefab_child):
    """A floor map's "chunks" as {(x, y): id}."""
    faces = face_ids(prefab_child)
    assert set(faces) <= {(0, 0)}
    return faces.get((0, 0), {})


class ImportTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.dir = self.temp.name
        self.assets = os.path.join(self.dir, "assets")
        sheet = Image.new("RGBA", (9, 9), CLEAR)
        sheet.paste(RED, (0, 0, 2, 4))
        sheet.paste(GREEN, (2, 0, 4, 4))
        sheet.paste(GREEN, (5, 0, 9, 4))
        sheet.paste(BLUE, (0, 5, 4, 9))
        sheet.save(os.path.join(self.dir, "sheet_color.png"))

    def write(self, name, text):
        path = os.path.join(self.dir, name)
        with open(path, "w", encoding="utf-8") as f:
            f.write(text)
        return path

    def tmx(self, layers, orientation="orthogonal"):
        return self.write("level.tmx", f"""<map orientation="{orientation}" tilewidth="4" tileheight="4"
 infinite="1"><tileset firstgid="1" {TSX_ATTRS}>{TSX_BODY}</tileset>{layers}</map>""")

    def load(self, relative):
        with open(os.path.join(self.assets, relative), encoding="utf-8") as f:
            return json.load(f)

    def image(self, name):
        return Image.open(os.path.join(self.assets, "textures/level", name + ".png")).convert("RGBA")

    def csv_layer(self, name, gids, x=-16, y=0, extra=""):
        data = gids + [0] * (256 - len(gids))
        return (f'<layer name="{name}" width="16" height="16" {extra}><data encoding="csv">'
                f'<chunk x="{x}" y="{y}" width="16" height="16">{",".join(map(str, data))}</chunk></data></layer>')

    def request(self, source, **request):
        """Runs the importer the way the asset pipeline does."""
        report = os.path.join(self.dir, "report.json")
        path = self.write("request.json", json.dumps({
            "sources": [source], "name": "cave", "options": {}, "base_dir": self.dir, "assets": self.assets,
            "report": report, **request}))
        code = tmx_import.main(["--request", path])
        if code:
            return code, None
        with open(report, encoding="utf-8") as f:
            return code, [os.path.basename(p) for p in json.load(f)["inputs"]]

    def test_request_reports_every_file_read(self):
        self.write("tiles.tsx", f"<tileset {TSX_ATTRS}>{TSX_BODY}</tileset>")
        level = self.write("level.tmx", '<map orientation="orthogonal" tilewidth="4" tileheight="4" infinite="1">'
                           f'<tileset firstgid="1" source="tiles.tsx"/>{self.csv_layer("Floor", [1, 2])}</map>')
        self.assertEqual(self.request(level), (0, ["level.tmx", "tiles.tsx", "sheet_color.png"]))
        self.assertTrue(os.path.exists(os.path.join(self.assets, "prefabs/cave.prefab")))

    def test_images_tileset_and_sidecars(self):
        tmx_import.import_file(self.tmx(self.csv_layer("Floor", [1, 2, 3, 4])), self.assets)
        meta = self.load("textures/level.meta")
        self.assertEqual(meta["toolchain"], "texture_atlas")
        self.assertEqual(meta["slices"], [{"image": "my-sheet", "tile_size": [4, 4]}])
        sheet = self.image("my-sheet_color")
        self.assertEqual(sheet.size, (8, 8))  # spacing removed
        self.assertEqual(sheet.getpixel((4, 0)), GREEN)
        # 300 ms + 150 ms frames: the first one is repeated at 150 ms per frame.
        frames = [self.image(f"my-sheet-1_color_anim_{i:02}").getpixel((0, 0)) for i in range(3)]
        self.assertEqual(frames, [GREEN, GREEN, BLUE])

        tileset = self.load("tilesets/level.tileset.json")
        self.assertEqual(tileset["atlas"], "textures/level.atlas")
        tiles = {t["id"]: t for t in tileset["tiles"]}
        self.assertEqual(sorted(tiles), [1, 2, 3])  # the blank tile is dropped
        self.assertEqual(tileset["groups"][0]["variants"], [[1, 2, 3, 0]])
        self.assertEqual(tiles[1]["image"], "my-sheet@0,0")
        self.assertEqual(tiles[1]["properties"], {"footstep": "stone"})
        self.assertEqual(tiles[2]["animation"], "my-sheet-1_anim")
        self.assertAlmostEqual(tiles[2]["frame_rate"], 1000 / 150)
        self.assertEqual(tiles[3]["properties"], {"collision": "Full"})
        self.assertEqual(self.load("tilesets/level.meta")["toolchain"], "tileset_definition")
        for info in ("textures/level.info", "tilesets/level.info", "prefabs/level.info"):
            self.assertEqual(self.load(info)["format"], 1)

    def test_wang_terrains_probabilities_and_stamps(self):
        wang = """<tile id="1" probability="0.5"/>
 <wangsets><wangset name="ground" type="corner" tile="-1">
  <wangcolor name="grass" color="#00ff00" probability="0.5"/>
  <wangcolor name="water" color="#0000ff"/>
  <wangtile tileid="0" wangid="0,1,0,1,0,1,0,1"/>
  <wangtile tileid="1" wangid="0,2,0,1,0,1,0,1"/>
  <wangtile tileid="2" wangid="0,0,0,1,0,0,0,0"/>
 </wangset></wangsets>"""
        path = self.write("level.tsx", f'<tileset {TSX_ATTRS}><image source="sheet_color.png"/>{wang}</tileset>')
        tmx_import.import_file(path, self.assets)
        tileset = self.load("tilesets/level.tileset.json")
        grass, water, stamp = tileset["groups"]
        self.assertEqual((grass["name"], grass["kind"], water["color"]), ("grass", "Terrain", [0, 0, 1, 1]))
        tiles = {t["id"]: t for t in tileset["tiles"]}
        self.assertEqual((tiles[1]["group"], tiles[1]["corners"], tiles[1]["weight"]), (1, [1, 1, 1, 1], 0.5))
        # Top-right is water: a transition tile; tile 0.5 x grass 0.5 x water 1.
        self.assertEqual((tiles[2]["group"], tiles[2]["corners"], tiles[2]["weight"]), (0, [1, 2, 1, 1], 0.25))
        self.assertNotIn("corners", tiles[3])  # partly unset: not a terrain tile
        # The sheet's three opaque tiles form its stamp; terrain tiles get copies.
        self.assertEqual((stamp["kind"], stamp["size"], stamp["anchor"]), ("Stamp", [2, 2], [0, 1]))
        top_left, top_right, bottom_left, bottom_right = stamp["variants"][0]
        self.assertEqual((bottom_left, bottom_right), (3, 0))
        self.assertNotIn(top_left, (1, 2))
        self.assertEqual(tiles[top_right]["stamp_cell"], [1, 0])
        self.assertEqual(tiles[top_right]["image"], tiles[2]["image"])
        self.assertEqual(tileset["next_group_id"], 4)

    def test_layers_cells_and_flips(self):
        layers = self.csv_layer("Floor", [1, 0x80000001, 4]) + (
            '<group name="g" offsetx="2" opacity="0.5">'
            + self.csv_layer("Floor", [3], x=16, y=-16, extra='visible="0" offsety="3"') + "</group>")
        tmx_import.import_file(self.tmx(layers), self.assets)
        first, second = self.load("prefabs/level.prefab")["root"]["children"]
        flipped_id = chunk_ids(first)[(-15, 0)]
        self.assertEqual(chunk_ids(first), {(-16, 0): 1, (-15, 0): flipped_id})  # blank gid 4 is empty
        self.assertGreater(flipped_id, 4)
        tiles = {t["id"]: t for t in self.load("tilesets/level.tileset.json")["tiles"]}
        self.assertEqual(self.image(tiles[flipped_id]["image"] + "_color").getpixel((0, 0)), GREEN)
        self.assertEqual(second["key"], "Floor-2")
        self.assertFalse(second["fields"]["visible"])
        self.assertEqual(second["components"][0]["fields"]["position"], [2.0, 3.0, 0.0])
        # Upper layers draw in front by sibling order (no pose depth).
        self.assertGreater(second["fields"]["sibling_order"], first["fields"]["sibling_order"])
        self.assertNotIn("depth", second["components"][0]["fields"])
        self.assertEqual(second["components"][1]["fields"]["color"][3], 0.5)
        self.assertEqual(chunk_ids(second), {(16, -16): 3})

    def test_finite_zlib_layer(self):
        data = base64.b64encode(zlib.compress(struct.pack("<4I", 0, 1, 3, 0))).decode()
        layer = (f'<layer name="L" width="2" height="2"><data encoding="base64" compression="zlib">{data}'
                 "</data></layer>")
        tmx_import.import_file(self.tmx(layer), self.assets)
        child = self.load("prefabs/level.prefab")["root"]["children"][0]
        self.assertEqual(chunk_ids(child), {(1, 0): 1, (0, 1): 3})

    def test_tsx_writes_no_prefab(self):
        path = self.write("level.tsx", f"<tileset {TSX_ATTRS}>{TSX_BODY}</tileset>")
        tmx_import.import_file(path, self.assets)
        self.assertTrue(os.path.exists(os.path.join(self.assets, "tilesets/level.tileset.json")))
        self.assertFalse(os.path.exists(os.path.join(self.assets, "prefabs")))

    def test_reimport_keeps_edited_info_and_refuses_foreign_assets(self):
        source = self.tmx(self.csv_layer("Floor", [1]))
        tmx_import.import_file(source, self.assets)
        info = self.load("tilesets/level.info")
        info["description"] = "edited"
        tmx_import.write_json(os.path.join(self.assets, "tilesets/level.info"), info)
        tmx_import.import_file(source, self.assets)
        self.assertEqual(self.load("tilesets/level.info")["description"], "edited")

        tmx_import.write_json(os.path.join(self.assets, "textures/mine.meta"), {})
        with self.assertRaises(tmx_import.ImportError_):
            tmx_import.import_file(source, self.assets, name="mine")
        self.assertEqual(self.load("textures/mine.meta"), {})

    def side_map(self, layers, tiles, name="level.tmx"):
        return self.write(name, f"""<map orientation="orthogonal" tilewidth="4" tileheight="4" width="3" height="2">
 <tileset firstgid="1" name="ground" tilewidth="4" tileheight="4" spacing="1" tilecount="4" columns="2">
  <image source="sheet_color.png" width="9" height="9"/>{tiles}</tileset>{layers}</map>""")

    @staticmethod
    def layer(name, rows, properties="", offset=""):
        data = ",".join(str(v) for row in rows for v in row)
        return (f'<layer name="{name}" width="3" height="2" {offset}><properties>{properties}</properties>'
                f'<data encoding="csv">{data}</data></layer>')

    def test_side_view_stands_the_map_up(self):
        tiles = """<tile id="0"><properties><property name="collision" value="Full"/>
 <property name="top" value="ground:1"/><property name="side" type="int" value="2"/></properties></tile>"""
        path = self.side_map(self.layer("Ground", [[0, 0, 0], [1, 1, 0]], offset='offsetx="8" offsety="4"') +
                             self.layer("Back", [[2, 0, 0], [0, 0, 0]], '<property name="depth" type="int" value="-8"/>'
                                        '<property name="thickness" type="int" value="0"/>'), tiles)
        tmx_import.import_files([path], self.assets, side_view=True, thickness=2)
        ground, back = self.load("prefabs/level.prefab")["root"]["children"]
        self.assertEqual(ground["components"][0]["fields"]["position"], [8.0, 0.0, -4.0])
        both = {(0, 0), (1, 0), (0, -1), (1, -1)}
        self.assertEqual(face_ids(ground), {
            (tmx_import.BLOCK, 0): dict.fromkeys(both, tmx_import.CUBE_SOLID),
            (tmx_import.SOUTH, 0): {(0, 0): 1, (1, 0): 1},
            (tmx_import.WEST, 0): {(0, 0): 3, (0, -1): 3},
            (tmx_import.EAST, 0): {(1, 0): 3, (1, -1): 3},
            (tmx_import.FLOOR, 0): dict.fromkeys(both, 3),
            (tmx_import.FLOOR, 1): dict.fromkeys(both, 2)})
        self.assertEqual(face_ids(back), {(tmx_import.SOUTH, 1): {(0, -8): 2}})  # a picture, no block
        tile = next(t for t in self.load("tilesets/level.tileset.json")["tiles"] if t["id"] == 1)
        self.assertEqual(tile["properties"], {"collision": "Full"})

    def test_a_layer_says_whether_it_is_solid(self):
        none = '<property name="thickness" type="int" value="0"/>'
        solid = '<property name="collision" type="bool" value="%s"/>'
        rows = [[1, 0, 0], [0, 0, 0]]
        path = self.side_map(self.layer("Ground", rows) + self.layer("Picture", rows, none) +
                             self.layer("Flat ground", rows, none + solid % "true") +
                             self.layer("Ghost", rows, solid % "false"), "")

        def collision(side_view):
            tmx_import.import_files([path], self.assets, side_view=side_view)
            maps = self.load("prefabs/level.prefab")["root"]["children"]
            return [m["components"][1]["fields"].get("collision", True) for m in maps]
        self.assertEqual(collision(True), [True, False, True, False])
        self.assertEqual(collision(False), [True, True, True, False])

        path = self.side_map(self.layer("Wrong", rows, '<property name="collision" value="Full"/>'), "")
        with self.assertRaises(tmx_import.ImportError_):
            tmx_import.import_files([path], self.assets, side_view=True)

    def test_side_view_planks_have_a_front_and_a_top(self):
        tiles = """<tile id="0"><properties><property name="collision" value="Full"/><property name="top" value="1"/>
 <property name="one_way" type="bool" value="true"/></properties></tile>"""
        tmx_import.import_files([self.side_map(self.layer("Planks", [[0, 1, 0], [0, 0, 0]]), tiles)], self.assets,
                                side_view=True, thickness=2)
        faces = face_ids(self.load("prefabs/level.prefab")["root"]["children"][0])
        self.assertEqual(faces, {(tmx_import.SOUTH, 1): {(1, 0): 1}, (tmx_import.FLOOR, 2): {(1, 0): 2, (1, -1): 2}})
        tile = next(t for t in self.load("tilesets/level.tileset.json")["tiles"] if t["id"] == 1)
        self.assertEqual(tile["properties"], {"collision": "Full", "one_way": True})

    def test_side_view_refuses_a_tile_that_is_not_there(self):
        for value in ("sky:1", "one"):
            tiles = f'<tile id="0"><properties><property name="top" value="{value}"/></properties></tile>'
            with self.assertRaises(tmx_import.ImportError_):
                tmx_import.import_files([self.side_map(self.layer("G", [[1, 0, 0], [0, 0, 0]]), tiles)], self.assets,
                                        side_view=True)

    def test_several_maps_share_a_tileset(self):
        self.write("other.tsx", """<tileset name="other" tilewidth="4" tileheight="4" spacing="1"
 tilecount="4" columns="2"><image source="sheet_color.png" width="9" height="9"/></tileset>""")
        maps = []
        for name, first, second in (("one", "sheet.tsx", "other.tsx"), ("two", "other.tsx", "sheet.tsx")):
            maps.append(self.write(f"{name}.tmx", f"""<map tilewidth="4" tileheight="4" width="3" height="2">
 <tileset firstgid="1" source="{first}"/><tileset firstgid="5" source="{second}"/>
 {self.layer("G", [[1, 5, 0], [0, 0, 0]])}</map>"""))
        self.write("sheet.tsx", f"<tileset {TSX_ATTRS}>{TSX_BODY}</tileset>")
        tmx_import.import_files(maps, self.assets, name="world")
        one, two = (chunk_ids(self.load(f"prefabs/{m}.prefab")["root"]["children"][0]) for m in ("one", "two"))
        self.assertEqual(one[(0, 0)], two[(1, 0)])
        self.assertEqual(one[(1, 0)], two[(0, 0)])
        self.assertNotEqual(one[(0, 0)], one[(1, 0)])
        self.assertEqual(os.listdir(os.path.join(self.assets, "tilesets")).count("world.tileset.json"), 1)
        self.assertFalse(os.path.exists(os.path.join(self.assets, "prefabs/world.prefab")))

    def test_unsupported_map(self):
        with self.assertRaises(tmx_import.ImportError_):
            tmx_import.import_file(self.tmx("", orientation="staggered"), self.assets)
        self.assertEqual(tmx_import.main([os.path.join(self.dir, "missing.tmx"), "--assets", self.assets]), 1)

    @unittest.skipUnless(os.environ.get("GENIE_ASSET_PROCESSOR"), "GENIE_ASSET_PROCESSOR not set")
    def test_output_bakes(self):
        tmx_import.import_file(self.tmx(self.csv_layer("Floor", [1, 2, 0x40000003])), self.assets)
        resources = os.path.join(self.dir, "resources")
        subprocess.run([os.environ["GENIE_ASSET_PROCESSOR"], f"--assets_dir={self.assets}",
                        f"--output_dir={resources}"], check=True)
        for baked in ("textures/level.atlas", "tilesets/level.tileset", "prefabs/level.prefab"):
            self.assertTrue(os.path.exists(os.path.join(resources, baked)), baked)


if __name__ == "__main__":
    unittest.main()
