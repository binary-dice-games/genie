#!/usr/bin/env python3
# MIT License (c) 2026 Binary Dice Games
"""Import Aseprite (https://github.com/aseprite/aseprite) sprites and their
animations into genie asset sources (docs/importing.md).

    python tools/import/aseprite_import.py hero.aseprite --assets path/to/project/assets

The ``.aseprite``/``.ase`` files are read directly; Aseprite does not have to
be installed. Every file becomes one sprite of the atlas ``<name>`` (default:
the first file name):

    textures/<name>/*.png          frames (``<sprite>_color_<tag>_NN``)
    textures/<name>.meta/.info     texture_atlas toolchain
    prefabs/<sprite>.prefab        object that plays the sprite's first tag
    prefabs/<sprite>.meta/.info    prefab toolchain

Tags become animations, a ``normal`` layer or group becomes the normal map and
a slice pivot becomes the image pivot. Needs Pillow.
"""

import argparse
import json
import math
import os
import re
import struct
import sys
import zlib

import import_request

try:
    from PIL import Image, ImageChops
except ImportError as error:
    if __name__ != "__main__":
        raise
    import_request.missing_module(error, "Pillow")

IMPORT_TAG = "imported:aseprite"
MIN_FRAME_MS = 10  # shortest atlas frame; keeps repeat counts bounded
CHANNEL_WORDS = ("color", "albedo", "normal", "depth")

LAYER_VISIBLE, LAYER_BACKGROUND, LAYER_REFERENCE = 1, 8, 64
LAYER_GROUP, LAYER_TILEMAP = 1, 2

BLEND_MODES = {
    0: None,
    1: ImageChops.multiply,
    2: ImageChops.screen,
    3: ImageChops.overlay,
    4: ImageChops.darker,
    5: ImageChops.lighter,
    8: ImageChops.hard_light,
    9: ImageChops.soft_light,
    10: ImageChops.difference,
    16: ImageChops.add,
    17: ImageChops.subtract,
}


class ImportError_(Exception):
    """A malformed or unsupported input."""


def warn(message):
    print(f"warning: {message}", file=sys.stderr)


def sanitize(name, fallback="sprite"):
    """A name safe in atlas source files: ``_`` separates the channel token
    and ``@``/``,`` are reserved for slices."""
    return re.sub(r"[^A-Za-z0-9-]+", "-", name).strip("-") or fallback


def unique(name, used):
    candidate, n = name, 1
    while candidate.lower() in used:
        n += 1
        candidate = f"{name}-{n}"
    used.add(candidate.lower())
    return candidate


# ── Aseprite parsing ─────────────────────────────────────────────────────────

class Reader:
    """Little-endian cursor over a byte string."""

    def __init__(self, data):
        self.data, self.pos = data, 0

    def take(self, count):
        if count < 0 or self.pos + count > len(self.data):
            raise ImportError_("truncated Aseprite file")
        out = self.data[self.pos:self.pos + count]
        self.pos += count
        return out

    def unpack(self, layout):
        return struct.unpack("<" + layout, self.take(struct.calcsize("<" + layout)))

    def string(self):
        return self.take(self.unpack("H")[0]).decode("utf-8", "replace")

    def rest(self):
        return self.take(len(self.data) - self.pos)


