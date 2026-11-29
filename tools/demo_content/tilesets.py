"""Writes the demo project's tilesets (spec/29_tilemaps/DESIGN.md section
5.2) into projects/demo/assets/tilesets/, each with a "copy" meta:

- terrain.tileset  -- the terrain atlas: grass, dirt, sand and animated
  water, with the grass<->dirt/sand/water corner transitions the art pack
  already has (edge-grass-<b>-NN, bit TL=1, TR=2, BR=4, BL=8 marks <b>).
- village.tileset  -- the tiles atlas: a 4x4 house stamp (sliced by the
  atlas toolchain), rock and bush stamps, an oversized pine.
- ramps.tileset    -- side-view ground blocks and ramps (collision Full,
  RampLeft, RampRight with ramp_heights).
- iso.tileset      -- 64x32 isometric grass/sand with every transition.
- hex.tileset      -- 32x28 pointy-top hex grass/water with every transition.

Deterministic; run from the repository root: python3 tools/demo_content/tilesets.py
The house layout is read from the baked tiles atlas (bake it first).
"""

import json
import os

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", ".."))
ASSETS = os.path.join(REPO, "projects", "demo", "assets")
RESOURCES = os.path.join(REPO, "projects", "demo", "resources")


class Tileset:
    def __init__(self, atlas, grid):
        self.data = {"format": 1, "atlas": atlas, "grid": grid, "properties": [], "groups": [], "tiles": []}
        self.next_tile = 1

    def group(self, gid, name, kind="Terrain", color=(1, 1, 1, 1), **extra):
        g = {"id": gid, "name": name, "kind": kind, "color": list(color)}
        g.update(extra)
        self.data["groups"].append(g)
        return g

    def tile(self, image, **fields):
        t = {"id": self.next_tile, "image": image}
        t.update(fields)
        self.data["tiles"].append(t)
        self.next_tile += 1
        return t["id"]

    def transitions(self, image_pattern, a, b, n):
        for bits in range(1, (1 << n) - 1):
            self.tile(image_pattern.format(bits=bits), corners=[b if (bits >> i) & 1 else a for i in range(n)])

    def write(self, name):
        self.data["next_tile_id"] = self.next_tile
        self.data["next_group_id"] = max([g["id"] for g in self.data["groups"]] + [0]) + 1
        path = os.path.join(ASSETS, "tilesets", name + ".tileset")
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w") as f:
            json.dump(self.data, f, indent=2)
            f.write("\n")
        with open(os.path.join(ASSETS, "tilesets", name + ".meta"), "w") as f:
            json.dump({"toolchain": "copy", "sources": [{"role": "file", "path": name + ".tileset"}]}, f)
            f.write("\n")
        print(f"wrote {os.path.relpath(path, REPO)}")


def terrain():
    ts = Tileset("textures/terrain.atlas", {"orientation": "Orthogonal", "tile_size": [32, 32]})
    ts.data["properties"] = [{"name": "footstep", "type": "string", "default": "grass"}]
    ts.group(1, "grass", color=(0.35, 0.7, 0.3, 1))
    ts.group(2, "dirt", color=(0.6, 0.42, 0.25, 1), properties={"footstep": "dirt", "nav_cost": 0.6})
    ts.group(3, "sand", color=(0.9, 0.82, 0.55, 1), properties={"footstep": "sand", "nav_cost": 1.5})
    ts.group(4, "water", color=(0.25, 0.45, 0.9, 1), properties={"footstep": "splash", "collision": "Full"})
    ts.tile("tile-grass", group=1)
    ts.tile("tile-grass-1", group=1, weight=0.6)
    ts.tile("tile-dirt", group=2)
    ts.tile("tile-dirt-1", group=2, weight=0.6)
    ts.tile("tile-sand", group=3)
    ts.tile("tile-water_flow_01", group=4, animation="tile-water_flow", frame_rate=6)
    for gid, name in ((2, "dirt"), (3, "sand"), (4, "water")):
        ts.transitions("edge-grass-" + name + "-{bits:02d}", 1, gid, 4)
    ts.write("terrain")


