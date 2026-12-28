# Chess — Development Notes

A log of how the game was built, in order: the raw material of its tutorial.

## Before building: can a script find checkmate in time?

- **Goal:** checkmate means trying every reply, and a script callback is stopped
  after 20 ms. Settle this before designing around it.
- **Did:** wrote the rules as a plain Python module (a list of 64 characters, a
  table of rays for each piece) and ran it in genie, once inside one callback
  and once as a coroutine doing one piece per frame.
- **Check:** the number of possible move sequences (perft) equals the published
  values in five positions. The slowest known position, with 218 legal moves,
  takes 2.5 ms as a whole and 0.3 ms for its slowest piece (stand-alone
  PocketPy). In the engine both ways ran within the limits.
- **Learned:**
  - A coroutine gets a fresh time limit at every `yield`, so long work only
    needs to be cut into steps.
  - Scripts run in PocketPy, not Python: `str.isdigit()` and `str.isupper()`
    do not exist. Comparing characters (`c < 'a'`) works in both.

## Step 1: an empty project

- **Goal:** something the editor can open, with the shared folder mounted.
- **Did:** `genie --new_project=examples/chess`; in `genie.project` set `name`
  to `Chess` and added `"folders": ["../shared"]`.
- **In the editor:** the same command creates and opens the project. The
  manifest is a text file: edit it, then reopen the project.
- **Check:** the project opens and shows one empty scene, `main`.

## Step 2: the rules

- **Goal:** the part everything else depends on, finished and tested before
  there is anything to look at.
- **Did:** `assets/scripts/chess/rules.py`. `Position` is the board now;
  `legal_moves(position, square)` lists what a piece may do; `Game` adds what
  depends on the moves before: captured pieces, notation, repeated positions.
- **In the editor:** Assets panel, **+**, Script; or add the `.py` and its
  `.meta` to `assets/scripts/chess/` and rebuild the assets.
- **Script:** `after()` returns a new position and never changes the old one, so
  trying a move is: make it, see whether the own king is attacked, forget it.
  `is_attacked()` looks outward from one square instead of asking every enemy.
- **Check:** `tests/test_rules.py` runs in the engine's interpreter with
  `ctest -R ExampleChess`: known move counts, checkmate, every draw, en passant,
  castling, promotion and notation.
- **Learned:** default arguments must be literals in PocketPy:
  `def f(fen=START)` is a syntax error, so `Game` takes `fen=''` and uses
  `fen or START`. The editor refuses to save a script that does not compile,
  which shows such mistakes at once.

## Step 1b: does the network do what the design needs?

- **Goal:** know before building on it. Throwaway scripts, two apps on one
  computer.
- **Did:** a menu scene that calls `genie.multiplayer.host(port)` or
  `connect(address, port)`, and a game scene with a `NetworkComponent` and a
  `ServerBehaviour`. The joiner loads the host's scene by itself.
- **Check:** moves travelled both ways, and the host refused a move sent out of
  turn.

| Case | What the script sees |
|---|---|
| Host leaves | `session_ended`, reason `host_left` |
| Host is killed | `session_ended`, reason `timeout`, after 5 s |
| Nobody at the address | the same |
| Address is not one | `connect()` raises `RuntimeError` |
| Port already in use | `host()` raises `RuntimeError` |

- **Learned:** when a session ends, `ServerBehaviour`s start on the former
  joiner too, because offline every behaviour runs. The game scene must be
  left at once.

## Step 3: placeholder art and sound

- **Goal:** see the game before the real art exists, and settle the sizes the
  artist will need.
- **Did:** `tools/make_placeholders.py` draws two piece sets, three boards, the
  markers and the interface, and synthesises the sounds. Four atlases
  (`pieces`, `boards`, `markers`, `ui`), each a folder of images and a `.meta`.
- **In the editor:** Assets panel, **+**, Atlas; drop the images in; set filter
  *nearest*. In the atlas inspector set the pivot of every piece to its foot,
  (16, 38), and the border of every interface frame to 3.
- **Learned:** the pivot decides where a piece stands. With it at the foot,
  drawing order (`YSort`) and the isometric view work with no further change.

## Step 4: the board, the pieces and the four views

- **Goal:** the start position from above and as a diorama, flat and in
  perspective.
- **Did:** `game.scene` with the layers Board, Markers, Pieces (sort mode
  `YSort`) and UI (`screen_space`, on). The board is one sprite with *Projection*
  `Flat`; a piece is `piece.prefab`, a sprite with `Upright`. `board.py` places
  the pieces; `view_control.py` moves the camera.
- **In the editor:** Hierarchy, **+** for each layer and object; Inspector, Add
  Component, Sprite; drag `piece` from the Assets panel to try it.
- **Script:** the four views are only camera fields: `view_pitch` (`Top` or
  `Isometric`), `view_direction`, `perspective` (0 or 0.24), and a zoom and
  position for each view, found by trying.
- **Check:** pictures of the four views on both renderers:
  [isometric](images/isometric.png), [from above in 3D](images/top-3d.png).
- **Learned:**
  - `Flat` and `Upright` are all that is needed for one set of images to work
    from every side.
  - A large dark sprite, *Table*, lies under the board: when this was made, the
    camera's `background_color` showed only with post effects on. It now always
    shows, so a plain colour needs no sprite.
  - Every scene needs an `Ambient` light, or its sprites are black.

