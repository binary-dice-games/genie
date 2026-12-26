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


def chunk_ids(prefab_child):
    """Decodes a TilemapComponent's "chunks" back to {(x, y): id}."""
    fields = prefab_child["components"][1]["fields"]
    data = base64.b64decode(fields["chunks"]["$bison"])
    assert data[:2] == b"\x06\x01"
    count, pos, cells = data[2], 3, {}
    for _ in range(count):
        _, tag = struct.unpack_from(">IB", data, pos)
        pos += 5
        assert tag == 9 and data[pos:pos + 2] == b"\x82\x02"  # varint 258
        values = struct.unpack_from(">258i", data, pos + 2)
        pos += 2 + 258 * 4
        for i, tile in enumerate(values[2:]):
            if tile:
                cells[(values[0] * 16 + i % 16, values[1] * 16 + i // 16)] = tile
    assert pos == len(data)
    return cells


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
