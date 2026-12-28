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

## Engine issues found

| Issue | Workaround | Reported to the user |
|---|---|---|
| `set_play_state` `play` over MCP starts nothing while an editor without a display is idle: no frame is requested | Take a `get_screenshot` right after it | Yes |
| Assets that fail to bake when a project opens are not in `get_log` | `build_packages` returns the errors | Yes |
