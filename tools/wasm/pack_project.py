#!/usr/bin/env python3
# MIT License (c) 2026 Binary Dice Games
"""Pack a genie project into one data file for the WebAssembly player.

The player (spec/20_webassembly/DESIGN.md, "Player-only build") is built once
and holds no content: its page downloads this file and unpacks it at /project.
Pack a built project (`genie --project=<dir> --build`); packing needs neither
emsdk nor a compiler.

    python3 tools/wasm/pack_project.py projects/demo/build -o build-wasm/app/demo.data
    # then open http://127.0.0.1:8000/genie.html?package=demo.data

With --on-demand the data file holds only what startup needs (the manifest,
the catalog and the startup package); the other packages are copied to
`<output without .data>.packages/`, which the player downloads from as the game
needs them. Serve that directory beside the data file.

Format: the 8 bytes `GENIEDAT`, a little-endian uint32 index length, the index
(UTF-8 JSON, {"files": [{"path": ..., "size": ...}]}), then every file's bytes
in index order. app/wasm/shell.html reads it.
"""
import argparse
import json
import os
import shutil
import struct
import sys

MAGIC = b"GENIEDAT"


def project_files(project_dir):
    """(path relative to project_dir with '/', absolute path), sorted."""
    found = []
    for root, _, names in os.walk(project_dir):
        for name in names:
            full = os.path.join(root, name)
            found.append((os.path.relpath(full, project_dir).replace(os.sep, "/"), full))
    return sorted(found)


def packages_directory(output):
    """Where --on-demand puts the packages `output` leaves out."""
    return (output[:-len(".data")] if output.endswith(".data") else output) + ".packages"


def on_demand_packages(project_dir):
    """{path in the project: file name} of every package but the startup one."""
    with open(os.path.join(project_dir, "genie.project"), encoding="utf-8") as source:
        directory = json.load(source).get("packages_dir", "packages")
    catalog_file = os.path.join(project_dir, directory, "catalog.json")
    if not os.path.isfile(catalog_file):
        raise ValueError(f"{project_dir} is not a built project (no {directory}/catalog.json)")
    with open(catalog_file, encoding="utf-8") as source:
        catalog = json.load(source)
    return {f"{directory}/{p['file']}": p["file"]
            for p in catalog["packages"] if p["name"] != catalog["startup_package"]}


def pack(project_dir, output, on_demand=False):
    """Write `project_dir` to `output`; return the number of files packed.

    With `on_demand`, the packages other than the startup one go to
    packages_directory(output) instead (and are not counted).

    Raises ValueError if the directory has no genie.project, `output` is
    inside it, or `on_demand` and the project is not a build.
    """
    project_dir = os.path.abspath(project_dir)
    output = os.path.abspath(output)
    if not os.path.isfile(os.path.join(project_dir, "genie.project")):
        raise ValueError(f"{project_dir} has no genie.project")
    if os.path.normcase(output).startswith(os.path.normcase(project_dir + os.sep)):
        raise ValueError("the output file must be outside the project directory")
    separate = on_demand_packages(project_dir) if on_demand else {}
    if on_demand:
        beside = packages_directory(output)
        os.makedirs(beside, exist_ok=True)
        for name in os.listdir(beside):  # packages of an earlier pack
            if name.endswith(".package"):
                os.remove(os.path.join(beside, name))
        for relative, name in separate.items():
            shutil.copyfile(os.path.join(project_dir, relative), os.path.join(beside, name))
    contents = []
    for relative, full in project_files(project_dir):
        if relative in separate:
            continue
        with open(full, "rb") as source:
            contents.append((relative, source.read()))
    index = json.dumps({"files": [{"path": p, "size": len(d)} for p, d in contents]}).encode("utf-8")
    os.makedirs(os.path.dirname(output), exist_ok=True)
    # Written aside and renamed, so a server never sends half a file.
    partial = output + ".partial"
    with open(partial, "wb") as out:
        out.write(MAGIC + struct.pack("<I", len(index)) + index)
        for _, data in contents:
            out.write(data)
    os.replace(partial, output)
    return len(contents)


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("project", help="project directory (holds genie.project)")
    parser.add_argument("-o", "--output", required=True, help="data file to write, e.g. demo.data")
    parser.add_argument("--on-demand", action="store_true",
                        help="leave all but the startup package to be downloaded when needed")
    args = parser.parse_args(argv)
    try:
        count = pack(args.project, args.output, args.on_demand)
    except (OSError, ValueError) as error:
        print(f"pack_project: {error}", file=sys.stderr)
        return 1
    print(f"{args.output}: {count} files, {os.path.getsize(args.output)} bytes")
    return 0


if __name__ == "__main__":
    sys.exit(main())
