# 58_script_debugger — script debugger connector (DAP) for VS Code

**Status:** implemented except the editor's Debug menu, the `Engine`
scope, `loadedSources` and the paused window title (section 10). Builds on
[spec/23_scripting/DESIGN.md](../23_scripting/DESIGN.md) (the PocketPy VM,
sandbox, `script_manager`, threading) and
[spec/01_core_architecture/DESIGN.md](../01_core_architecture/DESIGN.md).

## 1. Purpose and scope

Let a developer debug genie's Python game scripts from VS Code while the
game runs (editor play mode or `--mode=game`): line breakpoints, watches,
call stack and variable inspection, and step in/over/out. genie speaks the
**Debug Adapter Protocol (DAP)** over a localhost TCP socket, so the engine
side is a general connector: VS Code reaches it through a small extension
genie ships, and any other DAP client (nvim-dap, Emacs dap-mode, JetBrains
via LSP4IJ) can attach to the same port with its own configuration.

Required features (the user's minimum): breakpoints, watches, call stack
inspection, step-by-step execution. Included because they fall out of the
same machinery at little cost: conditional breakpoints, hit counts,
logpoints, pause, uncaught/raised exception breakpoints, a debug console
(REPL), hover evaluation, and `print()` output in the Debug Console.

**Out of scope:** debugging in the browser (wasm) build (section 7.4),
editing variables (`setVariable`; deferred, section 10), debugging C++
engine code (use a native debugger; the two can run together), the
`"script"` toolchain's syntax-check VM, time-travel or reverse stepping,
and an in-editor debugger UI (the editor shows only the paused state,
section 4.5).

**Owns / changes:**

| Path | Change |
|---|---|
| `src/scripting/script_debugger.hpp/.cpp` (new) | Per-session debug engine: breakpoints, stepping, pause loop, frames, variables, evaluate. Render-thread only. |
| `src/scripting/pocketpy_debug.c/.h` (new) | Thin C helpers over PocketPy internals the public API lacks (frame walk, pending exception), like `pocketpy_sandbox.c`. |
| `src/scripting/script_vm.hpp/.cpp` | One trace function that serves the watchdog and, when attached, the debugger; a private `eval` kept before the scrub; watchdog suspend/resume. |
| `src/scripting/script_manager.hpp/.cpp`, `script_runtime.cpp` | Registers the session with the service; hands it the VM before each tick; publishes the current entry context (object, slot, callback); forwards `print()` and script faults; reports paused time so the frame clock skips it. |
| `src/imgui/genie_ui_renderer.cpp` | After a tick that paused, resets the session's frame clocks (section 4.2). |
| `src/script_debug/` (new) | `dap_transport` (socket + framing thread), `script_paths` (path mapping) and `script_debug_service` (process-level listener, session routing). No PocketPy. |
| `src/mcp/mcp_service.cpp` | Fail fast while a session is paused (section 4.6). |
| `CMakeLists.txt`, `src/CMakeLists.txt` | `GENIE_ENABLE_SCRIPT_DEBUGGER` option (section 7 item 6). |
| `app/` (`app_options`, `main.cpp`) | `--script_debug_port`, `--script_debug_bind`, `--script_debug_wait`; idle hook while paused. |
| `src/editor` (editor_shell) | Debug menu entry to start/stop listening; paused banner (not yet implemented). |
| `tools/vscode-genie-debug/` (new) | Minimal VS Code extension: debug type `genie`, attach and launch. |
| `docs/script_debugging.md` (new) | User guide; row in README's "Further Documentation". |

## 2. Design goals

1. **Standard protocol, engine-side adapter.** The engine itself is the
   DAP server. No separate adapter process, no genie-specific wire format;
   the VS Code extension only tells VS Code where the socket is.
2. **The sandbox holds while debugging.** Watches, hovers and the REPL
   evaluate inside the session's scrubbed VM, so a debug session can do no
   more than a script can (spec/23 section 5). The socket binds to
   localhost by default and is off unless asked for.
3. **Zero cost when not attached.** With no client attached, the per-line
   trace path is exactly today's watchdog check.
4. **Pausing is safe.** A paused script does not trip the watchdog, the
   frame budget, the heap cap's timeout or the next frame's `dt`; resuming
   continues as if no time passed. Nothing else enters the VM while paused.
5. **Breakpoints survive hot reload and package mounting.** Breakpoints are
   keyed by script asset path and line, not by module or file on disk.
6. **The PocketPy boundary stays narrow.** `pocketpy.h` stays confined to
   `src/scripting` sources (spec/23 section 3.3); `src/script_debug` sees
   only JSON and `script_debugger`'s C++ interface.

## 3. Key abstractions

### 3.1 `dap_transport` (`src/script_debug/dap_transport.hpp/.cpp`)

A TCP listener plus one client connection, on its own thread. It reads
DAP messages (`Content-Length` header + JSON body, nlohmann_json) and hands
each one to the service's message handler on that thread; `send()` writes
from any thread under a mutex and numbers `seq`. It knows nothing about
scripts.

- One client at a time; a second connection is refused (closed with a
  log line) while one is attached.
- Binds `127.0.0.1` by default. A non-loopback bind needs an explicit
  `--script_debug_bind` and logs a warning (the REPL runs arbitrary code
  in the sandbox).
- Plain BSD sockets / Winsock behind a small wrapper; no new dependency
  (civetweb is HTTP-only, ENet is UDP).
- Invariant: never touches a session or the VM. A disconnect (or a broken
  socket) calls the service's connection handler, which detaches every
  debugger, so the engine side always resumes.

### 3.2 `script_debug_service` (`src/script_debug/script_debug_service.hpp/.cpp`)

Process-level singleton, the analogue of `mcp_service`
(spec/22_mcp_server). Owns the transport, answers the session-independent
requests (`initialize`, `attach`/`launch`, `configurationDone`,
`threads`, `disconnect`), maps **DAP threads to sessions** (one thread
per session with a script VM, named after the session/project) and
forwards every other request to that session's `script_debugger` inbox.
It also owns **path mapping** (section 4.4).

C++ surface (`app/main.cpp` and `script_manager` use it). It becomes a
bison object (`"__GenieScriptDebugService"`, spec/01 "every public
capability is a bison field or method") with the editor's Debug menu:

| Method | Returns | Notes |
|---|---|---|
| `listen(bind, port)` | `bool` | Starts the transport; false (and logged) if the port is taken. `port = 0` picks a free one. |
| `stop()` | — | Disconnects any client (resuming paused sessions) and closes the socket. |
| `disconnect_client()` | — | Resumes every session and drops the client but keeps listening (the idle hook's quit path). |
| `status()` | JSON | `{listening, port, attached, sessions: [{thread_id, name, paused, file, line, reason}]}`. |
| `any_paused()` | `bool` | For the MCP fail-fast check (section 4.7). |
| `register_session(info)` / `unregister_session(id)` / `on_vm_ready(id, vm)` | | Called by `script_manager`; `on_vm_ready` binds the session's debugger on the render thread and runs the `--script_debug_wait` loop. |
| `set_idle_hook`, `set_quit_hook`, `set_wait_for_client` | | Installed by `app/main.cpp`. |

The service keeps the client's breakpoints and exception filters and
replays them (with negative `seq`, whose responses it drops) into each
new session's debugger.

### 3.3 `script_debugger` (`src/scripting/script_debugger.hpp/.cpp`)

One per session, owned by the service, created when a client attaches
and dropped on disconnect (goal 3). It has no engine dependency: the
`genie_script_debugger` library (it, `dap_transport` and `script_paths`)
is tested over a bare `script_vm`. Runs only on the render
thread, inside VM entries. Holds:

- **Breakpoint table:** asset path → sorted lines, each with optional
  `condition`, `hitCondition`, `logMessage` and a hit counter. Replaced
  wholesale per file by `setBreakpoints`, as DAP specifies.
- **Exception filters:** `uncaught` (default on) and `raised`.
- **Step state:** mode (`none`/`in`/`over`/`out`/`pause`) and the frame
  depth at which the step started.
- **Stop state** (only while paused): the frame list, and the
  **variable-reference table** — DAP integer ids → Python values kept
  alive in a debugger-private list held in a VM user register, never
  reachable from scripts. Cleared on every resume, as DAP allows.
- **A private `eval` and `exec`**: the built-ins captured before the
  sandbox scrub removes them (spec/23 section 5.2), in registers next to
  the reference list, the `_genie_debug` helper module (value formatting
  and expansion) and a saved pending exception. Scripts still have no
  `eval`. `pocketpy_debug.h` names the registers (9-13).

Invariant: the debugger never stops while it is itself evaluating
(re-entrancy guard): a breakpoint inside code a watch calls is ignored.

### 3.4 Trace function (`script_vm`)

PocketPy has one trace function per VM. genie already installs one for
the watchdog re-arm (spec/23 section 5.5); it becomes:

```
trace(frame, event):
  if (event == LINE) watchdog_check()   // unchanged
  if (debug_hook_) debug_hook_->on_trace(frame, event)  // LINE, PUSH, POP
```

The debugger itself ignores events while it evaluates (the re-entrancy
guard).

`on_trace` tracks depth with PUSH/POP, checks the step state, and on LINE
looks up breakpoints by the frame's filename (the asset path genie passes
to `py_exec`, `script_runtime.cpp`). The filename → line-set lookup caches
the last filename pointer, so a line in a file with no breakpoints costs a
pointer compare.

### 3.5 VS Code extension (`tools/vscode-genie-debug/`)

TypeScript, ~200 lines, no debug logic. Contributes debug type `genie`
with two requests and a `DebugAdapterDescriptorFactory`. The factory
connects the socket itself (retrying while a launched genie starts) and
returns a `DebugAdapterInlineImplementation` that relays `Content-Length`
frames over that socket. `DebugAdapterServer` was rejected: it connects
once, so `launch` would need a probe connection first, and the probe
would race genie's one-client rule.

| `launch.json` key | Request | Meaning |
|---|---|---|
| `host`, `port` | both | Where genie listens (default `127.0.0.1:6110`). |
| `projectRoot` | both | Local project folder for path mapping; default `${workspaceFolder}`. |
| `program`, `args`, `cwd` | launch | The `genie` executable and its arguments; the extension appends `--script_debug_port=<port> --script_debug_wait` and connects with retries until genie listens. |
| `stopOnEntry` | both | Pause at the first script line executed. |

It also contributes `launch.json` snippets and a "genie: Attach to Script
Debugger" command. Packaged as a `.vsix` built by `npm run package` in
that folder (not part of the CMake build); published to the marketplace
only if the user asks.

## 4. Runtime architecture

```
 VS Code ──TCP/DAP──> dap_transport (socket thread)
                          | inbox / outbox
                 script_debug_service  (process; threads <-> sessions, paths)
                          | per-session request queue
   render thread: update_session()
     script_manager.tick() ─ VM entry ─ PocketPy ─ trace() ─ script_debugger
                                                          `─ pause loop (4.2)
```

### 4.1 Attach and running

1. `initialize` → capabilities (section 5.1). `attach`/`launch` carries
   `projectRoot`; `setBreakpoints` and `setExceptionBreakpoints` follow;
   `configurationDone` releases a `--script_debug_wait` start.
2. While running, requests that need the VM (`setBreakpoints`, `pause`)
   go to the session's queue and are drained at the start of
   `script_manager::tick()` and at every VM entry. `setBreakpoints` is
   answered immediately by the service (paths verified against the asset
   index) and applied at the next drain, so no request ever blocks on the
   render thread.
3. `output` events carry script `print()` (category `stdout`) and script
   errors (category `stderr`, with the traceback) as well as the engine
   log line they already produce (spec/23 section 8.4).

### 4.2 Stopping and the pause loop

When `on_trace` decides to stop (breakpoint whose condition holds, step
complete, pause requested, exception filter matched):

1. **Suspend limits:** end the watchdog, clear the session deadline and
   heap-cap timeout flag, and record the pause start
   (`script_vm::suspend_limits()`).
2. Capture the frame list (section 4.3) and send `stopped`
   (`reason`: `breakpoint`/`step`/`pause`/`exception`/`entry`,
   `threadId` = the session's thread, `allThreadsStopped: true`).
3. **Loop on the render thread** until a resume request: wait on the
   session queue with a ~16 ms timeout; serve `stackTrace`, `scopes`,
   `variables`, `evaluate`, `source`, `exceptionInfo`, `setBreakpoints`;
   between waits call the app's **idle hook**, which pumps platform
   events so the OS does not flag the window as hung, discards press,
   motion and text events (no clicks land in the game after resume;
   releases stay so no key sticks), and on a quit or window-close event
   drops the client, so the scripts resume and the queued event quits as
   usual. (A "[paused in script debugger]" window title is future work.)
4. Resume (`continue`, `next`, `stepIn`, `stepOut`, `disconnect`): set the
   step state, clear the variable table, **resume limits** — re-arm the
   watchdog with the callback's remaining budget, shift the entry's start
   time and add the paused duration to `script_vm::take_paused_ns()` —
   and return from the trace function. `script_manager` moves its tick
   clock by that amount, and `update_session` resets the session's frame
   clocks after a tick that paused, so the next `dt` ignores the pause.

The whole render thread waits while paused, so every session, the editor
UI and rendering freeze (as Unity's editor does on a managed breakpoint).
That is the only possible model: PocketPy runs on the C stack, so a script
cannot be suspended mid-line and resumed later (section 7.1).

### 4.3 Call stack, scopes and variables

- **Frames:** walk `f_back` from the trace frame (`pocketpy_debug.c`) and
  report each Python frame: function name, asset path, line. Below the
  outermost Python frame the debugger adds one synthetic, non-selectable
  frame (`presentationHint: "label"`) naming the engine entry, from
  `script_runtime::debug_entry_label()`: e.g. `on_tick - Player on 'hero'
  (slot 0)` (the class is omitted when the slot names none).
- **Scopes per frame:** `Locals` (`py_Frame_newlocals`), `Globals` (the
  module dict, dunder names, callables and imported modules filtered
  out); module-level frames show `Globals` only. An `Engine` scope
  (`self.object`, `self.scene`, the slot's params) is future work;
  expanding `self` reaches the same values.
- **Variables:** containers (list, tuple, dict, instance `__dict__`) expand
  lazily through the reference table. Other objects, engine proxies
  (bison bridge, spec/23 section 7) included, expand to their `dir()`
  attributes, methods hidden, read with `getattr` exactly as a script
  would; a read that raises shows as `<error: ...>`.
- **Values** are `repr()` truncated to `script_debug.max_value_chars`
  (default 256). Calling `repr` can run user code, so every value read,
  expansion and evaluation runs under its own watchdog
  (`script_debug.eval_ms`, default 100) with the re-entrancy guard on; a
  timeout or exception shows as `<error: ...>` and never resumes the
  script.

### 4.4 Paths and sources

Frames carry the **asset path** the script was compiled under
(`scripts/enemies/common.py`). The service maps both ways:

- **To the client:** asset path → the first file that exists of
  `<projectRoot>/assets/<asset path>` (the `projectRoot` the client sent),
  the engine's project source, and the session's baked resource. If none
  exists (a mounted package, spec/36_asset_packages), the `Source` gets a
  `sourceReference` and the `source` request returns the script's text
  read through the VFS.
- **From the client:** an absolute path under `<projectRoot>/assets/` →
  asset path (case-insensitive on Windows, `\` normalized); paths under
  the engine's source or resource folders map too. A breakpoint in any
  other file is answered `verified: false` with a message.

Line verification: PocketPy exposes no line table, so a breakpoint on a
blank or comment line is accepted as-is and simply never hits; a later
step may move it to the next code line via the compiled code object
(section 10).

### 4.5 Stepping semantics

Depth counts Python frames within the current VM entry (PUSH/POP).

| Request | Stops at the next LINE event where |
|---|---|
| `stepIn` | any frame |
| `next` | depth <= depth at the step's start |
| `stepOut` | depth < depth at the step's start |
| `pause` | any frame (at the next script line run, which may be a later frame if no script is running) |

**Leaving the VM entry:** if a step returns out of the outermost frame (the
callback ends), the step does not get lost: it becomes "stop at the first
line of the next VM entry of this session", so stepping off the end of
`on_tick` lands in the next script callback, coroutine step or event
handler — the same frame or the next. The synthetic engine frame tells the
user where they are.

**Hot reload while paused** is impossible (the render thread is paused);
a reload while running recompiles under the same asset path, so
breakpoints keep matching.

### 4.6 Exceptions

PocketPy fires POP for a frame before freeing it, with the exception
pending, so the debugger can see an exception while its frames still
exist (verified in `src/interpreter/vm.c`'s `VM__pop_frame`; checked with
`pocketpy_debug.c`'s pending-exception helper):

- **`raised`:** stop at the POP of the innermost frame an exception
  propagates out of — full stack, all locals. Caught exceptions stop too,
  as in debugpy's "Raised Exceptions".
- **`uncaught`** (default): stop at the POP of the **outermost** script
  frame with an exception pending, i.e. just before `script_manager`
  faults the slot (spec/23 section 8.4). That frame is live; the inner
  frames already unwound are listed from the traceback as source-location
  frames with no variables (`presentationHint: "subtle"`).
- `exceptionInfo` returns type, message and formatted traceback. After
  `continue`, the slot faults exactly as without a debugger.

A `TimeoutError` from the watchdog or the heap cap is never caught by the
debugger: those limits are suspended only while paused.

### 4.7 Other subsystems while paused

The render thread holds the session lock and the process-wide VM mutex
(`script_vm` entry) while paused:

- **RMI** calls that need the session lock wait until resume.
- **MCP** tool calls check `script_debug_service::any_paused()` first and
  fail at once (`wrong_state`, "the session is paused in the script
  debugger") rather than blocking an agent (spec/22 section 3
  "Threading").
- **Networking** (spec/39): peers see no packets and may time out on a
  long pause; documented, not handled.
- **Audio** keeps playing on its own thread (miniaudio); music continuing
  over a paused frame is accepted.

## 5. Public API contract

### 5.1 DAP capabilities

`initialize` answers: `supportsConfigurationDoneRequest`,
`supportsConditionalBreakpoints`, `supportsHitConditionalBreakpoints`,
`supportsLogPoints`, `supportsEvaluateForHovers`,
`supportsExceptionInfoRequest`, `supportsTerminateRequest` (disconnects
and, for `launch`, quits genie), and `exceptionBreakpointFilters` =
`uncaught`
(default) and `raised`. `setVariable`, `restartFrame`, `stepBack`,
`gotoTargets`, `loadedSources` and data breakpoints are not supported.

### 5.2 Requests

| Request | Behavior |
|---|---|
| `initialize`, `attach`, `launch`, `configurationDone`, `disconnect`, `terminate` | Service. `launch` is the same as `attach` on the engine side (the extension started genie). |
| `threads` | One thread per scripted session: `{id, name}`, the name `script_manager` gives or `scripts (session N)`. |
| `setBreakpoints`, `setExceptionBreakpoints` | Per file / per session; answered at once, applied at the next drain. |
| `continue`, `next`, `stepIn`, `stepOut`, `pause` | Section 4.5. `continue` resumes every session (`allThreadsContinued`). |
| `stackTrace`, `scopes`, `variables` | Section 4.3; only while stopped, else an error response. |
| `evaluate` | `watch`/`hover`: expression only (`eval` in the frame's globals and locals). `repl`: a statement is also accepted (`exec`); its side effects stand. Without a `frameId` (or while running) evaluates in the `genie` module after the next drain. |
| `source`, `exceptionInfo` | Sections 4.4 and 4.6. |

### 5.3 Events

`initialized`, `stopped`, `output` (stdout/stderr/console), `thread`
(session registered/unregistered), `terminated` (genie quitting or
`stop()`).

### 5.4 Command line and configuration

| Flag | Config key | Default | Meaning |
|---|---|---|---|
| `--script_debug_port` | `script_debug.port` | 0 (off) | Listen for a DAP client. |
| `--script_debug_bind` | `script_debug.bind` | `127.0.0.1` | Bind address. |
| `--script_debug_wait` | — | off | Block before the first script runs until `configurationDone`, so `on_create` breakpoints hit. |
| — | `script_debug.eval_ms` | 100 | Watchdog for each value read / evaluation. |
| — | `script_debug.max_value_chars` | 256 | `repr` truncation. |

Planned: the editor's Debug menu gets "Listen for Script Debugger"
(default port 6110, port shown in the status bar) and a "Paused in script
debugger" banner when the editor next repaints.

## 6. Design decisions

| Decision | Chosen | Rejected | Why |
|---|---|---|---|
| Protocol | DAP, engine as server over TCP | Custom protocol; a separate adapter process translating to DAP | DAP is what VS Code and most editors speak natively; an in-engine server avoids shipping and versioning an adapter executable. |
| PocketPy's built-in debugger (`src/debugger/dap.c`) | Not used; genie implements its own on the public trace API | Enabling it | It exists only with `PK_ENABLE_OS=1` (which brings back `os`/`io`/sockets the sandbox removes), keeps one process-global server and debugger state (genie has up to 15 VMs), blocks inside the VM with its own socket code, evaluates through the unscrubbed `eval`, and reports raw filenames. |
| PocketPy's VS Code extension (`pocketpy.pocketpy`) | Not used; genie ships `vscode-genie-debug` | Making genie wire-compatible with it | It depends on that server's quirks (custom `ready` request, `sourceFolder` mapping) rather than plain DAP; a ~200-line extension of our own keeps the contract under genie's control. |
| Where the debug engine lives | `src/scripting` (`script_debugger`), transport in `src/script_debug` | All in one new directory | Keeps `pocketpy.h` confined to scripting sources (spec/23 section 3.3) and the network code PocketPy-free and testable without a VM. |
| Pausing | Block the render thread in a nested loop inside the trace function | Suspending the script and keeping the game rendering | PocketPy executes on the C stack; there is no way to suspend mid-line except blocking. Rendering cannot resume while `update_session()` is half done. |
| Watch evaluation | Debugger-private `eval` in the scrubbed VM | Unrestricted evaluation | Keeps goal 2: the debugger grants no capability a script lacks. |
| Exception stops | On POP with the exception pending | After `script_manager` catches it | After the catch the frames are gone; on POP the stack is still inspectable. |
| Threads | One DAP thread per session | Coroutines as threads | Coroutines are generators resumed one at a time on the render thread; they appear naturally as frames under a synthetic "coroutine" frame. |
| Release player builds | Compiled out by `GENIE_ENABLE_SCRIPT_DEBUGGER` (section 7 item 6), which defaults OFF for a release player and ON otherwise; enabled by hand when a packaged build must be debugged | Always compiled in, off unless a flag is given | A shipped game should carry no code-execution socket at all, not just one that is off by default. Development builds (editor, debug player) keep it so it is always there when needed. |

## 7. Constraints and invariants

1. **Render thread only.** The VM is entered only by `script_manager` on
   the render thread (spec/23 section 10); the socket thread and the
   service never enter it. Requests reach the VM only through the
   per-session queue.
2. **No stop without a client.** `script_debugger` exists only while a
   client is attached; a disconnect clears all breakpoints and resumes.
3. **Limits are suspended exactly while paused** and resumed with the
   remaining budget; evaluations always run under `script_debug.eval_ms`.
4. **Wasm:** the module is excluded from the browser build. Blocking the
   browser main thread freezes the tab and stops socket messages arriving
   (spec/20 decision 2); a browser debugger needs Asyncify or a worker VM
   and is future work.
5. **Platforms:** Linux, MSYS2 and MSVC; the socket wrapper handles
   Winsock init and `SIGPIPE` (`MSG_NOSIGNAL` / `SO_NOSIGPIPE`).
6. **Build option.** `GENIE_ENABLE_SCRIPT_DEBUGGER` compiles the whole
   feature: `src/script_debug`, `script_debugger.cpp`, `pocketpy_debug.c`,
   the flags and the editor menu entry; it defines
   `GENIE_ENABLE_SCRIPT_DEBUGGER=1` for code that hooks into it. Default:
   OFF when `GENIE_PLAYER_ONLY` is ON and the build is a release
   (`CMAKE_BUILD_TYPE` `Release`/`MinSizeRel`, or `GENIE_RELOCATABLE`);
   ON otherwise; forced OFF for Emscripten (item 4). Multi-config
   generators (Visual Studio) have no `CMAKE_BUILD_TYPE`, so there only
   `GENIE_RELOCATABLE` (set by every release build) turns it off. Without it the trace
   function is today's watchdog check only, `--script_debug_*` flags are
   rejected as unknown, and the MCP fail-fast check compiles away.
7. **Errors:** malformed DAP input gets an error response and is logged
   (component `"script_debug"`); it never throws into the engine. A failed
   `listen` is a logged `false`, never a crash.

## 8. Testing

All in `genie_script_debugger_tests` (`src/script_debug/tests`), built
with the option and without the engine:

- **Transport:** framing (split and coalesced packets, bad headers),
  one-client rule, disconnect on socket close.
- **Paths:** client checkout, engine source and baked copies in that
  order; mapping back; packaged scripts as `sourceReference`s.
- **Debugger** (`test_script_debugger.cpp`), driven through `post()` over
  a bare `script_vm` running scripts on another thread, no socket: a breakpoint stops at the right path/line with the right
  frames; step in/over/out across nested calls and off the end of
  `on_tick` into the next entry; conditions, hit counts, logpoints;
  `raised`/`uncaught` stops with live locals; locals/globals and object
  expansion; a watch with an infinite loop returns an error and the
  script continues; evaluation cannot reach `os`, `eval` or `open`; a
  long pause does not time the callback out; the REPL changes globals;
  stop on entry and the engine label; detach resumes; stopped-only
  requests fail while running.
- **End to end** (checked by hand so far): a DAP client attaches to the
  demo project in `--mode=game --script_debug_wait`, sets a breakpoint in
  `scripts/common/mover.py`, checks `stopped`, `stackTrace`, locals and a
  watch, steps, continues and disconnects. An automated version (C++
  client over the real socket) is future work.
- The VS Code extension gets no automated tests beyond `tsc`; it holds no
  logic.

## 9. Integration boundaries

- **Depends on:** spec/23_scripting (VM, trace hook, entry guard, asset
  paths, faulting, `print` routing), spec/22_mcp_server (pattern for a
  process-level service; fail-fast check added), spec/36_asset_packages
  (sources without files), spec/26_genie_app_and_demos (flags, project
  root), spec/21_editor_ux (menu, status bar).
- **PocketPy:** no source change. Reads internal structures (`f_back`,
  the VM's pending exception) from `pocketpy_debug.c`, the same way
  `pocketpy_sandbox.c` does; the snapshot/sandbox tests catch an upgrade
  that changes them.
- **wish / bison:** no change needed. The idle hook is installed by
  `app/main.cpp` with SDL calls genie already makes.
- **Depended on by:** nothing yet. A future editor Script panel
  (spec/23 section 11) could show breakpoints from `status()`.

## 10. Open questions and future work

Not yet implemented: the editor's Debug menu and the bison/RMI surface of
the service (section 3.2), the `Engine` scope (section 4.3),
`loadedSources`, the paused window title (section 4.2), and an automated
end-to-end test (section 8).

1. **Line verification / breakpoint relocation:** move a breakpoint on a
   non-code line to the next code line by reading the compiled code
   object's line table (internal), or accept "never hits"?
2. **`setVariable`:** `py_Frame_newlocals` appears to build a new dict, so
   writing a fast local likely needs an internal hook (to verify); attributes and globals are
   easy. Defer all of it, or ship attributes/globals only?
3. **Edit-mode scripts:** scripts run only in play mode today; nothing to
   do unless spec/23's "scripts in edit mode" lands.
