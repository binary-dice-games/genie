#!/usr/bin/env python3
# MIT License (c) 2026 Binary Dice Games
"""Tests of build_site.py."""
import json
import os
import tempfile
import unittest

import build_site


def write(path, text):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8") as out:
        out.write(text)


def read(path):
    with open(path, encoding="utf-8") as source:
        return source.read()


class BuildSite(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = self.tmp.name

    def path(self, *parts):
        return os.path.join(self.root, *parts)

    def test_finds_every_example_with_a_manifest(self):
        for name in ("examples/chess", "examples/arcade", "projects/other"):
            write(self.path(name, "genie.project"), "{}")
        write(self.path("examples/shared/README.md"), "")
        found = [os.path.basename(p) for p in build_site.find_projects(self.root)]
        self.assertEqual(found, ["arcade", "chess"])

    def test_describes_a_project_from_its_manifest(self):
        write(self.path("examples/chess/genie.project"),
              json.dumps({"name": "Chess", "info": {"description": "A board game"}}))
        self.assertEqual(build_site.describe(self.path("examples/chess"), self.root),
                         {"id": "chess", "name": "Chess", "description": "A board game", "source": "examples/chess"})

    def test_assembles_player_games_and_list(self):
        for name in build_site.PLAYER_FILES:
            write(self.path("player", name), "<head></head>")
        games = [{"id": "chess", "name": "Chess & <more>", "description": "", "source": "examples/chess"}]
        write(self.path("games/games.json"), json.dumps(games))
        write(self.path("games/chess.data"), "chess data")
        build_site.build_site(self.path("player"), self.path("games"), self.path("site"))
        self.assertEqual(read(self.path("site/games/chess.data")), "chess data")
        self.assertIn('name="genie-games"', read(self.path("site/genie.html")))
        index = read(self.path("site/index.html"))
        self.assertIn('href="genie.html?package=games/chess.data"', index)
        self.assertIn("Chess &amp; &lt;more&gt;", index)

    def test_a_missing_data_file_is_an_error(self):
        for name in build_site.PLAYER_FILES:
            write(self.path("player", name), "")
        write(self.path("games/games.json"),
              json.dumps([{"id": "chess", "name": "Chess", "description": "", "source": "examples/chess"}]))
        with self.assertRaises(FileNotFoundError):
            build_site.build_site(self.path("player"), self.path("games"), self.path("site"))


if __name__ == "__main__":
    unittest.main()
