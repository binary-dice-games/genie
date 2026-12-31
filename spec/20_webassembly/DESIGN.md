# 20_webassembly — running genie in the browser as WebAssembly

## Purpose and scope

Compile the whole `genie` app -- `genie::server` (engine, renderer, every
manager) **and** `genie::client` (`app/app_client.cpp`) over
`memory_transport` -- to WebAssembly with Emscripten, so it runs entirely
inside a browser tab with no native process behind it.

This replaced the former `web_deferred_renderer`, where a *native* genie
server streamed draw commands over a WebSocket to a thin JavaScript client
(removed by spec/28_unified_deferred_rendering). Here the engine itself
runs in the browser; nothing is streamed.

In scope: a `genie.html`/`.js`/`.wasm`/`.data` bundle built from the same
sources as the native app, rendering through WebGL2, with input, audio and
physics working (and, since spec/16_video moved to Ogg Theora, video). Out
of scope (see "Non-goals"): the embedded C ABI (`genie_client_dll`) and its Python/C++ bindings, the
`genie_asset_processor` tool running in the browser, and remote RMI
transports.

Builds on `spec/01_core_architecture/DESIGN.md` (client/server layout,
renderer scope) and `spec/07_rendering/DESIGN.md` (`sdl3_gl_renderer`,
`deferred_capable_renderer`).

## The games site

GitHub Pages serves the player with every game of `examples/`
(`tools/wasm/build_site.py`, `.github/workflows/pages.yml`).

- **The root is built from `main`, not from the latest release.** The examples
  live in this repository and need the engine of their commit; building both
  together is the only pairing that always matches. Released players stay
  under `/vX.Y.Z/` for games hosted elsewhere.
- **Games are found, not listed:** a folder of `examples/` with a
  `genie.project` is published with the name and description of its manifest.
- **Tested as Pages serves it,** under a sub-path without COOP/COEP headers
  (`tests/wasm/games_test.cjs`), before deploying; the same run takes the
  pictures of the list.
- **Quitting** (`genie.app.quit()`) has no process to end. The render loop
  stops, a pthread joins the client and stops the server (the browser main
  thread must stay free: closing audio and writing saves run on it), and the
  page's `Module.onGameEnded` offers to play again or go back to the list.

## Player-only build

The browser (and, later, Android) genie only plays games, so it is built with
`GENIE_PLAYER_ONLY` (default `ON` under `EMSCRIPTEN`/`ANDROID`, available on
desktop). **This supersedes, for the default browser build, the "whole app"
wording and the asset baking of section 5 below**; both still describe the
full wasm tree (`-DGENIE_PLAYER_ONLY=OFF`), which the unit tests use.

- **Left out:** every `src/editor/` source except `editor_icons.cpp` (class
  attributes only, no PNGs), the thumbnail generator, timeline and curve
  editor widgets, the MCP server, the package builder, `genie_toolchains` and
  `genie_asset_processor`; the editor paths of the renderer, server, context
  and asset saves are compiled out. `game_shell` (with its F3/F4/F5/F12
  overlay) is replaced by `src/player/player_shell`, registered under the same
  `"GameShell"` name so `app_client` is unchanged.
- **Kept:** every scene component and runtime manager, including networking
  and project extensions, so any project that plays in game mode plays here.
- **wish is linked unchanged.** `genie::server`, the context, renderers and
  `Viewport` are built on it, so only genie's own code is removed; wish's
  unused widgets leave only as far as the linker drops them.
- **Framing:** the player frames the same world area at every window size.
  `player_shell` sets the Viewport's `"reference_size"` field to `video.width`
  x `video.height`: the view keeps that ratio, with black around it
  (`fit_aspect()`, `src/math/letterbox.hpp`), and a `pixel_snap` camera snaps
  its zoom at that size and then scales it
  (`camera_component::snap_to_reference()`). Snapping at the on-screen size
  would round the zoom to a different integer as the window changed, showing
  more or less of the world. The cost: at other sizes texels are not all the
  same number of screen pixels. The full build's `GameShell` fills its window
  and snaps at its size.
