#!/usr/bin/env python3
# MIT License (c) 2026 Binary Dice Games
"""Import Tiled (https://www.mapeditor.org/) maps and tilesets into genie
asset sources (docs/importing.md).

    python tools/import/tmx_import.py Dungeon1.tmx --assets path/to/project/assets

A ``.tmx`` map produces, with ``<name>`` defaulting to the file name:

    textures/<name>/*.png          tile images (``<sheet>_color.png``, frames)
    textures/<name>.meta/.info     texture_atlas toolchain
    tilesets/<name>.tileset.json   one tileset holding every Tiled tileset
    tilesets/<name>.meta/.info     tileset_definition toolchain
    prefabs/<name>.prefab          one TilemapComponent child per tile layer
    prefabs/<name>.meta/.info      prefab toolchain

Corner Wang sets become terrains and transitions, tile probabilities become
weights, and every tileset image becomes a stamp (drag over it in the Tiles
panel to paint part of it, as in Tiled).

A ``.tsx`` tileset produces everything but the prefab. Several maps share one
tileset and make a prefab each. ``--view side`` stands the maps up as the ground
of a side-scroller. Needs Pillow.
"""

import argparse
import base64
import gzip
import itertools
import json
import math
import os
import re
import struct
import sys
import xml.etree.ElementTree as ET
import zlib

import import_request

try:
    from PIL import Image
except ImportError as error:
    if __name__ != "__main__":
        raise
    import_request.missing_module(error, "Pillow")

FLIP_H, FLIP_V, FLIP_D, ROTATE_HEX = 0x80000000, 0x40000000, 0x20000000, 0x10000000
GID_MASK = 0x0FFFFFFF
CHUNK = 16  # genie's kTileChunkSize
ANIM = "anim"
# genie's tile_face values, and the packed block of a whole cell
# (block_shape.hpp): the shape "cube", solid or not.
FLOOR, SOUTH, WEST, EAST, BLOCK = 0, 1, 2, 4, 9
CUBE_SOLID, CUBE_GHOST = 16, 16 | 3 << 13
IMPORT_TAG = "imported:tiled"


class ImportError_(Exception):
    """A malformed or unsupported input."""


def warn(message):
    print(f"warning: {message}", file=sys.stderr)


def sanitize(name):
    """A name safe in atlas source files: ``_`` separates the channel token
    and ``@``/``,`` are reserved for slices."""
    return re.sub(r"[^A-Za-z0-9-]+", "-", name).strip("-") or "tiles"


def unique(name, used):
    candidate, n = name, 1
    while candidate.lower() in used:
        n += 1
        candidate = f"{name}-{n}"
    used.add(candidate.lower())
    return candidate


# ── Tiled parsing ────────────────────────────────────────────────────────────

def parse_xml(path):
    import_request.note_input(path)
    try:
        return ET.parse(path).getroot()
    except (OSError, ET.ParseError) as e:
        raise ImportError_(f"{path}: {e}") from e


def parse_properties(element):
    """``<properties>`` of @element as ``{name: (genie type, value)}``."""
    out = {}
    for p in element.findall("properties/property"):
        kind = p.get("type", "string")
        text = p.get("value", p.text or "")
        if kind == "bool":
            out[p.get("name")] = ("bool", text == "true")
        elif kind in ("int", "object"):
            out[p.get("name")] = ("int", int(text))
        elif kind == "float":
            out[p.get("name")] = ("float", float(text))
        elif kind == "class":
            warn(f"class property '{p.get('name')}' skipped")
        else:
            out[p.get("name")] = ("string", text)
    return out


def load_image(element, base_dir):
    path = os.path.join(base_dir, element.get("source", ""))
    import_request.note_input(path)
    try:
        image = Image.open(path).convert("RGBA")
    except OSError as e:
        raise ImportError_(f"cannot read tileset image {path}: {e}") from e
    trans = element.get("trans")
    if trans:
        key = tuple(bytes.fromhex(trans.lstrip("#")[-6:]))
        pixels = image.load()
        for y in range(image.height):
            for x in range(image.width):
                if pixels[x, y][:3] == key:
                    pixels[x, y] = (0, 0, 0, 0)
    return image


def parse_color(text):
    """Tiled's ``#RRGGBB`` or ``#AARRGGBB`` as ``[r, g, b, a]``."""
    text = text.lstrip("#")
    alpha, r, g, b = (c / 255 for c in bytes.fromhex(text if len(text) == 8 else "ff" + text))
    return [r, g, b, alpha]


