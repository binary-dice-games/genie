# Working on the examples

**Purpose: work on real projects to find what is missing or wrong in the
engine.** A gap you report is worth as much as a feature of the game.

Each folder here is a small game, which also teaches users the engine and is
later the subject of a tutorial. Clear beats clever: a beginner reads every scene
and script. `README.md` lists the games and the folder layout.

## Rules

- **Report gaps, never work around them** (below).
- **Editor and scripts only.** No `src/` folder in a game.
- **Work through the editor's MCP server** for everything it can do: scenes,
  objects, prefabs, tilemaps, scripts, metadata, screenshots. Never edit a
  `.scene` or `.prefab` file by hand.
- **Files only for what MCP cannot make:** images, sounds, fonts, input maps
  and their `.meta` in `assets/`, `genie.project`, and the documents.
- **Documents live with the game** in `<game>/docs/`, not in `spec/`: they are
  part of what a reader studies.
- **Only assets we may publish.** Original or openly licensed; write the origin
  and license in the `.info` and in the art guide's asset list.

## When the engine falls short

It falls short when it has a bug, when something a game developer would expect is
missing, or when it exists but is awkward: you need extra objects, prepared
images, a raised limit, a fixed delay or a long script for something simple.

1. **Stop on that feature.** Do not work around it, not even for now, and do not
   change the engine on your own, not even for a small bug.
2. **Make sure.** Read the engine's docs and try it the intended way once: a
   wrong use of the engine is not a gap.
3. **Tell the user** what the game needs, what you expected from the engine, what
   happens instead, and what you suggest. **The user decides** whether it is a gap
   to close in the engine.
4. **Record it** in the "Engine gaps" table of the game's `NOTES.md`, with the
   user's decision once there is one.
5. **Go on** with parts of the game that do not depend on it.

An approved engine change follows the repository's `CLAUDE.md` (tests, docs,
design), goes in a commit of its own, and then the game uses it the intended way.

## Order of work

1. **Documents.** Copy `templates/GDD.md`, `TDD.md`, `ART_GUIDE.md` and
   `NOTES.md` to `<game>/docs/`. Write the GDD, then the TDD, then the art
   guide, and **get the user's approval before building anything**.
2. **Project.** Create it (below) and add its row to `README.md`.
3. **Build** in the order of the TDD's section 9, one step at a time: build,
   play, look at a screenshot, save, write the notes, commit.
4. **Finish** with the checklist at the end.

When a decision changes while building, update its document in the same commit.

## Creating the project

```sh
./build/app/genie --new_project=examples/<game>
```

`<game>` is short snake_case. Then add to its `genie.project`:

```json
"folders": ["../shared"]
```

Assets of `examples/shared/` are then `shared/...` in the game. Its
[README](shared/README.md) says what belongs there: only what a second game
needs.

## Driving the editor

```sh
SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy \
    ./build/app/genie --project=examples/<game> --mcp_port=8765
```

If the `genie` MCP tools are not in your session, call them over HTTP; no
handshake is needed:

```sh
curl -s --noproxy '*' http://127.0.0.1:8765/mcp -H 'Content-Type: application/json' -d \
  '{"jsonrpc":"2.0","id":1,"method":"tools/call","params":{"name":"get_editor_state","arguments":{}}}'
```

Build genie first ([docs/building.md](../docs/building.md)); the tools are
listed in [docs/mcp.md](../docs/mcp.md), and `tools/list` gives their arguments.

- **Wait until it is ready.** The server answers before the project is loaded:
  poll `get_editor_state` until `editor_ui_attached` is true and `scenes` is
  not empty.
- **Add a light.** Sprites are black without one. Start each scene with an
  object with a `LightComponent`: `Directional` with shadows for a world with
  standing sprites, `Ambient` for even light.
- **New asset files:** write them with their `.meta`, then call
  `build_packages`: it bakes them into the running editor and returns the
  errors. Failures while the project opens are errors in `get_log`.
- **Scripts run in PocketPy**, not CPython: default arguments must be literals,
  and some methods (`str.isdigit`, `str.isupper`) are missing. Test in genie.
- **Atlas images** are named `<image>_color.png` (and `<image>_normal.png`) and
  used as `textures/<atlas>.atlas#<image>`.
- **Look at the result:** `show_panel` `game`, `set_play_state` `play`,
  `get_screenshot` with `target` `game`, `get_script_status` and `get_log`,
  then `set_play_state` `stop`. Edits are refused while playing.
- **Play the game:** `send_input` clicks, types and presses keys at pixels of
  the `get_screenshot` image with the same `target`; `send_action` fires an
  input action (`list_input_actions`). Take a screenshot after each. Ask the
  user to judge how the game feels.
- **Save** with `save_scene` after each step; commit `assets/`, never
  `resources/` or `build/`.

## Notes for the tutorial

`NOTES.md` is the basis of the tutorial, so write each entry when the step is
done, not at the end. Its reader has the editor and no agent: next to what you
did through MCP, give the same steps by hand (menu, panel, field, value). Keep
the failures too, they explain the choices. Save the screenshots worth showing
as `docs/images/<step>_<name>.png`.

## Finished when

- [ ] Every item of the GDD's "Done when" holds, and the documents match the game.
- [ ] Every engine gap was reported, and nothing in the game works around one.
- [ ] No errors or warnings in the log during a full play-through.
- [ ] `--build` succeeds and the built game runs.
- [ ] Scenes, prefabs, scripts and assets have agent info (`set_info`).
- [ ] A smoke test in `tests/CMakeLists.txt` runs it offscreen.
- [ ] The notes cover every step, and `README.md` has the game's row.
