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

## Engine issues found

| Issue | Workaround | Reported to the user |
|---|---|---|
| `set_play_state` `play` over MCP starts nothing while an editor without a display is idle: no frame is requested | Fixed in the engine; before that, a `get_screenshot` right after it | Yes |
| Assets that fail to bake when a project opens are not in `get_log` | `build_packages` returns the errors | Yes |