class Sprite:
    """One parsed ``.aseprite`` file.

    @c layers are bottom first, @c frames is ``[(duration ms, {layer index:
    cel})]``, @c tags is ``[(name, from, to, direction)]`` and @c pivot is
    ``(x, y)`` in canvas pixels or None.
    """

    def __init__(self, data):
        reader = Reader(data)
        _, magic, frame_count, width, height, depth, flags = reader.unpack("IHHHHHI")
        if magic != 0xA5E0:
            raise ImportError_("not an Aseprite file")
        if depth not in (8, 16, 32):
            raise ImportError_(f"unsupported color depth {depth}")
        reader.take(10)
        self.transparent_index = reader.unpack("B")[0]
        reader.pos = 128
        self.size = (width, height)
        self.depth = depth
        self.group_opacity = bool(flags & 2)
        self.layer_opacity = bool(flags & 1)
        self.layers, self.frames, self.tags = [], [], []
        self.palette = [(0, 0, 0, 255)] * 256
        self.tilesets = {}  # id -> (tile width, tile height, [pixel bytes])
        self.pivot = None
        has_new_palette = False
        slices = []

        for _ in range(frame_count):
            start = reader.pos
            size, magic, old_count, duration, _, new_count = reader.unpack("IHHH2sI")
            if magic != 0xF1FA:
                raise ImportError_("bad frame header")
            cels = {}
            for _ in range(new_count or old_count):
                chunk_size, kind = reader.unpack("IH")
                chunk = Reader(reader.take(chunk_size - 6))
                if kind == 0x2004:
                    self._read_layer(chunk)
                elif kind == 0x2005:
                    self._read_cel(chunk, cels)
                elif kind == 0x2018:
                    self._read_tags(chunk)
                elif kind == 0x2019:
                    self._read_palette(chunk)
                    has_new_palette = True
                elif kind in (0x0004, 0x0011) and not has_new_palette:
                    self._read_old_palette(chunk, 63 if kind == 0x0011 else 255)
                elif kind == 0x2022:
                    slices.append(self._read_slice(chunk))
                elif kind == 0x2023:
                    self._read_tileset(chunk)
            self.frames.append((duration, cels))
            reader.pos = start + size
        if not self.frames or not width or not height:
            raise ImportError_("the sprite is empty")

        pivots = [(name, pivot) for name, pivot in slices if pivot is not None]
        if pivots:
            named = [p for name, p in pivots if name.lower() == "pivot"]
            self.pivot = named[0] if named else pivots[0][1]

    def _read_layer(self, chunk):
        flags, kind, level, _, _, blend, opacity = chunk.unpack("HHHHHHB")
        chunk.take(3)
        layer = {"flags": flags, "type": kind, "level": level, "blend": blend,
                 "opacity": opacity if self.layer_opacity else 255, "name": chunk.string()}
        if kind == LAYER_TILEMAP:
            layer["tileset"] = chunk.unpack("I")[0]
        if kind == LAYER_GROUP and not self.group_opacity:
            layer["opacity"], layer["blend"] = 255, 0
        self.layers.append(layer)

    def _read_cel(self, chunk, cels):
        layer, x, y, opacity, kind, z = chunk.unpack("HhhBHh")
        chunk.take(5)
        cel = {"x": x, "y": y, "opacity": opacity, "z": z}
        if kind == 1:  # linked to an earlier frame's cel
            source = chunk.unpack("H")[0]
            if source >= len(self.frames) or layer not in self.frames[source][1]:
                raise ImportError_("linked cel points at a missing cel")
            # The linked cel keeps this chunk's z-index only.
            cel = dict(self.frames[source][1][layer], z=z)
        elif kind in (0, 2):
            width, height = chunk.unpack("HH")
            pixels = chunk.rest() if kind == 0 else zlib.decompress(chunk.rest())
            cel.update(size=(width, height), pixels=pixels)
        elif kind == 3:
            width, height, bits, id_mask, x_mask, y_mask, d_mask = chunk.unpack("HHHIIII")
            chunk.take(10)
            if bits != 32:
                raise ImportError_(f"unsupported tilemap with {bits} bits per tile")
            raw = zlib.decompress(chunk.rest())
            cel.update(size=(width, height), masks=(id_mask, x_mask, y_mask, d_mask),
                       tiles=list(struct.unpack(f"<{len(raw) // 4}I", raw)))
        else:
            raise ImportError_(f"unsupported cel type {kind}")
        cels[layer] = cel

    def _read_tags(self, chunk):
        count = chunk.unpack("H")[0]
        chunk.take(8)
        for _ in range(count):
            first, last, direction = chunk.unpack("HHB")
            chunk.take(12)
            self.tags.append((chunk.string(), first, last, direction))

    def _read_palette(self, chunk):
        _, first, last = chunk.unpack("III")
        chunk.take(8)
        for index in range(first, last + 1):
            flags, r, g, b, a = chunk.unpack("HBBBB")
            if flags & 1:
                chunk.string()
            if index < 256:
                self.palette[index] = (r, g, b, a)

    def _read_old_palette(self, chunk, maximum):
        index = 0
        for _ in range(chunk.unpack("H")[0]):
            skip, count = chunk.unpack("BB")
            index += skip
            for _ in range(count or 256):
                rgb = chunk.unpack("BBB")
                if index < 256:
                    self.palette[index] = tuple(c * 255 // maximum for c in rgb) + (255,)
                index += 1

    def _read_slice(self, chunk):
        keys, flags, _ = chunk.unpack("III")
        name = chunk.string()
        pivot = None
        for key in range(keys):
            _, x, y, _, _ = chunk.unpack("IiiII")
            if flags & 1:
                chunk.take(16)
            if flags & 2:
                px, py = chunk.unpack("ii")
                if key == 0:
                    pivot = (x + px, y + py)
        return name, pivot

    def _read_tileset(self, chunk):
        ident, flags, count, width, height, _ = chunk.unpack("IIIHHh")
        chunk.take(14)
        chunk.string()
        if flags & 1:
            chunk.take(8)
        if not flags & 2:
            raise ImportError_("tilemap layers with external tilesets are not supported")
        raw = zlib.decompress(chunk.take(chunk.unpack("I")[0]))
        stride = width * height * self.depth // 8
        self.tilesets[ident] = (width, height, [raw[i * stride:(i + 1) * stride] for i in range(count)])

    # ── Rendering ────────────────────────────────────────────────────────────

    def decode(self, size, pixels, background):
        """Pixel bytes in the file's color depth as an RGBA image."""
        width, height = size
        if len(pixels) < width * height * self.depth // 8:
            raise ImportError_("cel has too few pixels")
        pixels = pixels[:width * height * self.depth // 8]
        if self.depth == 32:
            return Image.frombytes("RGBA", size, pixels)
        if self.depth == 16:
            return Image.frombytes("LA", size, pixels).convert("RGBA")
        colors = [bytes(c) for c in self.palette]
        if not background:
            colors[self.transparent_index] = bytes(4)
        return Image.frombytes("RGBA", size, b"".join(colors[i] for i in pixels))

    def cel_image(self, layer, cel):
        background = bool(layer["flags"] & LAYER_BACKGROUND)
        if "pixels" in cel:
            return self.decode(cel["size"], cel["pixels"], background)
        if layer.get("tileset") not in self.tilesets:
            raise ImportError_(f"layer '{layer['name']}': missing tileset")
        tw, th, tiles = self.tilesets[layer["tileset"]]
        columns, rows = cel["size"]
        id_mask, x_mask, y_mask, d_mask = cel["masks"]
        out = Image.new("RGBA", (columns * tw, rows * th))
        cache = {}
        for i, value in enumerate(cel["tiles"][:columns * rows]):
            ident = value & id_mask
            if not 0 < ident < len(tiles):  # tile 0 is the empty tile
                continue
            if value not in cache:
                tile = self.decode((tw, th), tiles[ident], False)
                for mask, transform in ((d_mask, Image.Transpose.TRANSPOSE),
                                        (x_mask, Image.Transpose.FLIP_LEFT_RIGHT),
                                        (y_mask, Image.Transpose.FLIP_TOP_BOTTOM)):
                    if value & mask:
                        tile = tile.transpose(transform)
                cache[value] = tile
            out.paste(cache[value], ((i % columns) * tw, (i // columns) * th))
        return out

    def split_layers(self):
        """Visible image layers as ``(color, normal)`` lists of
        ``(layer index, opacity 0..1, blend mode)``. Layers named ``normal``,
        or inside a group of that name, form the normal map; their visibility
        is ignored so it can stay hidden while painting."""
        color, normal, stack = [], [], []  # stack: (visible, normal, opacity)
        for index, layer in enumerate(self.layers):
            del stack[layer["level"]:]
            visible, is_normal, opacity = stack[-1] if stack else (True, False, 1.0)
            if layer["name"].strip().lower() == "normal":
                is_normal, visible = True, True
            else:
                visible = visible and bool(layer["flags"] & LAYER_VISIBLE)
            visible = visible and not layer["flags"] & LAYER_REFERENCE
            opacity *= layer["opacity"] / 255
            if layer["type"] == LAYER_GROUP:
                if layer["blend"]:
                    warn(f"group '{layer['name']}': blend mode ignored")
                stack.append((visible, is_normal, opacity))
            elif visible:
                blend = layer["blend"]
                if blend not in BLEND_MODES:
                    warn(f"layer '{layer['name']}': unsupported blend mode, drawn as Normal")
                    blend = 0
                (normal if is_normal else color).append((index, opacity, blend))
        return color, normal

    def render(self, frame, layers):
        """Composites @p layers of @p frame onto a canvas-sized RGBA image."""
        cels = self.frames[frame][1]
        # Aseprite's cel z-index: order by (layer + z), then z.
        order = sorted((item for item in layers if item[0] in cels),
                       key=lambda item: (item[0] + cels[item[0]]["z"], cels[item[0]]["z"]))
        canvas = Image.new("RGBA", self.size)
        for index, opacity, blend in order:
            cel = cels[index]
            image = self.cel_image(self.layers[index], cel)
            alpha = opacity * cel["opacity"] / 255
            if alpha < 1:
                image.putalpha(image.getchannel("A").point(lambda a: round(a * alpha)))
            placed = Image.new("RGBA", self.size)
            placed.paste(image, (cel["x"], cel["y"]))
            if BLEND_MODES[blend]:
                # Blend only where the backdrop covers, then composite over it.
                mixed = BLEND_MODES[blend](canvas.convert("RGB"), placed.convert("RGB"))
                mixed = Image.composite(mixed, placed.convert("RGB"), canvas.getchannel("A")).convert("RGBA")
                mixed.putalpha(placed.getchannel("A"))
                placed = mixed
            canvas.alpha_composite(placed)
        return canvas


def load_sprite(path):
    import_request.note_input(path)
    try:
        with open(path, "rb") as f:
            return Sprite(f.read())
    except (ImportError_, OSError, zlib.error, struct.error) as e:
        raise ImportError_(f"{path}: {e}") from e


# ── Animations ───────────────────────────────────────────────────────────────

def animations(sprite):
    """``{animation name: [source frame]}`` in tag order. A sprite without
    tags gets ``default`` if it has several frames, else nothing."""
    count = len(sprite.frames)
    if not sprite.tags:
        return {"default": list(range(count))} if count > 1 else {}
    out, used, tagged = {}, set(), set()
    for tag, first, last, direction in sprite.tags:
        frames = list(range(first, min(last, count - 1) + 1))
        if not frames:
            warn(f"tag '{tag}' has no frames; skipped")
            continue
        tagged.update(frames)
        if direction in (1, 3):  # reverse, ping-pong reverse
            frames.reverse()
        if direction in (2, 3):  # ping-pong: back without repeating the ends
            frames += frames[-2:0:-1]
        out[unique(sanitize(tag, "anim"), used)] = frames
    if len(tagged) < count:
        warn(f"{count - len(tagged)} frame(s) outside every tag are not imported")
    return out


def frame_step(sprite, sequences):
    """Milliseconds per atlas frame: genie has one frame rate per animated
    mesh, so every animation of the sprite shares this step."""
    durations = [sprite.frames[i][0] for frames in sequences.values() for i in frames]
    step = math.gcd(*durations) if durations else 100
    if step < MIN_FRAME_MS:
        warn(f"frame durations are rounded to {MIN_FRAME_MS} ms steps")
        step = MIN_FRAME_MS
    return step


def convert(sprite, base):
    """@return ``(images {file stem: image}, sequences, step ms)``."""
    color, normal = sprite.split_layers()
    if not color:
        raise ImportError_(f"'{base}' has no visible layers")
    sequences = animations(sprite)
    step = frame_step(sprite, sequences)
    still = next(iter(sequences.values()))[0] if sequences else 0
    images = {}
    for channel, layers in (("color", color), ("normal", normal)):
        if not layers:
            continue
        rendered = {}

        def frame(index):
            if index not in rendered:
                image = sprite.render(index, layers)
                if channel == "normal":  # unpainted pixels face the camera
                    flat = Image.new("RGBA", sprite.size, (128, 128, 255, 255))
                    flat.alpha_composite(image)
                    image = flat
                rendered[index] = image
            return rendered[index]

        images[f"{base}_{channel}"] = frame(still)
        for name, frames in sequences.items():
            number = 0
            for index in frames:
                for _ in range(max(1, round(sprite.frames[index][0] / step))):
                    number += 1
                    images[f"{base}_{channel}_{name}_{number:02}"] = frame(index)
    return images, sequences, step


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


def is_imported(assets, relative):
    try:
        with open(os.path.join(assets, relative + ".info"), encoding="utf-8") as f:
            return IMPORT_TAG in json.load(f).get("tags", [])
    except (OSError, ValueError):
        return False


def build_prefab(base, atlas, size, sequences, step):
    """An object that plays the first of @p sequences; without any, a plain
    sprite, since genie draws an animated one only while it has an animation."""
    image = f"{atlas}#{base}"
    components = [
        {"class": "PoseComponent", "fields": {"position": [0.0, 0.0, 0.0]}},
        {"class": "SpriteComponent", "fields": {"image": image, "width": float(size[0]), "height": float(size[1]),
                                              "pivot_source": "Image"}},
    ]
    if sequences:
        components.append({"class": "AnimatedSpriteComponent", "fields": {
            "image": image, "animation": next(iter(sequences)),
            "frame_rate": 1000 / step, "loop": True, "playing": True}})
    return {"genie_prefab": 1, "root": {"class": "Object", "fields": {"name": base},
                                        "components": components, "children": []}}


def import_files(sources, assets, name=None, prefabs=True, force=False):
    """Imports ``.aseprite`` files into one atlas of the @p assets source tree.
    @return The paths written, relative to @p assets.
    @raises ImportError_ on unsupported input or an existing asset of the
    same name that this tool did not create (unless @p force)."""
    stems = [os.path.splitext(os.path.basename(s))[0] for s in sources]
    name = sanitize(name or stems[0])
    used, images, pivots, sprites = set(), {}, [], []
    for source, stem in zip(sources, stems):
        base = sanitize(stem)
        if base.lower() in CHANNEL_WORDS:  # would be read as the channel token
            base += "-sprite"
        base = unique(base, used)
        sprite = load_sprite(source)
        own, sequences, step = convert(sprite, base)
        images.update(own)
        if sprite.pivot is not None:
            pivots.append({"image": base, "pivot_px": [float(v) for v in sprite.pivot]})
        sprites.append((base, os.path.basename(source), sprite.size, sequences, step))

    # Refuse before writing anything.
    targets = [("textures", name)] + ([("prefabs", s[0]) for s in sprites] if prefabs else [])
    if not force:
        for folder, asset in targets:
            relative = f"{folder}/{asset}"
            if is_imported(assets, relative):
                continue
            for existing in (relative + ".meta", relative if folder == "textures" else relative + ".prefab"):
                if os.path.exists(os.path.join(assets, existing)):
                    raise ImportError_(f"{existing} already exists; pass --name or --force")

    written = []

    def emit(relative, document):
        write_json(os.path.join(assets, relative), document)
        written.append(relative)

    texture_dir = os.path.join(assets, "textures", name)
    ours = is_imported(assets, f"textures/{name}")
    os.makedirs(texture_dir, exist_ok=True)
    if ours:  # drop images of a previous import that are gone now
        for file in os.listdir(texture_dir):
            if file.endswith(".png") and file[:-4] not in images:
                os.remove(os.path.join(texture_dir, file))
    for stem, image in sorted(images.items()):
        image.save(os.path.join(texture_dir, stem + ".png"))
        written.append(f"textures/{name}/{stem}.png")

    meta = {"toolchain": "texture_atlas", "sources": [{"role": "images", "path": name}],
            "output_name": name, "filter": "nearest", "padding": 2}
    if pivots:
        meta["pivots"] = pivots
    emit(f"textures/{name}.meta", meta)
    file_names = ", ".join(s[1] for s in sprites)
    write_info(os.path.join(assets, f"textures/{name}.info"), f"Sprites imported from {file_names}.", "atlas")
    written.append(f"textures/{name}.info")

    if prefabs:
        for base, file_name, size, sequences, step in sprites:
            emit(f"prefabs/{base}.prefab", build_prefab(base, f"textures/{name}.atlas", size, sequences, step))
            emit(f"prefabs/{base}.meta", {"toolchain": "prefab",
                                          "sources": [{"role": "prefab", "path": f"{base}.prefab"}]})
            listed = ", ".join(sequences) or "none"
            write_info(os.path.join(assets, f"prefabs/{base}.info"),
                       f"Sprite imported from {file_name}. Animations: {listed}; "
                       f"{1000 / step:g} frames per second.", "prefab")
            written.append(f"prefabs/{base}.info")
    return written


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if len(argv) == 2 and argv[0] == "--request":
        return import_request.run(argv[1], main)
    parser = argparse.ArgumentParser(allow_abbrev=False, description="Import Aseprite sprites and animations into genie assets.")
    parser.add_argument("inputs", nargs="+", help=".aseprite or .ase files")
    parser.add_argument("--assets", required=True, help="the project's assets/ directory")
    parser.add_argument("--name", help="atlas name (default: the first file name)")
    parser.add_argument("--no-prefab", action="store_true", help="write the atlas only")
    parser.add_argument("--force", action="store_true", help="overwrite assets this tool did not create")
    args = parser.parse_args(argv)
    try:
        written = import_files(args.inputs, args.assets, args.name, not args.no_prefab, args.force)
    except (ImportError_, ValueError, OSError) as e:
        print(f"error: {e}", file=sys.stderr)
        return 1
    frames = sum(1 for p in written if p.endswith(".png"))
    print(f"wrote {frames} images and:")
    for path in written:
        if not path.endswith(".png"):
            print(f"  {path}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
