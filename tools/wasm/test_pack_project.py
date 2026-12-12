#!/usr/bin/env python3
# MIT License (c) 2026 Binary Dice Games
"""Tests of pack_project.py."""
import json
import os
import struct
import tempfile
import unittest

import pack_project


def write(path, data):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "wb") as out:
        out.write(data)


def unpack(path):
    with open(path, "rb") as source:
        blob = source.read()
    assert blob[:8] == pack_project.MAGIC
    (length,) = struct.unpack("<I", blob[8:12])
    offset = 12 + length
    files = {}
    for entry in json.loads(blob[12:offset])["files"]:
        files[entry["path"]] = blob[offset:offset + entry["size"]]
        offset += entry["size"]
    assert offset == len(blob)
    return files


class PackProject(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.project = os.path.join(self.tmp.name, "game")

    def test_packs_every_file_with_its_relative_path(self):
        expected = {
            "genie.project": b"{}",
            "packages/core.package": bytes(range(256)),
            "resources/empty": b"",
        }
        for name, data in expected.items():
            write(os.path.join(self.project, name), data)
        output = os.path.join(self.tmp.name, "out", "demo.data")
        self.assertEqual(pack_project.pack(self.project, output), 3)
        self.assertEqual(unpack(output), expected)

    def test_rejects_a_directory_without_genie_project(self):
        write(os.path.join(self.project, "other"), b"x")
        with self.assertRaises(ValueError):
            pack_project.pack(self.project, os.path.join(self.tmp.name, "demo.data"))

    def test_rejects_output_inside_the_project(self):
        write(os.path.join(self.project, "genie.project"), b"{}")
        with self.assertRaises(ValueError):
            pack_project.pack(self.project, os.path.join(self.project, "demo.data"))


if __name__ == "__main__":
    unittest.main()
