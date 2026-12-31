#!/usr/bin/env python3
# MIT License (c) 2026 Binary Dice Games
"""Tests of sheet_import.py on small generated sheets.

With GENIE_ASSET_PROCESSOR set to the genie_asset_processor binary, the
imported sources are also baked.
"""

import json
import os
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

try:
    import sheet_import
    from PIL import Image
except ImportError as e:  # pragma: no cover
    print(f"skipped: {e}")
    sys.exit(77)

RED, GREEN, BLUE, CLEAR = (255, 0, 0, 255), (0, 255, 0, 255), (0, 0, 255, 255), (0, 0, 0, 0)


class ImportTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.dir = self.temp.name
        self.assets = os.path.join(self.dir, "assets")

    def sheet(self, name, *rows):
        """Rows of 2 x 3 frames, each of one color."""
        image = Image.new("RGBA", (2 * max(map(len, rows)), 3 * len(rows)), CLEAR)
        for y, row in enumerate(rows):
            for x, color in enumerate(row):
                image.paste(color, (2 * x, 3 * y, 2 * x + 2, 3 * y + 3))
        path = os.path.join(self.dir, name)
        image.save(path)
        return path

    def load(self, relative):
        with open(os.path.join(self.assets, relative), encoding="utf-8") as f:
            return json.load(f)

    def files(self, atlas):
        return sorted(os.listdir(os.path.join(self.assets, "textures", atlas)))

    def pixel(self, atlas, name):
        with Image.open(os.path.join(self.assets, "textures", atlas, name + ".png")) as image:
            self.assertEqual(image.size, (2, 3))
            return image.getpixel((1, 2))

    def test_each_file_is_an_animation(self):
        run = self.sheet("Run fast.png", [RED, GREEN, CLEAR])
        jump = self.sheet("Jump.png", [BLUE])
        sheet_import.import_files([run, jump], self.assets, (2, 3), name="hero", frame_rate=20, pivot=(1, 3))
        self.assertEqual(self.files("hero"), ["hero_color.png", "hero_color_jump_01.png",
                                              "hero_color_run-fast_01.png", "hero_color_run-fast_02.png"])
        self.assertEqual(self.pixel("hero", "hero_color_run-fast_02"), GREEN)
        self.assertEqual(self.load("textures/hero.meta")["pivots"], [{"image": "hero", "pivot_px": [1.0, 3.0]}])
        fields = {c["class"]: c["fields"] for c in self.load("prefabs/hero.prefab")["root"]["components"]}
        animated = fields["AnimatedSpriteComponent"]
        self.assertEqual((animated["image"], animated["animation"], animated["frame_rate"]),
                         ("textures/hero.atlas#hero", "run-fast", 20.0))
        self.assertEqual((fields["SpriteComponent"]["width"], fields["SpriteComponent"]["height"]), (2.0, 3.0))

    def test_each_row_is_an_animation(self):
        grid = self.sheet("all.png", [RED, GREEN], [BLUE, CLEAR])
        sheet_import.import_files([grid], self.assets, (2, 3), animations=["walk", "hit"])
        self.assertEqual(self.files("all"), ["all_color.png", "all_color_hit_01.png", "all_color_walk_01.png",
                                             "all_color_walk_02.png"])
        # One name: the rows are one animation, read like text.
        sheet_import.import_files([grid], self.assets, (2, 3), animations=["walk"])
        self.assertEqual([self.pixel("all", f"all_color_walk_{i:02}") for i in (1, 2, 3)], [RED, GREEN, BLUE])
        self.assertEqual(len(self.files("all")), 4)

    def test_sprites_share_an_atlas(self):
        a, b, c = self.sheet("a.png", [RED]), self.sheet("b.png", [GREEN]), self.sheet("c.png", [BLUE])
        sheet_import.import_files([a, b, c], self.assets, (2, 3), name="gems",
                                  animations=["ruby/idle", "ruby/spin", "normal/idle"])
        self.assertTrue(os.path.exists(os.path.join(self.assets, "prefabs/normal-sprite.prefab")))
        self.assertIn("a.png, b.png", self.load("prefabs/ruby.info")["description"])
        self.assertEqual(self.pixel("gems", "ruby_color_spin_01"), GREEN)

    def test_unusable_input(self):
        good, odd = self.sheet("good.png", [RED, GREEN]), os.path.join(self.dir, "odd.png")
        Image.new("RGBA", (5, 3), RED).save(odd)
        for sources, options in (([odd], {}), ([good], {"animations": ["a", "b"]}), ([good], {"frame_rate": 0}),
                                 ([self.sheet("blank.png", [CLEAR])], {}), ([os.path.join(self.dir, "no.png")], {})):
            with self.assertRaises(sheet_import.ImportError_):
                sheet_import.import_files(sources, self.assets, (2, 3), **options)
        self.assertFalse(os.path.exists(self.assets))

    def section(self):
        self.sheet("Idle.png", [RED, GREEN])
        os.makedirs(os.path.join(self.assets, "textures"))
        with open(os.path.join(self.assets, "textures/hero.meta"), "w", encoding="utf-8") as f:
            json.dump({"import": {"importer": "sheet", "sources": ["../../Idle.png"], "options": {
                "frame": [2, 3], "animations": ["idle"], "frame_rate": 8, "pivot": [1, 3]}}}, f)

    @unittest.skipUnless(os.environ.get("GENIE_ASSET_PROCESSOR"), "GENIE_ASSET_PROCESSOR not set")
    def test_import_section_bakes(self):
        self.section()
        resources = os.path.join(self.dir, "resources")
        subprocess.run([os.environ["GENIE_ASSET_PROCESSOR"], f"--assets_dir={self.assets}",
                        f"--output_dir={resources}", f"--python={sys.executable}"], check=True)
        for baked in ("textures/hero.atlas", "prefabs/hero.prefab"):
            self.assertTrue(os.path.exists(os.path.join(resources, baked)), baked)


if __name__ == "__main__":
    unittest.main()