def village():
    ts = Tileset("textures/tiles.atlas", {"orientation": "Orthogonal", "tile_size": [32, 32]})
    with open(os.path.join(RESOURCES, "textures", "tiles.atlas")) as f:
        pieces = {img["name"] for img in json.load(f)["images"] if img.get("slice")}
    layout = [0] * 16
    house_tiles = []
    for row in range(4):
        for col in range(4):
            name = f"house@{col},{row}"
            if name not in pieces:
                continue  # a transparent roof corner the toolchain skipped
            props = {"collision": "Full"} if row >= 2 else {}
            tid = ts.tile(name, group=1, stamp_cell=[col, row], properties=props)
            layout[row * 4 + col] = tid
            house_tiles.append(tid)
    ts.group(1, "house", kind="Stamp", color=(0.8, 0.3, 0.25, 1), size=[4, 4], anchor=[1, 3], variants=[layout])
    rock = ts.tile("rock", group=2, stamp_cell=[0, 0])
    ts.group(2, "rock", kind="Stamp", color=(0.55, 0.55, 0.6, 1), variants=[[rock]],
             properties={"collision": "Full"})
    bush = ts.tile("bush", group=3, stamp_cell=[0, 0])
    ts.group(3, "bush", kind="Stamp", color=(0.3, 0.6, 0.3, 1), variants=[[bush]])
    pine = ts.tile("tall-pine", group=4, stamp_cell=[0, 0], properties={"collision": "Full"})
    ts.group(4, "pine", kind="Stamp", color=(0.2, 0.5, 0.3, 1), variants=[[pine]])
    ts.write("village")


def ramps():
    ts = Tileset("textures/tiles.atlas", {"orientation": "Orthogonal", "tile_size": [32, 32]})
    ts.group(1, "ground", color=(0.55, 0.4, 0.25, 1), properties={"collision": "Full"})
    ts.tile("ground", group=1)
    ts.tile("ground-deep", group=1, weight=0)  # exact painting only
    ts.tile("ramp-right", properties={"collision": "RampRight"})
    ts.tile("ramp-left", properties={"collision": "RampLeft"})
    ts.tile("ramp-right-low", properties={"collision": "RampRight", "ramp_heights": [0.0, 0.5]})
    ts.tile("ramp-right-high", properties={"collision": "RampRight", "ramp_heights": [0.5, 1.0]})
    ts.tile("ramp-left-low", properties={"collision": "RampLeft", "ramp_heights": [0.0, 0.5]})
    ts.tile("ramp-left-high", properties={"collision": "RampLeft", "ramp_heights": [0.5, 1.0]})
    ts.write("ramps")


def iso():
    ts = Tileset("textures/tiles.atlas", {"orientation": "Isometric", "tile_size": [64, 32]})
    ts.group(1, "grass", color=(0.35, 0.7, 0.3, 1))
    ts.group(2, "sand", color=(0.9, 0.82, 0.55, 1))
    ts.tile("iso-grass-sand-00", group=1)
    ts.tile("iso-grass-sand-15", group=2)
    ts.transitions("iso-grass-sand-{bits:02d}", 1, 2, 4)
    ts.write("iso")


def hexes():
    ts = Tileset("textures/tiles.atlas",
                 {"orientation": "Hexagonal", "tile_size": [32, 28], "hex_side": 14, "stagger_axis": "Y"})
    ts.group(1, "grass", color=(0.35, 0.7, 0.3, 1))
    ts.group(2, "water", color=(0.25, 0.45, 0.9, 1), properties={"collision": "Full"})
    ts.tile("hex-grass-water-00", group=1)
    ts.tile("hex-grass-water-63", group=2)
    ts.transitions("hex-grass-water-{bits:02d}", 1, 2, 6)
    ts.write("hex")


if __name__ == "__main__":
    terrain()
    village()
    ramps()
    iso()
    hexes()
