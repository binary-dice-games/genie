# MIT License (c) 2026 Binary Dice Games
"""What the sprite importers share: names that are safe in an atlas, and the
atlas and prefab files of a set of animated sprites."""

import json
import os
import re
import sys

CHANNEL_WORDS = ("color", "albedo", "normal", "depth")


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


def write_json(path, document):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        json.dump(document, f, indent=2)
        f.write("\n")


def write_info(path, description, kind, tag):
    """Writes an ``.info`` sidecar; an existing one (maybe edited) is kept."""
    if not os.path.exists(path):
        write_json(path, {"format": 1, "description": description, "tags": [f"kind:{kind}", tag],
                          "authored_by": "human"})


def is_imported(assets, relative, tag):
    try:
        with open(os.path.join(assets, relative + ".info"), encoding="utf-8") as f:
            return tag in json.load(f).get("tags", [])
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


def write_sprites(assets, name, images, pivots, sprites, tag, prefabs=True, force=False):
    """Writes the atlas @p name and a prefab per sprite into the @p assets
    source tree.
    @param images   ``{file stem: PIL image}``: ``<sprite>_color`` and
                    ``<sprite>_color_<animation>_NN``.
    @param pivots   Entries of the atlas's ``"pivots"``.
    @param sprites  ``(sprite, source file name, size, animations, step ms)``.
    @param tag      Marks the files of this importer.
    @return The paths written, relative to @p assets.
    @raises ImportError_ if an asset of the same name exists that this
    importer did not create (unless @p force)."""
    # Refuse before writing anything.
    targets = [("textures", name)] + ([("prefabs", s[0]) for s in sprites] if prefabs else [])
    if not force:
        for folder, asset in targets:
            relative = f"{folder}/{asset}"
            if is_imported(assets, relative, tag):
                continue
            for existing in (relative + ".meta", relative if folder == "textures" else relative + ".prefab"):
                if os.path.exists(os.path.join(assets, existing)):
                    raise ImportError_(f"{existing} already exists; pass --name or --force")

    written = []

    def emit(relative, document):
        write_json(os.path.join(assets, relative), document)
        written.append(relative)

    def info(relative, description, kind):
        write_info(os.path.join(assets, relative), description, kind, tag)
        written.append(relative)

    texture_dir = os.path.join(assets, "textures", name)
    ours = is_imported(assets, f"textures/{name}", tag)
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
    info(f"textures/{name}.info", f"Sprites imported from {', '.join(s[1] for s in sprites)}.", "atlas")

    if prefabs:
        for base, file_name, size, sequences, step in sprites:
            emit(f"prefabs/{base}.prefab", build_prefab(base, f"textures/{name}.atlas", size, sequences, step))
            emit(f"prefabs/{base}.meta", {"toolchain": "prefab",
                                          "sources": [{"role": "prefab", "path": f"{base}.prefab"}]})
            info(f"prefabs/{base}.info", f"Sprite imported from {file_name}. Animations: "
                 f"{', '.join(sequences) or 'none'}; {1000 / step:g} frames per second.", "prefab")
    return written