class Tileset:
    """One Tiled tileset: its tile images by local id and per-tile data."""

    def __init__(self, element, base_dir, first_gid):
        if element.get("source"):
            path = os.path.join(base_dir, element.get("source"))
            element, base_dir = parse_xml(path), os.path.dirname(path)
        self.first_gid = first_gid
        self.name = element.get("name", "tiles")
        self.tile_size = (int(element.get("tilewidth")), int(element.get("tileheight")))
        offset = element.find("tileoffset")
        if offset is not None:
            warn(f"tileset '{self.name}': tile offset ignored")
        self.sheet = None  # (image, columns, rows) for grid tilesets
        self.images = {}  # local id -> PIL image
        image = element.find("image")
        if image is not None:
            self._cut_sheet(element, load_image(image, base_dir))
        self.animations = {}  # local id -> [(local id, ms)]
        self.properties = {}  # local id -> {name: (type, value)}
        self.probabilities = {}  # local id -> Tiled "probability"
        for tile in element.findall("tile"):
            local = int(tile.get("id"))
            if tile.get("probability") is not None:
                self.probabilities[local] = float(tile.get("probability"))
            own = tile.find("image")
            if own is not None:
                self.images[local] = load_image(own, base_dir)
            frames = [(int(f.get("tileid")), int(f.get("duration"))) for f in tile.findall("animation/frame")]
            if frames:
                self.animations[local] = frames
            props = parse_properties(tile)
            if tile.find("objectgroup/object") is not None and "collision" not in props:
                props["collision"] = ("string", "Full")  # genie has no per-tile shapes
            if props:
                self.properties[local] = props
        self.terrains = {}  # local id -> [(terrain name, color, probability)] * 4
        for wangset in element.findall("wangsets/wangset"):
            self._read_wangset(wangset)

    def _read_wangset(self, wangset):
        """Corner terrains of a Wang set, in genie's corner order (top-left,
        top-right, bottom-right, bottom-left)."""
        set_name = wangset.get("name", "terrain")
        if wangset.get("type", "corner") == "edge":
            warn(f"edge Wang set '{set_name}' skipped (genie terrains are corner based)")
            return
        colors = []
        for index, color in enumerate(wangset.findall("wangcolor")):
            name = color.get("name") or f"{set_name} {index + 1}"
            colors.append((name, color.get("color", "#808080"), float(color.get("probability", 1))))
        partial = 0
        for wangtile in wangset.findall("wangtile"):
            local = int(wangtile.get("tileid"))
            # Order: top, top-right, right, bottom-right, ..., top-left.
            wang = [int(v) for v in wangtile.get("wangid", "").split(",")]
            if len(wang) != 8:
                raise ImportError_(f"Wang set '{set_name}': unsupported wangid (resave with Tiled 1.5 or newer)")
            corners = [wang[i] for i in (7, 1, 3, 5)]
            if not all(0 < c <= len(colors) for c in corners):
                partial += any(corners)
                continue
            self.terrains.setdefault(local, [colors[c - 1] for c in corners])
        if partial:
            warn(f"Wang set '{set_name}': {partial} tiles with unset corners are not terrain tiles")

    def stamp_cells(self):
        """Local ids of the sheet image's tiles, leaving out blank ones and
        those that only serve as animation frames."""
        if not self.sheet:
            return []
        frames = self.frame_only()
        return [i for i, image in sorted(self.images.items())
                if i not in frames and (i in self.animations or not is_blank(image))]

    def frame_only(self):
        """Local ids that are later frames of an animation and nothing else."""
        used = {local for frames in self.animations.values() for local, _ in frames}
        return used - set(self.animations) - set(self.terrains) - set(self.properties)

    def _cut_sheet(self, element, image):
        tw, th = self.tile_size
        margin, spacing = int(element.get("margin", 0)), int(element.get("spacing", 0))
        columns = int(element.get("columns", 0)) or (image.width - 2 * margin + spacing) // (tw + spacing)
        rows = (image.height - 2 * margin + spacing) // (th + spacing)
        count = min(int(element.get("tilecount", columns * rows)), columns * rows)
        for local in range(count):
            x = margin + (local % columns) * (tw + spacing)
            y = margin + (local // columns) * (th + spacing)
            self.images[local] = image.crop((x, y, x + tw, y + th))
        self.sheet = (columns, math.ceil(count / columns))


def decode_gids(data_element, encoding, compression):
    if encoding is None:
        return [int(t.get("gid", 0)) for t in data_element.findall("tile")]
    text = (data_element.text or "").strip()
    if encoding == "csv":
        return [int(v) for v in text.replace("\n", "").split(",") if v.strip()]
    if encoding != "base64":
        raise ImportError_(f"unsupported layer encoding '{encoding}'")
    raw = base64.b64decode(text)
    if compression == "zlib":
        raw = zlib.decompress(raw)
    elif compression == "gzip":
        raw = gzip.decompress(raw)
    elif compression:
        raise ImportError_(f"unsupported compression '{compression}' (use CSV, zlib or gzip in Tiled)")
    return list(struct.unpack(f"<{len(raw) // 4}I", raw))


def layer_cells(layer):
    """Non-empty cells of a tile layer as ``{(x, y): raw gid}``."""
    data = layer.find("data")
    if data is None:
        return {}
    encoding, compression = data.get("encoding"), data.get("compression")
    blocks = data.findall("chunk")
    if not blocks:
        blocks = [data]
    cells = {}
    for block in blocks:
        node = block if block is not data else layer
        x0, y0 = (int(block.get("x")), int(block.get("y"))) if block is not data else (0, 0)
        width = int(node.get("width"))
        for i, gid in enumerate(decode_gids(block, encoding, compression)):
            if gid & GID_MASK:
                cells[(x0 + i % width, y0 + i // width)] = gid
    return cells


def collect_layers(parent, offset=(0.0, 0.0), opacity=1.0, visible=True, tint=(1.0, 1.0, 1.0, 1.0)):
    """Tile layers in draw order, group layers flattened into them."""
    out = []
    for element in parent:
        if element.tag not in ("layer", "group", "objectgroup", "imagelayer"):
            continue
        name = element.get("name", element.tag)
        if element.tag in ("objectgroup", "imagelayer"):
            warn(f"{element.tag} '{name}' skipped (only tile layers are imported)")
            continue
        o = (offset[0] + float(element.get("offsetx", 0)), offset[1] + float(element.get("offsety", 0)))
        a = opacity * float(element.get("opacity", 1))
        v = visible and element.get("visible", "1") != "0"
        t = tint
        if element.get("tintcolor"):
            r, g, b, alpha = parse_color(element.get("tintcolor"))
            t = (tint[0] * r, tint[1] * g, tint[2] * b, tint[3] * alpha)
        if element.tag == "group":
            out += collect_layers(element, o, a, v, t)
        else:
            out.append({"name": name, "offset": o, "visible": v, "color": [t[0], t[1], t[2], t[3] * a],
                        "cells": layer_cells(element), "properties": parse_properties(element)})
    return out


# ── Building the genie tileset ───────────────────────────────────────────────

def is_blank(image):
    return image.getchannel("A").getextrema()[1] == 0


def flipped(image, flags):
    # Tiled applies the diagonal flip first, then horizontal, then vertical.
    if flags & FLIP_D:
        image = image.transpose(Image.Transpose.TRANSPOSE)
    if flags & FLIP_H:
        image = image.transpose(Image.Transpose.FLIP_LEFT_RIGHT)
    if flags & FLIP_V:
        image = image.transpose(Image.Transpose.FLIP_TOP_BOTTOM)
    return image


def flip_suffix(flags):
    return "".join(c for bit, c in ((FLIP_H, "h"), (FLIP_V, "v"), (FLIP_D, "d")) if flags & bit)


class Builder:
    """Collects atlas images, atlas slices and tile definitions. A tile's id
    is its Tiled gid; flipped variants get ids above every gid."""

    def __init__(self, tilesets, side_view=False):
        self.tilesets = tilesets
        self.side_view = side_view
        self.images = {}  # file stem -> PIL image
        self.slices = []
        self.tiles = {}  # id -> tile definition
        self.schema = {}  # property name -> genie type
        self.gid_ids = {}  # raw gid (with flip bits) -> tile id (0 = empty)
        names = set()
        self.names = [unique(sanitize(t.name), names) for t in tilesets]
        self.next_id = max((t.first_gid + max(t.images, default=0) for t in tilesets), default=0) + 1
        self.terrain_groups = {}  # terrain name -> group record (ids 1..n)
        for tileset in tilesets:
            for local in sorted(tileset.terrains):
                for name, color, _ in tileset.terrains[local]:
                    if name not in self.terrain_groups:
                        self.terrain_groups[name] = {"id": len(self.terrain_groups) + 1, "name": name,
                                                     "kind": "Terrain", "color": parse_color(color)}
        self.stamps = []
        self.hidden = set()  # ids written only if the map uses them
        self.used = set()
        for tileset, name in zip(tilesets, self.names):
            self._add_tileset(tileset, name)
        for tileset, name in zip(tilesets, self.names):
            self._add_stamps(tileset, name)

    def _add_stamps(self, tileset, name):
        """One stamp group per tileset image, laid out as the image is, to
        pick tiles from as in Tiled. A terrain tile keeps its terrain role,
        so the stamp gets a copy of it."""
        cells = [i for i in tileset.stamp_cells() if tileset.first_gid + i in self.tiles]
        if not cells:
            return
        columns = tileset.sheet[0]
        xs, ys = [i % columns for i in cells], [i // columns for i in cells]
        x0, y0 = min(xs), min(ys)
        width, height = max(xs) - x0 + 1, max(ys) - y0 + 1
        group = {"id": len(self.terrain_groups) + len(self.stamps) + 1, "name": name,
                 "kind": "Stamp", "size": [width, height], "anchor": [0, height - 1]}
        layout = [0] * (width * height)
        for local, x, y in zip(cells, xs, ys):
            tile = self.tiles[tileset.first_gid + local]
            if "corners" in tile:
                tile = dict(tile, id=self.next_id)
                del tile["corners"]
                self.tiles[self.next_id] = tile
                self.next_id += 1
            tile["group"] = group["id"]
            tile["stamp_cell"] = [x - x0, y - y0]
            layout[(y - y0) * width + x - x0] = tile["id"]
        group["variants"] = [layout]
        self.stamps.append(group)

    def _set_terrain(self, tile, tileset, local):
        corners = tileset.terrains.get(local)
        if not corners:
            return
        ids = [self.terrain_groups[name]["id"] for name, _, _ in corners]
        tile["corners"] = ids
        if len(set(ids)) == 1:
            tile["group"] = ids[0]
        # As in Tiled: the tile's probability times that of each terrain in it.
        for probability in {name: p for name, _, p in corners}.values():
            tile["weight"] *= probability

    def _add_tileset(self, tileset, name):
        tw, th = tileset.tile_size
        if tileset.sheet:
            # Repacked without margin/spacing so the atlas can slice it.
            columns, rows = tileset.sheet
            sheet = Image.new("RGBA", (columns * tw, rows * th))
            for local, image in tileset.images.items():
                sheet.paste(image, ((local % columns) * tw, (local // columns) * th))
            if all(is_blank(i) for i in tileset.images.values()):
                return
            self.images[f"{name}_color"] = sheet
            self.slices.append({"image": name, "tile_size": [tw, th]})
        for local in sorted(tileset.images):
            frames = tileset.animations.get(local)
            image = tileset.images[local]
            if not frames and is_blank(image):
                continue
            if tileset.sheet:
                columns = tileset.sheet[0]
                piece = f"{name}@{local % columns},{local // columns}"
            else:
                piece = f"{name}-{local}"
                self.images[f"{piece}_color"] = image
            tile = {"id": tileset.first_gid + local, "image": piece, "group": 0,
                    "weight": tileset.probabilities.get(local, 1.0)}
            self._set_terrain(tile, tileset, local)
            if local in tileset.frame_only():
                self.hidden.add(tile["id"])
            if frames:
                tile.update(self._animation(tileset, f"{name}-{local}", frames, 0))
            self._add_properties(tile, tileset.properties.get(local, {}))
            self.tiles[tile["id"]] = tile

    def _animation(self, tileset, base, frames, flags):
        """Writes the frames as atlas animation ``<base>_anim``. genie has one
        frame rate per tile, so longer frames are repeated."""
        step = math.gcd(*(ms for _, ms in frames)) or 100
        sequence = []
        for local, ms in frames:
            if local not in tileset.images:
                raise ImportError_(f"tileset '{tileset.name}': animation frame {local} does not exist")
            sequence += [local] * max(1, ms // step)
        for i, local in enumerate(sequence):
            self.images[f"{base}_color_{ANIM}_{i:02}"] = flipped(tileset.images[local], flags)
        return {"image": f"{base}_{ANIM}_00", "animation": f"{base}_{ANIM}", "frame_rate": 1000 / step}

    def _add_properties(self, tile, props):
        values = {}
        for name, (kind, value) in props.items():
            builtin = {"collision": "key", "occluder": "key", "ambient_occluder": "key", "one_way": "bool",
                       "nav_cost": "float", "ramp_heights": "float_list"}.get(name)
            if self.side_view and name in ("top", "side"):
                continue  # which tiles the block shows there, not data of the game
            if builtin == "bool" and kind == "bool":
                values[name] = value
            elif builtin == "key" and kind == "string":
                values[name] = value
            elif builtin == "float" and kind in ("float", "int"):
                values[name] = float(value)
            elif builtin:
                warn(f"tile property '{name}' has the wrong type for genie's built-in; skipped")
            elif self.schema.setdefault(name, kind) == kind:
                values[name] = value
            else:
                warn(f"tile property '{name}' has conflicting types; one value skipped")
        if values:
            tile["properties"] = values

    def tile_id(self, raw_gid):
        """genie tile id for a map cell's raw gid, creating flipped tiles."""
        self.used.add(raw_gid & GID_MASK)
        if raw_gid in self.gid_ids:
            return self.gid_ids[raw_gid]
        gid, flags = raw_gid & GID_MASK, raw_gid & (FLIP_H | FLIP_V | FLIP_D)
        if raw_gid & ROTATE_HEX:
            warn("120-degree hex rotation ignored")
        owner = next((i for i in range(len(self.tilesets) - 1, -1, -1) if self.tilesets[i].first_gid <= gid), None)
        if owner is None or gid - self.tilesets[owner].first_gid not in self.tilesets[owner].images:
            raise ImportError_(f"map uses gid {gid}, which no tileset provides")
        if gid not in self.tiles:
            result = 0  # fully transparent tile
        elif not flags:
            result = gid
        else:
            tileset, name = self.tilesets[owner], self.names[owner]
            local = gid - tileset.first_gid
            base = f"{name}-{local}-{flip_suffix(flags)}"
            # A mirrored image no longer fits its stamp or terrain corners.
            tile = dict(self.tiles[gid], id=self.next_id, group=0)
            tile.pop("corners", None)
            tile.pop("stamp_cell", None)
            if local in tileset.animations:
                tile.update(self._animation(tileset, base, tileset.animations[local], flags))
            else:
                self.images[f"{base}_color"] = flipped(tileset.images[local], flags)
                tile["image"] = base
            self.tiles[self.next_id] = tile
            result = self.next_id
            self.next_id += 1
        self.gid_ids[raw_gid] = result
        return result

    def owner(self, gid):
        """``(tileset, local id)`` of @p gid without flip bits."""
        tileset = [t for t in self.tilesets if t.first_gid <= gid][-1]
        return tileset, gid - tileset.first_gid

    def tile_property(self, raw_gid, name, default=None):
        tileset, local = self.owner(raw_gid & GID_MASK)
        return tileset.properties.get(local, {}).get(name, (None, default))[1]

    def face_tile(self, raw_gid, name, x, row):
        """The tile a block shows on its ``top`` or ``side``: one of those the
        property of its front names, ``[tileset:]id[,id...]``, picked by cell;
        without the property, the front itself."""
        text = self.tile_property(raw_gid, name)
        if text is None:
            return self.tile_id(raw_gid)
        tileset = self.owner(raw_gid & GID_MASK)[0]
        owner, colon, ids = str(text).rpartition(":")
        if colon:
            tileset = next((t for t in self.tilesets if t.name == owner), None)
            if tileset is None:
                raise ImportError_(f"tile property '{name}': no tileset '{owner}' in the map")
        try:
            choices = [int(i) for i in ids.split(",")]
        except ValueError:
            raise ImportError_(f"tile property '{name}': '{text}' is not [tileset:]id[,id...]") from None
        local = choices[((x * 73856093) ^ (row * 19349663)) // 7 % len(choices)]
        return self.tile_id(tileset.first_gid + local)

    def definition(self, atlas, tile_size):
        defaults = {"bool": False, "int": 0, "float": 0.0, "string": ""}
        return {
            "format": 1,
            "atlas": atlas,
            "grid": {"tile_size": list(tile_size)},
            "properties": [{"name": n, "type": t, "default": defaults[t]} for n, t in sorted(self.schema.items())],
            "groups": list(self.terrain_groups.values()) + self.stamps,
            "tiles": [self.tiles[i] for i in sorted(self.tiles) if i not in self.hidden - self.used],
            "next_tile_id": self.next_id,
            "next_group_id": len(self.terrain_groups) + len(self.stamps) + 1,
        }


# ── Prefab ───────────────────────────────────────────────────────────────────

def int_runs(values):
    """`values` as genie's ``$ints`` text: ``7*3`` stands for 7 7 7."""
    runs = ((value, len(list(run))) for value, run in itertools.groupby(values))
    return " ".join(f"{value}*{count}" if count > 1 else str(value) for value, count in runs)


def encode_chunks(faces):
    """The TilemapComponent ``"chunks"`` field: a list of int arrays
    ``[cx, cy, 256 ids row-major]``, or ``[cx, cy, face, level, 256 ids]`` for
    another face or level than the floor.
    @param faces  ``{(face, level): {(x, y): id}}``."""
    chunks = {}
    for (face, level), cells in faces.items():
        for (x, y), tile in cells.items():
            if not (-32768 <= x <= 32767 and -32768 <= y <= 32767 and -256 <= level <= 255):
                raise ImportError_(f"cell ({x}, {y}) is out of genie's range")
            key = (x // CHUNK, y // CHUNK, face, level)
            values = chunks.setdefault(key, [0] * (CHUNK * CHUNK))
            values[(y % CHUNK) * CHUNK + x % CHUNK] = tile
    return {"$list": [{"$ints": int_runs(list(key if any(key[2:]) else key[:2]) + chunks[key])}
                      for key in sorted(chunks)]}


def whole_property(layer, name, default):
    kind, value = layer["properties"].get(name, ("int", default))
    if kind not in ("int", "float") or value != int(value):
        raise ImportError_(f"layer '{layer['name']}': '{name}' must be a whole number")
    return int(value)


def layer_collides(layer, side_view, thickness):
    """Whether the tiles of @p layer are solid where their tile says so: the
    layer's property ``collision``, else not for a side view's mere pictures."""
    kind, value = layer["properties"].get("collision", (None, None))
    if kind is None:
        return not side_view or whole_property(layer, "thickness", thickness) > 0
    if kind != "bool":
        raise ImportError_(f"layer '{layer['name']}': 'collision' must be a bool")
    return value


def side_faces(layer, height, thickness, builder):
    """The faces of @p layer stood up: its rows are levels, the lowest one 0
    in a map of @p height rows. Every tile is a block, @p thickness cells deep,
    whose front lies in depth row ``depth``, a property of the layer. Planks to
    jump through and ramps have no block, and a thickness of 0 makes pictures."""
    front = whole_property(layer, "depth", 0)
    thickness = whole_property(layer, "thickness", thickness)
    if thickness < 0:
        raise ImportError_(f"layer '{layer['name']}': 'thickness' is below 0")
    cells = {}  # (column, level) -> raw gid
    for (x, y), gid in layer["cells"].items():
        if builder.tile_id(gid):
            cells[(x, height - 1 - y)] = gid
    faces = {}

    def put(face, level, x, row, tile):
        if tile:
            faces.setdefault((face, level), {})[(x, row)] = tile

    def is_block(cell):
        gid = cells.get(cell)
        return gid is not None and thickness > 0 and not builder.tile_property(gid, "one_way") and \
            not str(builder.tile_property(gid, "collision", "None")).startswith("Ramp")

    for (x, level), gid in sorted(cells.items()):
        put(SOUTH, level, x, front, builder.tile_id(gid))
        block = is_block((x, level))
        solid = builder.tile_property(gid, "collision", "None") != "None"
        for row in range(front - thickness + 1, front + 1):
            if block:
                put(BLOCK, level, x, row, CUBE_SOLID if solid else CUBE_GHOST)
                for face, beside in ((WEST, x - 1), (EAST, x + 1)):
                    if not is_block((beside, level)):
                        put(face, level, x, row, builder.face_tile(gid, "side", x, row))
                if not is_block((x, level - 1)):
                    put(FLOOR, level, x, row, builder.face_tile(gid, "side", x, row))
            if not is_block((x, level + 1)) and (block or builder.tile_property(gid, "top") is not None):
                put(FLOOR, level + 1, x, row, builder.face_tile(gid, "top", x, row))
    return faces


def build_prefab(name, tileset_path, layers, builder, height=0, thickness=1):
    children, used = [], set()
    for index, layer in enumerate(layers):
        x, y = (float(v) for v in layer["offset"])
        if builder.side_view:
            faces, position = side_faces(layer, height, thickness, builder), [x, 0.0, -y]
        else:
            cells = {cell: builder.tile_id(gid) for cell, gid in layer["cells"].items()}
            faces, position = {(FLOOR, 0): {c: t for c, t in cells.items() if t}}, [x, y, 0.0]
        key = unique(layer["name"], used)
        tilemap = {"tileset": tileset_path, "color": [float(c) for c in layer["color"]]}
        if not layer_collides(layer, builder.side_view, thickness):
            tilemap["collision"] = False
        if any(faces.values()):
            tilemap["chunks"] = encode_chunks(faces)
        fields = {"name": key, "sibling_order": index}
        if not layer["visible"]:
            fields["visible"] = False
        children.append({
            "key": key,
            "class": "Object",
            "fields": fields,
            "components": [
                {"class": "PoseComponent", "fields": {"position": position}},
                {"class": "TilemapComponent", "fields": tilemap},
            ],
            "children": [],
        })
    return {"genie_prefab": 1, "root": {
        "class": "Object",
        "fields": {"name": name},
        "components": [{"class": "PoseComponent", "fields": {"position": [0.0, 0.0, 0.0]}}],
        "children": children,
    }}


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


def is_imported(assets, name):
    try:
        with open(os.path.join(assets, "textures", name + ".info"), encoding="utf-8") as f:
            return IMPORT_TAG in json.load(f).get("tags", [])
    except (OSError, ValueError):
        return False


class Library:
    """The tilesets of every map, each once. The first map keeps its gids."""

    def __init__(self):
        self.tilesets = []
        self.known = {}  # what identifies a tileset -> Tileset

    def add(self, element, base_dir):
        """@return The tileset of a map's ``<tileset>`` element."""
        if element.get("source"):
            identity = os.path.abspath(os.path.join(base_dir, element.get("source")))
        else:
            copy = ET.fromstring(ET.tostring(element))
            copy.attrib.pop("firstgid", None)
            identity = (os.path.abspath(base_dir), ET.tostring(copy))
        if identity not in self.known:
            free = max((t.first_gid + max(t.images, default=0) + 1 for t in self.tilesets), default=1)
            first = int(element.get("firstgid", 1))
            self.known[identity] = Tileset(element, base_dir, max(first, free))
            self.tilesets.append(self.known[identity])
        return self.known[identity]


def read_map(source, root, library):
    """``(stem, tile size, layers, rows)`` of a ``.tmx``, its gids those of
    @p library."""
    if root.get("orientation", "orthogonal") != "orthogonal":
        raise ImportError_(f"only orthogonal maps are supported, not {root.get('orientation')}")
    base_dir = os.path.dirname(os.path.abspath(source))
    own = sorted(((int(e.get("firstgid")), library.add(e, base_dir)) for e in root.findall("tileset")),
                 key=lambda entry: entry[0])

    def shared(raw):
        gid = raw & GID_MASK
        first, tileset = next(((f, t) for f, t in reversed(own) if f <= gid), (None, None))
        if tileset is None:
            raise ImportError_(f"map uses gid {gid}, which no tileset provides")
        return (raw & ~GID_MASK) | (gid - first + tileset.first_gid)

    layers = collect_layers(root)
    for layer in layers:
        layer["cells"] = {cell: shared(raw) for cell, raw in layer["cells"].items()}
    # An infinite map has no last row: its row 0 is the ground's top.
    rows = 0 if root.get("infinite") == "1" else int(root.get("height", 0))
    return (os.path.splitext(os.path.basename(source))[0], (int(root.get("tilewidth")), int(root.get("tileheight"))),
            layers, rows)


def import_file(source, assets, name=None, force=False, side_view=False, thickness=1):
    """`import_files()` of one file."""
    return import_files([source], assets, name, force, side_view, thickness)


def import_files(sources, assets, name=None, force=False, side_view=False, thickness=1):
    """Imports ``.tmx`` maps, or a ``.tsx`` file, into the @assets source tree.
    @param side_view  Stand the maps up (`side_faces()`).
    @param thickness  Of a side view's layers, in cells.
    @return The paths written, relative to @assets.
    @raises ImportError_ on unsupported input or an existing asset of the
    same name that this tool did not create (unless @force)."""
    name = sanitize(name or os.path.splitext(os.path.basename(sources[0]))[0])
    library, maps = Library(), []
    for source in sources:
        root = parse_xml(source)
        if root.tag == "map":
            maps.append(read_map(source, root, library))
        elif root.tag == "tileset" and len(sources) == 1:
            library.tilesets.append(Tileset(root, os.path.dirname(os.path.abspath(source)), 1))
        else:
            raise ImportError_(f"{source}: not a Tiled map" + (" or tileset" if len(sources) == 1 else ""))
    tilesets = library.tilesets
    tile_size = maps[0][1] if maps else tilesets[0].tile_size
    if any(m[1] != tile_size for m in maps):
        raise ImportError_("maps that share a tileset must have tiles of one size")
    used = set()
    prefab_names = [name] if len(maps) == 1 else [unique(sanitize(m[0]), used) for m in maps]

    outputs = [f"textures/{name}.meta", f"tilesets/{name}.meta"] + [f"prefabs/{p}.meta" for p in prefab_names]
    ours = is_imported(assets, name)
    if not force and not ours:
        existing = [p for p in outputs + [f"textures/{name}"] if os.path.exists(os.path.join(assets, p))]
        if existing:
            raise ImportError_(f"{existing[0]} already exists; pass --name or --force")

    builder = Builder(tilesets, side_view)
    tileset_path = f"tilesets/{name}.tileset"
    # Built before writing: they create the flipped tile images the maps need.
    prefabs = [(own, os.path.basename(source), build_prefab(own, tileset_path, layers, builder, rows, thickness))
               for own, source, (_, _, layers, rows) in zip(prefab_names, sources, maps)]
    if not builder.images:
        raise ImportError_("no tile images to import")

    written = []

    def emit(relative, document):
        write_json(os.path.join(assets, relative), document)
        written.append(relative)

    texture_dir = os.path.join(assets, "textures", name)
    os.makedirs(texture_dir, exist_ok=True)
    if ours:  # drop images of a previous import that are gone now
        for file in os.listdir(texture_dir):
            if file.endswith(".png") and file[:-4] not in builder.images:
                os.remove(os.path.join(texture_dir, file))
    for stem_name, image in sorted(builder.images.items()):
        image.save(os.path.join(texture_dir, stem_name + ".png"))
        written.append(f"textures/{name}/{stem_name}.png")

    emit(f"textures/{name}.meta", {"toolchain": "texture_atlas", "sources": [{"role": "images", "path": name}],
                                   "output_name": name, "filter": "nearest", "padding": 2,
                                   "slices": builder.slices})
    emit(f"tilesets/{name}.tileset.json", builder.definition(f"textures/{name}.atlas", tile_size))
    emit(f"tilesets/{name}.meta", {"toolchain": "tileset_definition",
                                   "sources": [{"role": "definition", "path": f"{name}.tileset.json"}]})
    source_name = ", ".join(os.path.basename(s) for s in sources)
    write_info(os.path.join(assets, f"textures/{name}.info"), f"Tile images imported from {source_name}.", "atlas")
    write_info(os.path.join(assets, f"tilesets/{name}.info"), f"Tileset imported from {source_name}.", "tileset")
    written += [f"textures/{name}.info", f"tilesets/{name}.info"]
    for own, file_name, prefab in prefabs:
        emit(f"prefabs/{own}.prefab", prefab)
        emit(f"prefabs/{own}.meta", {"toolchain": "prefab",
                                     "sources": [{"role": "prefab", "path": f"{own}.prefab"}]})
        write_info(os.path.join(assets, f"prefabs/{own}.info"),
                   f"Tilemap imported from {file_name}: one child per Tiled layer.", "prefab")
        written.append(f"prefabs/{own}.info")
    return written


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if len(argv) == 2 and argv[0] == "--request":
        return import_request.run(argv[1], main)
    parser = argparse.ArgumentParser(allow_abbrev=False, description="Import a Tiled .tmx map or .tsx tileset into genie assets.")
    parser.add_argument("input", nargs="+", help=".tmx maps, or one .tsx file")
    parser.add_argument("--assets", required=True, help="the project's assets/ directory")
    parser.add_argument("--name", help="asset name (default: the input file name)")
    parser.add_argument("--view", choices=("top", "side"), default="top",
                        help="the maps lie on the floor (default), or stand as the ground of a side-scroller")
    parser.add_argument("--thickness", type=int, default=1,
                        help="with --view side: how many cells deep the blocks of a layer are (default 1), "
                             "unless the layer has a property of that name")
    parser.add_argument("--force", action="store_true", help="overwrite assets this tool did not create")
    args = parser.parse_args(argv)
    try:
        written = import_files(args.input, args.assets, args.name, args.force, args.view == "side", args.thickness)
    except (ImportError_, ValueError, OSError) as e:
        print(f"error: {e}", file=sys.stderr)
        return 1
    images = sum(1 for p in written if p.endswith(".png"))
    print(f"wrote {images} images and:")
    for path in written:
        if not path.endswith(".png"):
            print(f"  {path}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
