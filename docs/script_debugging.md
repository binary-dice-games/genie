# genie — Debugging scripts

genie can pause its Python scripts at breakpoints and show their call
stacks, variables and watches in VS Code. The engine itself serves the
Debug Adapter Protocol (DAP) on a TCP port, so any DAP client can attach.
VS Code connects through the small `vscode-genie-debug` extension. Design:
[spec/58_script_debugger/DESIGN.md](../spec/58_script_debugger/DESIGN.md).

## Availability

The debugger is built when the CMake option `GENIE_ENABLE_SCRIPT_DEBUGGER`
is on ([building.md](building.md)). It is on by default for the editor and
development builds. It is off for release players (`GENIE_PLAYER_ONLY` with a
`Release`/`MinSizeRel` or `GENIE_RELOCATABLE` build) and in the browser. To
debug a release player, configure with `-DGENIE_ENABLE_SCRIPT_DEBUGGER=ON`.
Builds without the debugger reject the `--script_debug_*` flags as unknown.

## Starting genie for debugging

| Flag | Config key | Meaning |
|------|------------|---------|
| `--script_debug_port=<port>` | `script_debug.port` | Listen for a debugger on this TCP port; `0` (default) = off. |
| `--script_debug_bind=<addr>` | `script_debug.bind` | Bind address, `127.0.0.1` by default. Binding elsewhere lets anyone on the network run code in the game: genie logs a warning. |
| `--script_debug_wait` | | Hold the first script of each session until a debugger is attached and configured, so breakpoints in `on_start` hit. |

```sh
build/app/genie --project=projects/demo --mode=game --script_debug_port=6110
```

Two `genie.json` keys bound what a paused script may cost: `script_debug.eval_ms`
(default 100), the time limit of each expression the debugger evaluates, and
`script_debug.max_value_chars` (default 256), where a value's text is cut.

Only one debugger client can attach at a time. Attaching costs nothing until
then: with no client, scripts run at full speed.

## VS Code

Build and install the extension once (Node.js 18 or newer):

```sh
cd tools/vscode-genie-debug
npm install
npm run package            # writes vscode-genie-debug-<version>.vsix
code --install-extension vscode-genie-debug-*.vsix
```

Open the project folder (the one holding `assets/`) in VS Code and add a
`.vscode/launch.json`:

```json
{
  "version": "0.2.0",
  "configurations": [
    {
      "type": "genie",
      "request": "attach",
      "name": "Attach to genie scripts",
      "port": 6110,
      "projectRoot": "${workspaceFolder}"
    },
    {
      "type": "genie",
      "request": "launch",
      "name": "Launch genie",
      "program": "/path/to/genie",
      "args": ["--project=${workspaceFolder}", "--mode=game"],
      "port": 6110,
      "stopOnEntry": false
    }
  ]
}
```

- **attach** connects to a genie already started with `--script_debug_port`.
  The "genie: Attach to Script Debugger" command does the same without a
  `launch.json`.
- **launch** starts `program` with `--script_debug_port=<port>
  --script_debug_wait` appended and connects once it listens. Its output
  goes to the "genie" output channel. Stopping the debug session quits it.
- `projectRoot` maps paths: a breakpoint in
  `<projectRoot>/assets/scripts/door.py` is set on the asset
  `scripts/door.py`. Scripts genie only has in a package open as read-only
  sources fetched from genie.
- `stopOnEntry` pauses at the first script line that runs.

## What you can do

- **Breakpoints**, including conditions (`hp < 10`), hit counts (`5`, `>= 3`,
  `% 10`) and logpoints (`hp is {self.hp}`, printed to the Debug Console
  without stopping). A breakpoint on a line with no code (`pass`, a comment,
  a blank line) never hits.
- **Exception breakpoints:** *Uncaught* (on by default) pauses where a script
  is about to fault, with its frames still live. *Raised* also pauses on
  exceptions a script catches, once per exception, when it leaves a
  function.
- **Call stack:** the script frames, then a frame naming the engine call
  that runs them, e.g. `on_tick - Mover on 'Hero' (slot 0)`. Each scripted
  session (the game, the editor's play session) is a separate thread.
- **Variables:** locals and globals of each frame; lists, dicts, tuples and
  objects expand.
- **Watches, hovers and the Debug Console** evaluate expressions in the
  selected frame. The Debug Console also runs statements (`self.hp = 100`).
  Evaluation is inside the same sandbox as scripts and stops after 100 ms.
- **Stepping:** continue, step over, step into, step out and pause.
  Stepping off the end of a callback stops at the next script line genie
  runs.
- **Output:** `print()` and script faults appear in the Debug Console.

## While paused

The whole application waits: no frames are drawn, no other script runs,
and input is dropped, so the game does not see keys pressed in VS Code.
Script time limits are suspended, and the paused time is not simulated:
after resuming, the game continues as if no time had passed. MCP tool calls
fail with `wrong_state` until the session resumes. Closing the window while
paused disconnects the debugger and resumes the scripts so genie can quit.
Disconnecting the debugger removes every breakpoint and resumes.

Changing a variable from the Variables view is not supported; assign it in
the Debug Console instead.

## Other editors

Any DAP client that can connect to a TCP port can debug genie's scripts. For
example, use nvim-dap with `type = 'server'`, `host = '127.0.0.1'`,
`port = 6110`, and `projectRoot` in the attach configuration.
