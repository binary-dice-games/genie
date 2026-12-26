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

A ``.tsx`` tileset produces everything but the prefab. Needs Pillow.
"""

import argparse
import base64
import gzip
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
                        "cells": layer_cells(element)})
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

    def __init__(self, tilesets):
        self.tilesets = tilesets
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
            builtin = {"collision": "key", "nav_cost": "float", "ramp_heights": "float_list"}.get(name)
            if builtin == "key" and kind == "string":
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

def varint(value):
    out = bytearray()
    while True:
        byte, value = value & 0x7F, value >> 7
        out.append(byte | (0x80 if value else 0))
        if not value:
            return bytes(out)


def encode_chunks(cells):
    """The TilemapComponent ``"chunks"`` field in bison's binary field format
    (bison FORMAT.md): an object whose index keys hold int arrays
    ``[cx, cy, 256 ids row-major]``."""
    chunks = {}
    for (x, y), tile in cells.items():
        if not (-32768 <= x <= 32767 and -32768 <= y <= 32767):
            raise ImportError_(f"cell ({x}, {y}) is out of genie's range")
        key = (x // CHUNK, y // CHUNK)
        values = chunks.setdefault(key, [key[0], key[1]] + [0] * (CHUNK * CHUNK))
        values[2 + (y % CHUNK) * CHUNK + x % CHUNK] = tile
    out = bytearray([6, 1])  # tag: object, present
    out += varint(len(chunks))
    for index, key in enumerate(sorted(chunks)):
        values = chunks[key]
        out += struct.pack(">IB", index, 9) + varint(len(values))  # tag 9: int32 array
        out += struct.pack(f">{len(values)}i", *values)
    return {"$bison": base64.b64encode(bytes(out)).decode("ascii")}


def build_prefab(name, tileset_path, layers, builder):
    children, used = [], set()
    for index, layer in enumerate(layers):
        cells = {}
        for cell, gid in layer["cells"].items():
            tile = builder.tile_id(gid)
            if tile:
                cells[cell] = tile
        key = unique(layer["name"], used)
        tilemap = {"tileset": tileset_path, "color": [float(c) for c in layer["color"]]}
        if cells:
            tilemap["chunks"] = encode_chunks(cells)
        fields = {"name": key, "sibling_order": index}
        if not layer["visible"]:
            fields["visible"] = False
        children.append({
            "key": key,
            "class": "Object",
            "fields": fields,
            "components": [
                {"class": "PoseComponent",
                 "fields": {"position": [float(v) for v in layer["offset"]] + [0.0]}},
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


def import_file(source, assets, name=None, force=False):
    """Imports a ``.tmx`` or ``.tsx`` file into the @assets source tree.
    @return The paths written, relative to @assets.
    @raises ImportError_ on unsupported input or an existing asset of the
    same name that this tool did not create (unless @force)."""
    root = parse_xml(source)
    base_dir = os.path.dirname(os.path.abspath(source))
    stem = os.path.splitext(os.path.basename(source))[0]
    name = sanitize(name or stem)
    layers = None
    if root.tag == "map":
        if root.get("orientation", "orthogonal") != "orthogonal":
            raise ImportError_(f"only orthogonal maps are supported, not {root.get('orientation')}")
        tile_size = (int(root.get("tilewidth")), int(root.get("tileheight")))
        tilesets = [Tileset(e, base_dir, int(e.get("firstgid"))) for e in root.findall("tileset")]
        layers = collect_layers(root)
    elif root.tag == "tileset":
        tilesets = [Tileset(root, base_dir, 1)]
        tile_size = tilesets[0].tile_size
    else:
        raise ImportError_(f"{source}: not a Tiled map or tileset")

    texture_dir = os.path.join(assets, "textures", name)
    outputs = [f"textures/{name}.meta", f"tilesets/{name}.meta"] + ([f"prefabs/{name}.meta"] if layers is not None else [])
    ours = is_imported(assets, name)
    if not force and not ours:
        existing = [p for p in outputs + [f"textures/{name}"] if os.path.exists(os.path.join(assets, p))]
        if existing:
            raise ImportError_(f"{existing[0]} already exists; pass --name or --force")

    builder = Builder(tilesets)
    tileset_path = f"tilesets/{name}.tileset"
    # Built before writing: it creates the flipped tile images the map needs.
    prefab = None if layers is None else build_prefab(name, tileset_path, layers, builder)
    if not builder.images:
        raise ImportError_("no tile images to import")

    written = []

    def emit(relative, document):
        write_json(os.path.join(assets, relative), document)
        written.append(relative)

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
    source_name = os.path.basename(source)
    write_info(os.path.join(assets, f"textures/{name}.info"), f"Tile images imported from {source_name}.", "atlas")
    write_info(os.path.join(assets, f"tilesets/{name}.info"), f"Tileset imported from {source_name}.", "tileset")
    written += [f"textures/{name}.info", f"tilesets/{name}.info"]
    if prefab is not None:
        emit(f"prefabs/{name}.prefab", prefab)
        emit(f"prefabs/{name}.meta", {"toolchain": "prefab",
                                      "sources": [{"role": "prefab", "path": f"{name}.prefab"}]})
        write_info(os.path.join(assets, f"prefabs/{name}.info"),
                   f"Tilemap imported from {source_name}: one child per Tiled layer.", "prefab")
        written.append(f"prefabs/{name}.info")
    return written


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if len(argv) == 2 and argv[0] == "--request":
        return import_request.run(argv[1], main)
    parser = argparse.ArgumentParser(allow_abbrev=False, description="Import a Tiled .tmx map or .tsx tileset into genie assets.")
    parser.add_argument("input", help=".tmx or .tsx file")
    parser.add_argument("--assets", required=True, help="the project's assets/ directory")
    parser.add_argument("--name", help="asset name (default: the input file name)")
    parser.add_argument("--force", action="store_true", help="overwrite assets this tool did not create")
    args = parser.parse_args(argv)
    try:
        written = import_file(args.input, args.assets, args.name, args.force)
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
