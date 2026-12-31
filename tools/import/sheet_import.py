#!/usr/bin/env python3
# MIT License (c) 2026 Binary Dice Games
"""Import sprite sheets, images with the frames of an animation side by side,
into genie asset sources (docs/importing.md).

    python tools/import/sheet_import.py Idle.png Run.png --frame 32 32 --name hero --assets path/to/project/assets

Every file is one animation, or one file holds an animation in every row:

    textures/<name>/*.png          frames (``<sprite>_color_<animation>_NN``)
    textures/<name>.meta/.info     texture_atlas toolchain
    prefabs/<sprite>.prefab        object that plays the sprite's first animation
    prefabs/<sprite>.meta/.info    prefab toolchain

Needs Pillow.
"""

import argparse
import os
import sys

import import_request
from sprite_assets import CHANNEL_WORDS, ImportError_, sanitize, unique, write_sprites

try:
    from PIL import Image
except ImportError as error:
    if __name__ != "__main__":
        raise
    import_request.missing_module(error, "Pillow")

IMPORT_TAG = "imported:sheet"


def is_blank(image):
    return image.getchannel("A").getextrema()[1] == 0


def cut(path, frame):
    """The rows of frames of the sheet @p path, without the blank frames at
    the end of each row; a row of blank frames alone is empty."""
    import_request.note_input(path)
    try:
        sheet = Image.open(path).convert("RGBA")
    except OSError as e:
        raise ImportError_(f"cannot read {path}: {e}") from e
    width, height = frame
    if sheet.width < width or sheet.height < height or sheet.width % width or sheet.height % height:
        raise ImportError_(f"{path}: {sheet.width} x {sheet.height} pixels are no whole number of "
                           f"{width} x {height} frames")
    rows = []
    for y in range(0, sheet.height, height):
        row = [sheet.crop((x, y, x + width, y + height)) for x in range(0, sheet.width, width)]
        while row and is_blank(row[-1]):
            row.pop()
        rows.append(row)
    return rows


def split_name(text, sprite):
    """``sprite/animation``, or an animation of @p sprite."""
    owner, slash, animation = text.rpartition("/")
    return (sanitize(owner) if slash else sprite), sanitize(animation, "anim")


def import_files(sources, assets, frame, name=None, animations=None, frame_rate=12.0, pivot=None, prefabs=True,
                 force=False):
    """Imports sheets into one atlas of the @p assets source tree.
    @param frame       ``(width, height)`` of a frame in pixels.
    @param animations  One name for each file, or for each row of the one
                       file, ``[sprite/]animation``; default: the file names.
    @param pivot       The image pivot in pixels of the frame; default its
                       middle.
    @return The paths written, relative to @p assets.
    @raises ImportError_ on unusable input or an existing asset of the same
    name that this tool did not create (unless @p force)."""
    if min(frame) < 1:
        raise ImportError_("a frame needs a width and a height")
    if frame_rate <= 0:
        raise ImportError_("the frame rate must be above 0")
    stems = [os.path.splitext(os.path.basename(s))[0] for s in sources]
    name = sanitize(name or stems[0])
    sheets = [cut(source, frame) for source in sources]
    names = list(animations or [stem.lower() for stem in stems])
    if len(names) == len(sources):
        strips = [[image for row in rows for image in row] for rows in sheets]
        files = [os.path.basename(s) for s in sources]
    elif len(sources) == 1 and len(names) == len(sheets[0]):
        strips, files = sheets[0], [os.path.basename(sources[0])] * len(names)
    else:
        rows = f" with {len(sheets[0])} rows" if len(sources) == 1 else ""
        raise ImportError_(f"{len(names)} animation names for {len(sources)} file(s){rows}")

    images, sprites, used = {}, {}, {}
    for text, strip, file in zip(names, strips, files):
        sprite, animation = split_name(text, name)
        if sprite.lower() in CHANNEL_WORDS:  # would be read as the channel token
            sprite += "-sprite"
        if not strip:
            raise ImportError_(f"{file}: '{text}' has no frames")
        animation = unique(animation, used.setdefault(sprite, set()))
        own_files, sequences = sprites.setdefault(sprite, ([], {}))
        if file not in own_files:
            own_files.append(file)
        sequences[animation] = list(range(len(strip)))
        images.setdefault(f"{sprite}_color", strip[0])
        for number, image in enumerate(strip, 1):
            images[f"{sprite}_color_{animation}_{number:02}"] = image
    pivots = [{"image": s, "pivot_px": [float(v) for v in pivot]} for s in sprites] if pivot else []
    listed = [(s, ", ".join(own), frame, sequences, 1000 / frame_rate) for s, (own, sequences) in sprites.items()]
    return write_sprites(assets, name, images, pivots, listed, IMPORT_TAG, prefabs, force)


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if len(argv) == 2 and argv[0] == "--request":
        return import_request.run(argv[1], main)
    parser = argparse.ArgumentParser(allow_abbrev=False, description="Import sprite sheets into genie assets.")
    parser.add_argument("inputs", nargs="+", help="image files")
    parser.add_argument("--assets", required=True, help="the project's assets/ directory")
    parser.add_argument("--name", help="atlas name (default: the first file name)")
    parser.add_argument("--frame", nargs=2, type=int, required=True, metavar=("WIDTH", "HEIGHT"),
                        help="size of a frame in pixels")
    parser.add_argument("--animations", nargs="+", metavar="NAME",
                        help="[sprite/]animation of each file, or of each row of the one file")
    parser.add_argument("--frame-rate", type=float, default=12.0, help="frames a second (default 12)")
    parser.add_argument("--pivot", nargs=2, type=float, metavar=("X", "Y"),
                        help="the point placed at the object's position, in pixels of the frame (default: its middle)")
    parser.add_argument("--no-prefab", action="store_true", help="write the atlas only")
    parser.add_argument("--force", action="store_true", help="overwrite assets this tool did not create")
    args = parser.parse_args(argv)
    try:
        written = import_files(args.inputs, args.assets, tuple(args.frame), args.name, args.animations,
                               args.frame_rate, args.pivot, not args.no_prefab, args.force)
    except (ImportError_, ValueError, OSError) as e:
        print(f"error: {e}", file=sys.stderr)
        return 1
    print(f"wrote {sum(p.endswith('.png') for p in written)} images and:")
    for path in written:
        if not path.endswith(".png"):
            print(f"  {path}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
