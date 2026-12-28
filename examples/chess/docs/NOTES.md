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
| Host is killed | `genie.multiplayer.active` turns false after 5 s |
| Nobody at the address | the same |
| Address is not one | `connect()` raises `RuntimeError` |
| Port already in use | `host()` raises `RuntimeError` |

- **Learned:** when a session ends, `ServerBehaviour`s start on the former
  joiner too, because offline every behaviour runs. The game scene must be
  left at once.

## Engine issues found

| Issue | Workaround | Reported to the user |
|---|---|---|
| `set_play_state` `play` over MCP starts nothing while an editor without a display is idle: no frame is requested | Fixed in the engine; before that, a `get_screenshot` right after it | Yes |
| A `NetVar` over about 1,200 bytes is never sent to the joiner, without any warning | Split it over several | Yes |
| `session_ended` never reaches scripts when the session ends by timeout | Also watch `genie.multiplayer.active` | Yes |
| Assets that fail to bake when a project opens are not in `get_log` | `build_packages` returns the errors | Yes |
