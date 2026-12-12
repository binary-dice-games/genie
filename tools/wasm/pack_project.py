#!/usr/bin/env python3
# MIT License (c) 2026 Binary Dice Games
"""Pack a genie project into one data file for the WebAssembly player.

The player (spec/20_webassembly/DESIGN.md, "Player-only build") is built once
and holds no content: its page downloads this file and unpacks it at /project.
Pack a built project (`genie --project=<dir> --build`); packing needs neither
emsdk nor a compiler.

    python3 tools/wasm/pack_project.py projects/demo/build -o build-wasm/app/demo.data
    # then open http://127.0.0.1:8000/genie.html?package=demo.data

Format: the 8 bytes `GENIEDAT`, a little-endian uint32 index length, the index
(UTF-8 JSON, {"files": [{"path": ..., "size": ...}]}), then every file's bytes
in index order. app/wasm/shell.html reads it.
"""
import argparse
import json
import os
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


def pack(project_dir, output):
    """Write `project_dir` to `output`; return the number of files packed.

    Raises ValueError if the directory has no genie.project or `output` is
    inside it.
    """
    project_dir = os.path.abspath(project_dir)
    output = os.path.abspath(output)
    if not os.path.isfile(os.path.join(project_dir, "genie.project")):
        raise ValueError(f"{project_dir} has no genie.project")
    if os.path.normcase(output).startswith(os.path.normcase(project_dir + os.sep)):
        raise ValueError("the output file must be outside the project directory")
    contents = []
    for relative, full in project_files(project_dir):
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
    args = parser.parse_args(argv)
    try:
        count = pack(args.project, args.output)
    except (OSError, ValueError) as error:
        print(f"pack_project: {error}", file=sys.stderr)
        return 1
    print(f"{args.output}: {count} files, {os.path.getsize(args.output)} bytes")
    return 0


if __name__ == "__main__":
    sys.exit(main())