- **Content:** the player holds no project and bakes nothing, so one build
  serves every game. `tools/wasm/pack_project.py` packs a project (a `--build`
  output) into one data file; the page downloads the one named by `?package=`
  (default `demo.data`) and writes it to `/project` before `main()`.
  `package` may be another site's `http(s)` URL, fetched with CORS, so one
  published player (GitHub Pages, `docs/releases.md`) plays games hosted
  anywhere. This was same-origin only at first, because a project runs its
  scripts in the page; it was opened up because those scripts are
  sandboxed (`spec/23_scripting`), the site holds nothing of value but
  other games' saves (kept apart by project name), and a shared player is
  the point of a release. Hosts that cannot send COOP/COEP (GitHub Pages)
  get them from `coi-serviceworker.js`, registered by the page. The format is genie's
  own (an index followed by the file bytes, see the script) rather than
  Emscripten's `file_packager`, so packing needs no emsdk and yields one file
  that no engine build refers to. With `--on-demand` the file holds only
  what startup needs and the page points `packages_url` at
  `<name>.packages/` beside the data file (on its site), so the other
  packages are downloaded when used (`spec/36_asset_packages/DESIGN.md`
  section 4.5; `packages_url` in the query string is ignored, so a link
  cannot point it away from the data file). The full wasm
  tree still preloads the demo as `genie.data`.

## Status

