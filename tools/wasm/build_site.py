#!/usr/bin/env python3
# MIT License (c) 2026 Binary Dice Games
"""Build the games site: the browser player and every example game.

GitHub Pages serves it (.github/workflows/pages.yml, docs/releases.md). Two
steps, because the first needs a native genie and the second the wasm player:

    python3 tools/wasm/build_site.py games --genie build/app/genie -o games
    python3 tools/wasm/build_site.py site --player build-wasm-release/app --games games -o site

`games` builds and packs (pack_project.py) each folder of examples/ that has a
genie.project, so a new example needs no change here. It writes <id>.data for
each, <id> being the folder's name, and games.json.
`site` puts them beside the player and writes index.html, which lists them:

    index.html              the list; with ?package= it opens the player
    genie.html              the player; without ?package= it opens the list
    genie.js, genie.wasm, coi-serviceworker.js
    games/<id>.data
    games/<id>.jpg          written by tests/wasm/games_test.cjs --screenshots
"""
import argparse
import glob
import html
import json
import os
import shutil
import subprocess
import sys

import pack_project

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
PLAYER_FILES = ("genie.html", "genie.js", "genie.wasm", "coi-serviceworker.js")
SOURCE_URL = "https://github.com/binary-dice-games/genie/tree/main/"
# Added to the player's page: where its "All games" link goes (app/wasm/shell.html),
# and what to do without a game to play.
PLAYER_HEAD = """  <meta name="genie-games" content="./">
  <script>
    if (!new URLSearchParams(location.search).get('package')) location.replace('./');
  </script>
</head>"""


def find_projects(root=ROOT):
    """The project directories of the site, by name."""
    manifests = sorted(glob.glob(os.path.join(root, "examples", "*", "genie.project")))
    return [os.path.dirname(m) for m in manifests]


def describe(project_dir, root=ROOT):
    """The games.json entry of a project, from its manifest."""
    with open(os.path.join(project_dir, "genie.project"), encoding="utf-8") as source:
        manifest = json.load(source)
    game_id = os.path.basename(os.path.normpath(project_dir))
    return {
        "id": game_id,
        "name": manifest.get("name", game_id),
        "description": manifest.get("info", {}).get("description", ""),
        "source": os.path.relpath(project_dir, root).replace(os.sep, "/"),
    }


def build_games(genie, output, projects):
    """Build and pack `projects` into `output`; raises CalledProcessError if a build fails."""
    os.makedirs(output, exist_ok=True)
    games = []
    for project in projects:
        entry = describe(project)
        subprocess.run([genie, f"--project={project}", "--build"], check=True)
        pack_project.pack(os.path.join(project, "build"), os.path.join(output, entry["id"] + ".data"))
        games.append(entry)
    with open(os.path.join(output, "games.json"), "w", encoding="utf-8") as out:
        json.dump(games, out, indent=2)
    return games


def data_path(game):
    """Where the site keeps a game's data file, relative to its root."""
    return f"games/{game['id']}.data"


def index_page(games):
    """The HTML of the page that lists `games`."""
    cards = []
    for game in games:
        play = html.escape(f"genie.html?package={data_path(game)}")
        cards.append(f"""    <li>
      <a href="{play}"><img src="games/{html.escape(game['id'])}.jpg" alt="" width="640" height="360"></a>
      <h2><a href="{play}">{html.escape(game['name'])}</a></h2>
      <p>{html.escape(game['description'])}</p>
      <p><a href="{html.escape(SOURCE_URL + game['source'])}">Source</a></p>
    </li>""")
    return """<!doctype html>
<html lang="en">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <title>genie games</title>
  <script>
    // <site>/?package=<data file> plays it.
    if (new URLSearchParams(location.search).has('package'))
      location.replace('genie.html' + location.search);
  </script>
  <style>
    body { margin: 0 auto; padding: 24px 16px 48px; max-width: 1080px; background: #101014;
           color: #ddd; font: 16px/1.5 system-ui, sans-serif; }
    h1, h2 { color: #fff; margin: 0; }
    h2 { font-size: 20px; margin-top: 12px; }
    a { color: #f4d35e; }
    p { margin: 8px 0; }
    ul { list-style: none; margin: 24px 0; padding: 0; display: grid; gap: 32px 24px;
         grid-template-columns: repeat(auto-fill, minmax(min(100%, 320px), 1fr)); }
    img { display: block; width: 100%; height: auto; aspect-ratio: 16 / 9; background: #24242c; border-radius: 6px; }
  </style>
</head>
<body>
  <h1>genie games</h1>
  <p>Example games of the <a href="https://github.com/binary-dice-games/genie">genie</a> 2D game engine, played in
    the browser. They need a desktop browser with WebGL 2. Playing over the network needs the desktop engine.</p>
  <ul>
""" + "\n".join(cards) + """
  </ul>
</body>
</html>
"""


def build_site(player, games_dir, output):
    """Assemble the site in `output`, replacing what an earlier run put there.

    Raises FileNotFoundError when a player or data file is missing.
    """
    with open(os.path.join(games_dir, "games.json"), encoding="utf-8") as source:
        games = json.load(source)
    os.makedirs(os.path.join(output, "games"), exist_ok=True)
    for name in PLAYER_FILES:
        shutil.copyfile(os.path.join(player, name), os.path.join(output, name))
    for game in games:
        shutil.copyfile(os.path.join(games_dir, game["id"] + ".data"), os.path.join(output, data_path(game)))
    page = os.path.join(output, "genie.html")
    with open(page, encoding="utf-8") as source:
        text = source.read()
    with open(page, "w", encoding="utf-8") as out:
        out.write(text.replace("</head>", PLAYER_HEAD, 1))
    with open(os.path.join(output, "index.html"), "w", encoding="utf-8") as out:
        out.write(index_page(games))
    return games


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    steps = parser.add_subparsers(dest="step", required=True)
    games = steps.add_parser("games", help="build and pack the examples")
    games.add_argument("--genie", required=True, help="a native genie with its asset processor")
    games.add_argument("-o", "--output", required=True)
    site = steps.add_parser("site", help="assemble the player and the packed games")
    site.add_argument("--player", required=True, help="the app directory of a wasm player build")
    site.add_argument("--games", required=True, help="output of the games step")
    site.add_argument("-o", "--output", required=True)
    args = parser.parse_args(argv)
    try:
        if args.step == "games":
            built = build_games(os.path.abspath(args.genie), args.output, find_projects())
        else:
            built = build_site(args.player, args.games, args.output)
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        print(f"build_site: {error}", file=sys.stderr)
        return 1
    print(f"{args.output}: {', '.join(game['id'] for game in built)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
