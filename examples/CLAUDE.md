# Working on the examples

Each folder here is a small game that teaches users the engine, and later the
subject of a tutorial. Clear beats clever: a beginner reads every scene and
script. `README.md` lists the games and the folder layout.

## Rules

- **Editor and scripts only.** No `src/` folder in a game, and no engine change
  to make a game work. If the engine lacks something or has a bug, record it in
  the game's `NOTES.md` and ask the user what to do.
- **Work through the editor's MCP server** for everything it can do: scenes,
  objects, prefabs, tilemaps, scripts, metadata, screenshots. Never edit a
  `.scene` or `.prefab` file by hand.
- **Files only for what MCP cannot make:** images, sounds, fonts, input maps
  and their `.meta` in `assets/`, `genie.project`, and the documents.
- **Documents live with the game** in `<game>/docs/`, not in `spec/`: they are
  part of what a reader studies.
- **Only assets we may publish.** Original or openly licensed; write the origin
  and license in the `.info` and in the art guide's asset list.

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
  object with a `LightComponent` whose `light_type` is `Ambient`.
- **New asset files:** write them with their `.meta`, then call
  `build_packages`: it bakes them into the running editor and returns the
  errors. A file that fails to bake when the project opens is only reported in
  the editor's terminal output.
- **Scripts run in PocketPy**, not CPython: default arguments must be literals,
  and some methods (`str.isdigit`, `str.isupper`) are missing. Test in genie.
- **Multiplayer:** keep each `NetVar` under 1,000 characters, larger ones are
  never sent; and watch `genie.multiplayer.active`, since `session_ended` does
  not arrive after a timeout.
- **Atlas images** are named `<image>_color.png` (and `<image>_normal.png`) and
  used as `textures/<atlas>.atlas#<image>`.
- **Look at the result:** `show_panel` `game`, `set_play_state` `play`,
  `get_screenshot` with `target` `game`, `get_script_status` and `get_log`,
  then `set_play_state` `stop`. Edits are refused while playing.
- **Player input cannot be sent** through MCP. Test mechanics with a temporary
  script that calls the game's own methods, remove it before saving, and ask
  the user to judge how the game feels.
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
- [ ] No errors or warnings in the log during a full play-through.
- [ ] `--build` succeeds and the built game runs.
- [ ] Scenes, prefabs, scripts and assets have agent info (`set_info`).
- [ ] A smoke test in `tests/CMakeLists.txt` runs it offscreen.
- [ ] The notes cover every step, and `README.md` has the game's row.