## Step 5: selecting and moving

- **Goal:** a local game to checkmate.
- **Did:** the object *Match* with `match.py`, which owns the list of moves, and
  `table.py`, a plain module through which every other script reads the game.
  `board.py` turns clicks into squares and shows the markers.
- **Script:** `Match` announces what happened with `genie.publish`
  (`turn_changed`, `move_played`, `game_over`); nobody else changes the state.
- **Learned:**
  - Do not wait for the search for checkmate, which does one piece a frame: a
    fast player clicked before it ended and nothing happened. `moves_from`
    works out the clicked piece at once.
  - From above, use the square under the cursor: tall pieces cover the square
    behind them. In the isometric view a click on a piece means that piece.
  - A `vec2` field has `.x` and `.y`, not `[0]`. Methods of components take named
    arguments.

## Step 6: the interface during a game

- **Goal:** turn, history, captured pieces, promotion, menu.
- **Check:** a game of [30 moves](images/history.png), scrolled with the wheel.
- **Did:** a *Canvas* of 640 x 360 with one panel for each, one script on each
  panel. `button.prefab` is every button: its component has the
  pictures and sounds, and `button.py` publishes `clicked_<name>`.
- **In the editor:** Hierarchy, **+**, UI. The anchors of a panel say which edge
  of the screen it keeps to. The history is a scroll view with a scrollbar.
- **Learned:**
  - One event for each button name keeps the buttons free of any knowledge of
    the game, and a script can listen to buttons of any panel.
  - The widest text decides a column: `Qxa8=R+` needs more room than `e4`.
  - Objects are drawn in the order they were made. To change it, drag them in
    the Hierarchy or set `sibling_order`.

## Step 7: main menu and settings

- **Goal:** choices apply at once and survive a restart.
- **Did:** `menu.scene`; `settings_panel.prefab`, used by both scenes.
- **In the editor:** select a slider or checkbox and set its *Binding* to a
  settings key, such as `audio.music_volume`: it then reads, writes and saves
  the setting with no script.
- **Script:** board and piece names are settings too (`chess.board`), which
  `board.py` reads again whenever one changes.

## Step 8: the network game

- **Goal:** the same game between two computers.
- **Did:** a `NetworkComponent` on *Match*, and `match.py` as a
  `ServerBehaviour`: its `NetVar` holds the moves as text. The joiner asks for a
  move with `@genie.rpc`; the host checks sender, turn and rules, then adds it
  to the text, and both games follow the text.
- **Check:** `tests/play.py ... network` starts two games on one computer and
  plays with real clicks: moves both ways, checkmate on both, a rematch request,
  a player leaving.
- **Learned:**
  - Because the list of moves is the whole state, the network needed almost no
    code of its own, and a joiner is always up to date.

## Step 9: the result

- **Goal:** say who won and why, with a short animation.
- **Did:** `result.animation` with the clips `win` and `draw`. An
  `AnimationComponent` on *ResultStage* plays them; their tracks move *Winner*,
  *Loser*, *Crown* and *Title* by name.
- **In the editor:** Assets panel, **+**, Animation; Animation panel, pick
  *ResultStage*, add a track for each object and field, set the keys.
- **Check:** [the end of a won game](images/result.png).
- **Script:** one line, `animation.play('win')`, after choosing which king is the
  winner by changing two images.

## Step 10: sound

- **Did:** one object with an audio source and `sound.py`, which only maps events
  to sounds; two music loops that fade when the scene changes.
- **Learned:** because `Match` already announces everything, sound needed no
  change in any other script.

## Playing it without hands

`tests/play.py` clicks through whole games by the MCP tool `send_input` and
reads the texts on the screen: checkmate, stalemate, network, settings that
survive a restart. It runs with `ctest -R example_chess`.

## Engine issues found

| Issue | Workaround | Reported to the user |
|---|---|---|
| `set_play_state` `play` over MCP starts nothing while an editor without a display is idle: no frame is requested | Fixed in the engine; before that, a `get_screenshot` right after it | Yes |
| A `NetVar` over about 1,200 bytes is never sent to the joiner, without any warning | Split it over several | Yes, fixed |
| `session_ended` never reaches scripts when the session ends by timeout | Also watch `genie.multiplayer.active` | Yes, fixed |
| Assets that fail to bake when a project opens are not in `get_log` | `build_packages` returns the errors | Yes, fixed |
| A script that ran out of time inside a `try` hung the game | | Yes, fixed |
| Player input could not be sent through MCP | | Yes, added: `send_input`, `send_action` |
| `create_object` over MCP leaves `sibling_order` at 0 | Set it with `set_fields` | Yes, fixed |
| MCP cannot set nested fields (`slots`, `params`) or data bindings | Set them in the Inspector or in the saved file | Yes, fixed |
| The camera's `background_color` shows only with post effects | A large sprite behind everything | Yes, fixed |
| `genie.multiplayer.host()` takes longer than a script's 20 ms | `scripting.callback_ms` 100, removed again | Yes, fixed |
| Player settings are saved in the project's `resources/`, not in the user's folder | None | Yes, fixed |
| On a busy computer a script could run out of its 20 ms while loading, which left it half loaded for every other script | `scripting.callback_ms` 100 | Yes, fixed: loading has its own limit |
