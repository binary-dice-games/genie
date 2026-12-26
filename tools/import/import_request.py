# MIT License (c) 2026 Binary Dice Games
"""Runs an importer from a request file, the way genie_asset_processor does for
the ``"import"`` section of a ``.meta`` (spec/65_import_pipeline/DESIGN.md
section 6):

    python tools/import/<importer>.py --request request.json

    {"sources": ["/abs/hero.aseprite"], "name": "hero", "options": {"no_prefab": true},
     "base_dir": "/abs/assets/textures", "assets": "/abs/staging", "report": "/abs/report.json"}

The options become the importer's own command line, so each is declared and
checked in one place. Importers call note_input() for every file they read;
the report lists them, as ``{"inputs": [...]}``.
"""

import json
import os
import sys

EXIT_FAILED = 1
EXIT_MISSING_MODULE = 3
# The pipeline's own, or, like the device, the machine's.
RESERVED_OPTIONS = ("assets", "device", "force", "help", "name", "request")

_inputs = []


class RequestError(Exception):
    """A malformed request."""


def note_input(path):
    """Records that the import depends on file @p path, existing or not."""
    path = os.path.abspath(path)
    if path not in _inputs:
        _inputs.append(path)


def missing_module(error, packages):
    """Ends the program because a Python module is not installed."""
    print(f"error: {error}; run: {sys.executable} -m pip install {packages}", file=sys.stderr)
    sys.exit(EXIT_MISSING_MODULE)


def _text(option, value):
    if isinstance(value, bool) or not isinstance(value, (str, int, float)):
        raise RequestError(f"option \"{option}\": unsupported value {json.dumps(value)}")
    return str(value)


def arguments(request, path_options):
    """The command line of @p request. @p path_options maps each option that
    names a file, relative to ``base_dir``, to the values that do not."""
    out = [os.path.abspath(source) for source in request["sources"]]
    out += [f"--assets={request['assets']}", f"--name={request['name']}"]
    for option, value in request.get("options", {}).items():
        if option in RESERVED_OPTIONS or not option.replace("_", "").isalnum():
            raise RequestError(f"\"{option}\" is not an option of an \"import\" section")
        flag = "--" + option.replace("_", "-")
        if value is False:
            continue
        if value is True:
            out.append(flag)
        elif isinstance(value, list):
            values = [_text(option, v) for v in value]
            for own, text in zip(value, values):
                if isinstance(own, str) and text.startswith("-"):  # would be read as another option
                    raise RequestError(f"option \"{option}\": a value cannot start with \"-\"")
            out += [flag, *values]
        else:
            text = _text(option, value)
            if option in path_options and text not in path_options[option]:
                text = os.path.normpath(os.path.join(request["base_dir"], text))
            out.append(f"{flag}={text}")
    return out


def run(path, main, path_options=None):
    """Runs @p main, an importer's ``main(argv)``, for the request in file
    @p path and writes its report. @return The exit code."""
    _inputs.clear()
    try:
        with open(path, encoding="utf-8") as f:
            request = json.load(f)
        argv = arguments(request, path_options or {})
        report = request["report"]
    except (OSError, ValueError, KeyError, RequestError) as e:
        print(f"error: {e}", file=sys.stderr)
        return EXIT_FAILED
    code = main(argv)
    if code == 0:
        with open(report, "w", encoding="utf-8", newline="\n") as f:
            json.dump({"inputs": _inputs}, f, indent=2)
    return code