Implemented (see [PLAN.md](PLAN.md) for each step's result). The demo app
builds as `genie.html` with Emscripten 7.0, renders, takes input and plays
audio in headless Chromium; 870+ GPU-free unit tests pass as wasm under
Node. Sections below describe the design as built.

## Feasibility summary

Possible, with no fundamental blocker. A survey of every dependency of the
`genie` target (November 2026, wish `9a07213`, bison `56fa7c7`):

| Dependency | Used for | WASM status | Action |
|---|---|---|---|
| bison core (`bison_object`, RMI, `memory_transport`) | object model, RMI | Portable C++20 | none |
| bison `socket`/`tls_socket`/`named_pipe`/`term` transports | remote RMI | Need libuv + mbedTLS; libuv does not build for Emscripten | exclude (new bison option) |
| nlohmann/json, yaml-cpp, gflags | parsing, flags | Portable | none |
| SDL3 (`extern/wish/extern/sdl3`) | window, GL context, input, gamepad | Official Emscripten port | use it |
| SDL3_image | image decode in wish | Builds; its tiff/webp/avif externals are not needed | turn those off |
| Dear ImGui + `imgui_impl_sdl3`/`imgui_impl_opengl3` | UI, editor | Supports WebGL2 (`#version 300 es`) | none |
| civetweb | `web_renderer`/`web_deferred_renderer` HTTP+WS server | No server sockets in a browser | exclude, like `ANDROID` already does |
| libcurl | `net::http_get` (`file_service::resolve_or_fetch`) | Needs real sockets and OpenSSL | exclude; stub or `emscripten_fetch` |
| miniz, stb | resources zip, image codecs | Portable | none |
| miniaudio | `audio_manager` | Has a Web Audio backend | use it |
| Box2D v3 | `physics_manager` | Portable C17 | build without x86 SIMD flags |
| PocketPy v2 (added later, spec/23_scripting) | `script_manager` | Portable C11, Emscripten is an upstream-tested platform | none (scripts run on the browser main thread under the per-frame budget) |
| `glslc` / SPIR-V, SDL_GPU | `sdl3_gpu_renderer` | SDL_GPU has no WebGL backend | `GENIE_ENABLE_SDL3_GPU=OFF` |
| `genie_asset_processor` | build-time baking | Host tool, cannot run as wasm during the build | run a native one (see "Asset baking") |

The four real pieces of work are: excluding bison's network transports,
an externally driven render loop in wish, a GLES 3.0 profile of
`sdl3_gl_renderer`, and the build plumbing. Everything else is a CMake
option.

## Key decisions

### 1. Emscripten with pthreads (not a single-threaded build)

genie is heavily threaded, and the threads are load-bearing, not
incidental:

- `bison::rmi::server` starts an accept thread plus
  `hardware_concurrency()` dispatch workers
  (`extern/wish/extern/bison/src/rmi/server/server.cpp`).
- `bison::rmi::client` starts a worker and an event thread, and every RMI
  call *blocks* the caller until the response arrives.
- `wish::server::start()` starts the render thread;
  `genie::server` adds the editor event pump thread; `video_manager` and
  `asset_manager` use worker threads.
- `app/main.cpp`'s `client.run()` blocks the calling thread for the life
  of the app.

A single-threaded build would mean rewriting bison RMI as callback-based
or running the whole client under `ASYNCIFY`; both are large and invasive.
So the build uses `-pthread` (Web Workers + `SharedArrayBuffer`).

**Consequence:** the page must be served with cross-origin isolation
headers (`Cross-Origin-Opener-Policy: same-origin`,
`Cross-Origin-Embedder-Policy: require-corp`), or it will not start. A
local dev server that sets them is part of the deliverables. Static hosts
that cannot set headers (GitHub Pages) need the `coi-serviceworker`
workaround; documented, not built in.

### 2. The browser main thread drives the render loop

On the web, WebGL calls must be made on the browser main thread, and that
thread must return to the browser event loop every frame
(SDL3's `docs/README-emscripten.md`, "Do you need threads?"). Today
`wish::server::render_loop()` is a `while (running_)` loop on its own
`std::thread`, and `main()` blocks in `client.run()`. Neither can stay as
is on the main thread.

Layout in the wasm build:

```
browser main thread            pthreads (Web Workers)
-------------------            ----------------------------------------
main()                         bison RMI accept + dispatch workers
  server.start(no render       genie::server editor event pump
          thread)              demo client thread: client.run()
  start client thread  ----->    (blocking RMI calls, as today)
  emscripten_set_main_loop(
    server.run_frame)          asset / audio worker threads
  return
run_frame(): poll_events,
  tick, render sessions
```

This needs one wish change: `wish::server::render_loop()`'s body becomes
`render_iteration()`, shared with a new public `run_frame()`, and
`set_external_render_loop(true)` (called before `start()`) makes `start()`
skip spawning the render thread. `run_frame()` runs `renderer::setup()` on
its first call and `teardown()` once the server stops; `stop()` tears down
too if called from the `run_frame()` thread after setup. Native builds
keep today's behaviour by default; the wasm `main()` calls `run_frame()`
from `emscripten_set_main_loop()`. Shutdown (`should_quit()`, window
closed) becomes `emscripten_cancel_main_loop()` plus a pthread that joins the client
thread ("The games site"), instead of code after `client.run()` returns.

Rejected alternative: `-sPROXY_TO_PTHREAD` + `-sOFFSCREENCANVAS_SUPPORT`,
which keeps the render thread as is and moves the canvas to a worker. SDL3
does not support running its video subsystem off the main thread on
Emscripten, and input events still arrive on the main thread, so this
trades one small wish change for an unsupported SDL configuration.

**Main-thread blocking rule.** The main thread may take short locks (the
session `rlock` while rendering, the sessions map lock), which Emscripten
allows by spinning. It must never make a blocking RMI call, `join()` a
thread that is still running, or wait on a condition variable for another
thread's work. All application logic stays on the client thread.

**Thread pool sizing.** A pthread created while the main thread has not
yet yielded only starts if a worker is already in the pool, otherwise the
creator deadlocks. Every thread created before the first
`emscripten_set_main_loop()` return (accept, dispatch workers, client
worker/event, pump, demo client, miniaudio) must fit in
`-sPTHREAD_POOL_SIZE`. bison's dispatch worker count is
`hardware_concurrency()` (`navigator.hardwareConcurrency`, often 8-20),
so the wasm build caps it (a bison `server` setting, or a compile-time cap
under `__EMSCRIPTEN__`) and sets the pool size to the resulting total plus
headroom.

### 3. Renderer: a GLES 3.0 / WebGL2 profile of `sdl3_gl_renderer`

genie only targets renderers it implements itself
(`spec/01_core_architecture/DESIGN.md`, "Architectural decisions"). Of the
three:

- `sdl3_gpu_renderer` needs SDL_GPU, which has no WebGL backend. A
  WebGPU backend would be a separate future project.
- `web_deferred_renderer` *is* a remote protocol; it needs civetweb.
- `sdl3_gl_renderer` already uses only the GL subset WebGL2 has: FBOs with
  `glDrawBuffers` (MRT), `RGBA8` colour and `DEPTH_COMPONENT32F` depth
  textures, VAOs, UBOs (`glUniformBlockBinding`), `glReadPixels`, no
  `glPolygonMode` (wireframe is an ImGui overlay, `genie_ui_renderer.cpp`),
  no `glGetTexImage`.

So the wasm build uses `sdl3_gl_renderer` with a **GLES 3.0 profile**
selected at compile time (`__EMSCRIPTEN__`, or a `GENIE_GL_ES` define so
it can also be tested on native GLES/ANGLE):

- request an ES 3.0 context (`SDL_GL_CONTEXT_PROFILE_ES`, 3.0);
- `ImGui_ImplOpenGL3_Init("#version 300 es")`;
- `glClearDepthf` (GLES has no double `glClearDepth`), loaded like the
  other entry points;
- in the browser, swap interval 1: Emscripten maps it to
  `requestAnimationFrame` pacing (0 would fall back to `setTimeout`);
- the six shaders in `src/render/gl_gbuffer_shaders.hpp` get their
  `#version 330 core` line replaced by `#version 300 es` plus
  `precision highp float; precision highp int;` at load time, instead of a
  second hand-maintained copy (GLSL 330 core and GLSL ES 300 differ only
  in that header for the features those shaders use; any further
  difference is fixed in the shared source);
- `gl_functions` loading stays as is (`SDL_GL_GetProcAddress()` works
  under Emscripten), or uses `<GLES3/gl3.h>` directly.

This is a profile, not a fourth renderer class, so the render-mode parity
policy and the `--renderer sdl3_gl` name are unchanged. `--renderer`
defaults to `sdl3_gl` in the wasm build, and the other values report
"not compiled in" as they already do.

Sprite shaders run on this profile from the same baked GLSL as on desktop GL,
rewritten by `to_gles300()` (`spec/63_shader_thumbnails/DESIGN.md` section 3).

### 4. Dependency carve-outs follow the existing `ANDROID` precedent

wish already builds without civetweb and libcurl when `ANDROID` is set
(`extern/wish/CMakeLists.txt`). The wasm build reuses that shape:
`if(NOT ANDROID AND NOT EMSCRIPTEN)` around civetweb/libcurl, and
`WISH_ENABLE_WEB=OFF`. `net::http_get` gets a small Emscripten
implementation over `emscripten_fetch` (synchronous mode is allowed off
the main thread, and `file_service::resolve_or_fetch` only runs during RMI
dispatch on a worker), or a stub that reports "unsupported" if that turns
out to be more than a few lines. Same-origin and CORS rules apply.

bison gets a `BISON_ENABLE_NET_TRANSPORTS` option (default `ON`, forced
`OFF` under Emscripten) that drops libuv, mbedTLS and the socket, TLS,
named-pipe and term transport sources, the app layer, `bison_abi`,
`bison-cli`, `srv`, examples and bindings, leaving `memory_transport`. It
sets the PUBLIC define `BISON_NO_NET_TRANSPORTS`, which `wish::server`'s
constructor checks before probing for a socket transport. bison also caps
its RMI dispatch workers at `server::kMaxEmscriptenDispatchWorkers` (4)
under Emscripten. wish skips its `app/` (wish-cli) and `examples/` under
Emscripten, since both are built on bison's app layer.

Two small portability fixes fell out of compiling: libc++'s
`file_time_type` counts in `__int128`, which has no `std::to_string`
overload (`wish/src/client/resource_sync.hpp` narrows it), and genie_core
relied on wish's `web_renderer.cpp` for stb_image's implementation, so it
now compiles `src/assets/stb_image_impl.cpp` itself when
`WISH_ENABLE_WEB` is off.

### 5. Asset baking stays a native, build-time step

`genie_assets` runs `genie_asset_processor` while building. A wasm build is
a cross build, so that tool cannot run from it. The wasm configure step
takes a host tool path (`-DGENIE_HOST_ASSET_PROCESSOR=<native build>/...`,
found with `find_program()` if not given) and runs it the same way; when
it isn't available, it fails configuration with a message to build the
native tree first. `glslc` is still needed by that native tool for the
shader toolchain, whose ES 300 output is what the wasm build would use.

The baked `resources/` tree is packaged with
`--preload-file ${CMAKE_SOURCE_DIR}/resources@/resources`, and the wasm
`genie` target compiles with `GENIE_RESOURCES_DIR="/resources"`.

### 6. Filesystem, sessions and configuration

- Emscripten's in-memory MEMFS backs everything. The per-session
  `resource_dir` (`/tmp/wish_<id>`) and the wish home
  (`$HOME/.wish`, `HOME=/home/web_user`) both live there and vanish on
  reload. Persisting the wish home with IDBFS is a later option.
- `os_user` (`getpwuid_r`) returns Emscripten's `web_user`; `machine_info`
  reads `/proc/*` files that don't exist and must report 0 rather than
  fail (to verify in step 1).
- gflags parses `Module.arguments`; the shell page fills them from the URL
  query string (`?renderer=sdl3_gl&width=1600`), so `--config` and the
  other flags keep working. `genie.json` can be preloaded next to
  `resources/`.

### 7. Input, audio, physics, video

- **Input.** SDL3's Emscripten port delivers keyboard, mouse, touch and
  Gamepad API events, so `input_manager`'s SDL polling path works as on
  desktop.
- **Audio.** miniaudio's Web Audio backend. Its JavaScript side only
  exists on the browser main thread, but `audio_manager` is created on an
  RMI worker, so `ma_engine_init()`/teardown are proxied to the main thread
  with `emscripten_proxy_sync()` (`spec/10_audio/DESIGN.md`, "Browser
  (WebAssembly) build"). The `AudioContext` starts suspended; miniaudio
  resumes it on the first click or key press (verified by the smoke test).
  Mixing uses the main-thread `ScriptProcessorNode` path; miniaudio's
  AudioWorklet mode (`MA_ENABLE_AUDIO_WORKLETS`, `-sAUDIO_WORKLET
  -sWASM_WORKERS`) would keep audio from glitching when the main thread is
  busy and is a follow-up. miniaudio has no null backend on Emscripten.
- **Physics.** Box2D builds unchanged (its AVX2 option is off by default);
  wasm SIMD (`-msimd128`) is a later optimisation.
- **Video.** Originally off (FFmpeg). Since spec/16_video replaced FFmpeg
  with Ogg Theora, the Xiph decoders compile unchanged with Emscripten and
  video plays in the browser, decoded in software on a pthread.

### 8. Toolchain flags

- `emcmake cmake -S . -B build-wasm` with a checked-in preset
  (`CMakePresets.json` `wasm` preset) holding the options below.
- Options: `GENIE_ENABLE_SDL3_GPU=OFF`, `WISH_ENABLE_WEB=OFF`,
  `WISH_ENABLE_AUTOMATION=OFF` (initially). (`WISH_BUILD_SHARED` is forced
  off by genie's own CMakeLists; genie has no shared library or C ABI.)
- Compile: `-pthread -fwasm-exceptions` for every target (preset
  `CMAKE_C_FLAGS`/`CMAKE_CXX_FLAGS`; genie uses C++ exceptions across RMI,
  and native wasm exceptions are much faster than JS emulation).
- Link (`app/CMakeLists.txt`): `-sUSE_WEBGL2 -sMIN/MAX_WEBGL_VERSION=2
  -sFULL_ES3 -sGL_ENABLE_GET_PROC_ADDRESS` (the renderer loads entry points
  through `SDL_GL_GetProcAddress()`), `-sALLOW_MEMORY_GROWTH` with
  `-sINITIAL_MEMORY=256MB`, 1 MB main and pthread stacks,
  `-sPTHREAD_POOL_SIZE=32` (`GENIE_WASM_PTHREAD_POOL_SIZE`; the app starts
  about 9 threads before its first frame, and a scene load adds up to 8, so a
  pool of 16 ran out),
  `-sEXIT_RUNTIME=0`, `-sFETCH` (from wish, for `http_get`), the page
  shell `app/wasm/shell.html` and `--preload-file resources@/resources`.
- Release builds (`wasm-release` preset, `GENIE_WASM_RELEASE`): `-flto
  --closure=1`; debug-ish builds add `-sASSERTIONS=1`.
  The wasm will be large (tens of MB before compression; Dear ImGui,
  implot, bison, yaml-cpp, Box2D, miniaudio); serve it with Brotli/gzip.
  Size is measured, not optimised, in this project.

## Testing

- **Unit tests under Node.** The GoogleTest suites that don't need a GPU
  or a window (`genie_math_tests`, `genie_scene_tests`,
  `genie_events_tests`, the config, navigation, coroutine and particle
  tests, ...) build as wasm and run with `node` (which supports pthreads
  via `worker_threads`); `ctest` runs them through
  `CMAKE_CROSSCOMPILING_EMULATOR` (set by Emscripten's toolchain file to
  `node`). This catches portability bugs (`long` size, alignment,
  `std::filesystem` on MEMFS, thread pool sizing) without a browser.
- **Browser smoke test.** `tests/wasm/smoke_test.cjs` (Node Playwright,
  the variant available in the cloud environment) serves the bundle with
  `tools/wasm/serve.py`, opens it in headless Chromium (WebGL2 via
  SwiftShader), waits for the app client's `[genie] project ready`
  console line, checks cross-origin isolation, that the canvas is not
  blank, that a click resumes Web Audio and a key press is harmless, and
  that nothing aborted. Test executables link with `-sPROXY_TO_PTHREAD
  -sNODERAWFS` so they may block and see the real filesystem.
- Native builds must be unaffected: the existing suite still passes with
  default options after every step.

wish's automation (`AutomationClient`, `genie.Session`) is not available
in the browser build at first. Exposing `genie_automation_*` through
`emscripten::val`/`ccall` for Playwright is a later option.

## Non-goals

- The C ABI (`genie_client_dll`), Python and C++ bindings.
- Remote RMI from the browser (a wasm genie client talking to a native
  server over WebSocket). Possible later as a new bison WebSocket transport
  backed by the browser's `WebSocket` API; not needed to run the app.
- `sdl3_gpu_renderer` on WebGPU.
- A single-threaded (no `SharedArrayBuffer`) build.
- Running `genie_asset_processor` in the browser.

## Risks and open questions

- **Pthread pool deadlocks** at startup if any thread is created before
  the main loop yields and the pool is too small. Mitigated by capping
  dispatch workers and sizing the pool explicitly; diagnosed with
  `-sPTHREADS_DEBUG` and `-sASSERTIONS=2`.
- **Main-thread lock contention.** The render frame takes each session's
  `rlock` while an RMI dispatch holds its `wlock`; a long dispatch stalls
  a frame (the same as native), but on the web a stall over a few seconds
  shows the "page unresponsive" prompt. Watch during the demo's initial
  scene build.
- **SDL3 + ImGui GL ES details**: sRGB framebuffer defaults, the depth
  buffer of the default framebuffer, `SDL_GL_SetSwapInterval` behaviour
  under `requestAnimationFrame`. Confirmed in the renderer step.
- **Third-party code compiled with `-pthread`** must all be built with the
  same flag (Emscripten rejects mixing); every `add_subdirectory()`
  dependency inherits it through `CMAKE_C_FLAGS`/`CMAKE_CXX_FLAGS` in the
  preset.
- **Binary size and load time**: 8.6 MB wasm (4.4 MB gzipped) plus a
  5.8 MB `.data`, measured in the release build; splitting off the editor
  UI or lazy-loading resources would be the next levers.

Open follow-ups after implementation:

- miniaudio's AudioWorklet mode instead of `ScriptProcessorNode`.
- Exposing automation (`get_tree`/`screenshot`/input) to Playwright, so
  browser tests can assert on the widget tree (e.g. click-to-select).
- The deferred lighting in the demo lights different quads on
  `sdl3_gl` (incl. this build) than on `web_deferred` -- likely a
  pre-existing Y flip in one backend, not specific to the browser build.
