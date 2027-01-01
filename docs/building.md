# genie — Building

genie inherits its platform support from wish: **Linux, MSYS2, and native
Windows (MSVC)**. See [wish's own building guide](../extern/wish/docs/building.md)
for prerequisites (CMake, a C++20 compiler, and the packages wish's SDL3/ImGui
stack needs on each platform). The `genie` app (a `genie::server` and a
`genie::client` over the in-memory transport) needs
`WISH_ENABLE_SDL3` on (it is by default), so it has a renderer backend to run.
genie turns wish's own server-side media playback
(`WISH_ENABLE_MEDIA`) off: it builds its own miniaudio with the `ma_engine`
API that genie's audio subsystem needs, and the two copies would collide.

genie's own renderers -- `sdl3_gpu` and `sdl3_gl`
(`spec/01_core_architecture/DESIGN.md`'s "Architectural decisions" section,
`spec/07_rendering/DESIGN.md`'s "Renderer backends" section) -- are the only
`--renderer` backends the `genie` app offers (ON by default,
`GENIE_ENABLE_SDL3_GPU`/`GENIE_ENABLE_SDL3_GL` below). The browser build runs
`sdl3_gl`'s GLES profile; the former `web_deferred` streaming backend was
removed (`spec/28_unified_deferred_rendering/DESIGN.md`). wish's forward-only `sdl3`/`web` renderers are no longer a runtime
option here (spec/18_architecture_migration/PLAN.md step 2).

## Getting the source

Clone the repository and initialize submodules (`extern/wish`, plus
everything wish itself needs, `extern/box2d`, `extern/miniaudio` and
`extern/pocketpy`, the sandboxed Python interpreter behind game scripts --
spec/23_scripting/DESIGN.md; it is plain C11, always built, natively and for
wasm -- and `extern/enet`, the UDP transport of multiplayer sessions, built
with `GENIE_ENABLE_NET`):

```sh
git clone <genie-repo-url>
cd genie
git submodule update --init --recursive
```

### Third-party assets (optional)

`projects/packages` is the private
[genie-assets](https://github.com/binary-dice-games/genie-assets) submodule:
a genie project of third-party asset packages whose source art may not be published.
Nothing in genie needs it, and the command above skips it. With access, fetch
it with:

```sh
git submodule update --init --checkout projects/packages
```

## Configuring

```sh
cmake -S . -B build
```

### CMake options

| Option | Default | Description |
|--------|---------|-------------|
| `GENIE_BUILD_TESTS` | `ON` | Build and register genie's GoogleTest suite. |
| `GENIE_PLAYER_ONLY` | `OFF` (`ON` for wasm and Android) | Build a game player only: see "Player-only build". |
| `GENIE_ENABLE_PCH` | `ON` | Precompile the common headers (see "Build speed" below). |
| `GENIE_ENABLE_SDL3_GPU` | `ON` | Build `sdl3_gpu_renderer`, genie's own SDL_GPU-based deferred rendering backend (`spec/01_core_architecture/DESIGN.md`'s "Architectural decisions" section, `spec/07_rendering/DESIGN.md`'s "`sdl3_gpu_renderer`" section). Requires `glslc` (Ubuntu/Debian: `apt-get install glslc`, part of the `shaderc` package) on `PATH` to compile `src/imgui/shaders/*.glsl` to SPIR-V at build time, and a Vulkan-capable device to actually run (see "Deferred rendering" below). |
| `GENIE_ENABLE_SDL3_GL` | `ON` | Build `sdl3_gl_renderer`, a desktop OpenGL 3.3 core sibling to `sdl3_gpu_renderer` (`spec/07_rendering/DESIGN.md`'s "`sdl3_gl_renderer`" section), for environments with a working OpenGL stack but no Vulkan driver (e.g. WSL without a passthrough driver). Requires OpenGL dev headers/libs (`find_package(OpenGL)`); no shader compiler needed -- its GLSL is hand-authored text compiled at runtime. |
| `GENIE_SDL3_GL_ES` | `OFF` | Run `sdl3_gl_renderer` on an OpenGL ES 3.0 context instead of GL 3.3 core -- the profile the browser build always uses (see "WebAssembly" below). For testing that profile natively. |
| `GENIE_RELOCATABLE` | `OFF` | Build a release: compile in no build-tree path, so the app finds the demo, the asset baker and its resources beside its executable, as `cmake --install` and `cpack` lay them out ([releases.md](releases.md)). |
| `GENIE_ENABLE_NET` | `ON` (`OFF` for wasm) | Build the UDP network driver over ENet (`extern/enet`, pinned to v1.3.18) for multiplayer sessions ([networking.md](networking.md)). Replication and the in-process loopback driver always build; without this option hosting or joining reports that networking is unavailable. No system packages needed. |
| `GENIE_ENABLE_SCRIPT_DEBUGGER` | `ON` (`OFF` for a release player: `GENIE_PLAYER_ONLY` with a `Release`/`MinSizeRel` or `GENIE_RELOCATABLE` build; always `OFF` for wasm) | Build the script debugger: a Debug Adapter Protocol server VS Code attaches to with `--script_debug_port` ([script_debugging.md](script_debugging.md)). Off, the flags are unknown and the script VM carries no debugger hooks. Turn it on by hand to debug a release player. |

wish's own CMake options (`WISH_ENABLE_SDL3`, `WISH_ENABLE_WEB`, etc.) are
still available and forwarded through `add_subdirectory(extern/wish)` -- see
[wish's building.md](../extern/wish/docs/building.md#cmake-options) for the
full list. genie forces `WISH_BUILD_TESTS=OFF` so wish's own (much larger)
test suite doesn't build as part of a normal genie build, and
`WISH_BUILD_SHARED=OFF`: genie is a standalone application and builds no
shared library or C ABI.

## Building

```sh
cmake --build build
```

The `genie` app binary lands at `build/app/genie` (`build/app/genie.exe` on
Windows).

`cmake --build build` also bakes the demo project
(`projects/demo/assets` into `projects/demo/resources`,
`spec/13_asset_toolchains/DESIGN.md`) via the `genie_demo_assets` target, which
`genie` depends on -- no extra step needed, and cheap on an unchanged tree (the
baker skips anything already up to date). The demo's post-processing effects
are part of it; their `postfx`
toolchain uses `glslc` too, and `glslangValidator` when it is on `PATH` to
check every effect's GLSL ES 3.00 form for the browser build. The shader toolchain (used to bake
the demo project's sprite shader) needs `glslc` on
`PATH` -- the same prerequisite `GENIE_ENABLE_SDL3_GPU` already documents, but
required *unconditionally* here, independent of that option:
`genie_asset_processor` exits non-zero if any asset fails to bake, which fails
the whole `cmake --build` (by design -- a broken/missing shader shouldn't
silently ship a stale or missing `resources/`). Run the baker by hand while
iterating on asset content, without a full rebuild:

```sh
./build/tools/asset_processor/genie_asset_processor --help
```

Assets with an `"import"` section are imported first if their source art
changed, which needs Python; `--imports=check` in CI verifies that nobody forgot
to commit an import ([importing.md](importing.md)). The importer scripts come
from the source tree, or in a relocatable build from `tools/import` beside the
processor.

## Running the tests

```sh
ctest --test-dir build
```

Add `-j<n>` to run them in parallel: each test process has a temporary
directory of its own (`tests/test_temp_dir.cpp`), so they do not disturb each
other.

Rendering tests start the app offscreen and are **skipped** where a backend is
unavailable (app exit code 4), so read ctest's skip list before trusting a
green run (only the two `GalleryOfBuiltinEffectsOnTheDemo` tests always skip;
they write pictures to `GENIE_POST_SCREENSHOT_DIR` when it is set). To run them
all on Ubuntu/Debian:

```sh
apt-get install mesa-vulkan-drivers   # lavapipe, for sdl3_gpu
pip install numpy Pillow fontTools    # demo content generators
SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy ctest --test-dir build -j4
```

There is one test executable per test directory (`genie_editor_tests`,
`genie_scene_tests`, ...). To iterate on one area, build only its target and
filter the run:

```sh
cmake --build build --target genie_scene_tests
ctest --test-dir build -R SortOrder
```

## Build speed

- **Build what you need.** `cmake --build build --target genie` skips the
  tests. `-DGENIE_BUILD_TESTS=OFF` leaves them out of the default build.
- **Parallelism and memory.** With MSVC, genie runs `GENIE_COMPILE_JOBS`
  compiler processes across all projects (default: one per 3 GB of RAM, at
  most one per core). Linking is bounded only by `--parallel`, which counts
  projects built at once: use `cmake --build build --parallel 2` on a 16 GB
  machine. **Don't pass a bare `--parallel` or a large number**: many Debug
  links of the engine at once can exhaust memory and freeze the machine.
  `.vscode/settings.json` sets 2 for VS Code. The Ninja generator also
  works, and there genie limits concurrent links to 3.
- **Test debug info.** MSVC test executables link with `/DEBUG:FASTLINK`,
  which uses far less linker memory. Their debug information stays in the
  object files, so debug them inside the build tree.
- **Precompiled headers** (`src/pch.hpp`, `src/pch_engine.hpp`,
  `tests/test_pch.hpp`) are on by default; `-DGENIE_ENABLE_PCH=OFF` turns
  them off, which is also how to find a source file missing an `#include`.
- **wish's apps, examples and bindings are not built** by default
  (`EXCLUDE_FROM_ALL`); name one with `--target` if you need it.
- **Headers.** `src/server/genie_context.hpp` forward-declares the managers;
  include a manager's header in the `.cpp` that uses it
  (`spec/05_server/DESIGN.md`).

## Deferred rendering -- genie's renderers

### `--renderer sdl3_gpu`

Building the SDL_GPU backend (`GENIE_ENABLE_SDL3_GPU`, `ON` by default) needs
`glslc` on `PATH` (see the CMake options table above). Actually *running* it
needs a Vulkan-capable device -- on a machine/container with no GPU, install a
software Vulkan implementation (Ubuntu/Debian: `apt-get install
mesa-vulkan-drivers`, which provides the llvmpipe/lavapipe software rasterizer)
so `SDL_CreateGPUDevice()` has something to bind to. See
`spec/07_rendering/DESIGN.md`'s "Deferred pipeline" section for the pipeline
itself and its current limitations.

If a build environment has neither `glslc` nor a way to install it, configure
with `-DGENIE_ENABLE_SDL3_GPU=OFF` -- `--renderer sdl3_gl` is the other backend
the `genie` app offers.

**No working Vulkan driver (e.g. WSL without a passthrough driver)?** Use
`--renderer sdl3_gl` instead of installing `mesa-vulkan-drivers` -- it needs
only an OpenGL 3.3+ context, which Mesa's software (llvmpipe/softpipe)
rasterizer provides out of the box on most Linux/WSL setups with no extra
package.

### `--renderer sdl3_gl`

Building the desktop OpenGL backend (`GENIE_ENABLE_SDL3_GL`, `ON` by default)
needs only OpenGL dev headers/libs (near-universally available; no `glslc` or
other shader compiler required -- its GLSL is hand-authored text compiled at
runtime, see `src/render/gl_gbuffer_shaders.hpp`). Actually *running* it needs
an OpenGL 3.3+ context; on Linux/WSL, Mesa's software rasterizer
(llvmpipe/softpipe, part of most distributions' default Mesa install) is
usually sufficient with no extra package -- this is the backend to use when
`--renderer sdl3_gpu` fails for lack of a Vulkan driver.

## Running native automation (SDL3)

`sdl3_gpu_renderer`/`sdl3_gl_renderer` implement wish's automation
capability set (query the widget tree, screenshot, inject input) -- see `spec/07_rendering/DESIGN.md`'s "Automation"
notes on each backend's own section. genie is a standalone application, so
automation is used in-process: the `genie` app's `--screenshot` flag, and
C++ tests that drive a renderer's `automation_backend` directly. Requires
`-DWISH_ENABLE_AUTOMATION=ON` in addition to whichever SDL3 backend is
enabled (both `ON` by default):

```sh
cmake -S . -B build -DWISH_ENABLE_AUTOMATION=ON
cmake --build build --target genie
SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy build/app/genie --mode=game \
    --scene=scenes/lighting.scene --exit_after_frames=60 --screenshot=out.png
```

Without a display, SDL3's offscreen video driver opens both backends
(`sdl3_gpu` via Mesa's lavapipe Vulkan driver, `mesa-vulkan-drivers`):
`SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy`. The same applies to
`tests/test_demo_lighting.cpp`, screenshot regression tests that render the
demo project's lighting and sprites scenes on both backends, and to the
`demo_scene_*` smoke tests. Set `GENIE_DEMO_SCREENSHOT_DIR=<dir>` to keep
the screenshots.

## Player-only build

`GENIE_PLAYER_ONLY=ON` builds `genie` as a game player: game mode without the
editor, the player overlay (F3/F4/F5/F12), the MCP server, package building or
the asset baker (`spec/20_webassembly/DESIGN.md`, "Player-only build"). It
needs no `genie_asset_processor` and bakes nothing, so give it a project that
is already built (`genie --build`, [packages.md](packages.md)) or baked, both
made with a full build:

```sh
cmake -S . -B build-player -DGENIE_PLAYER_ONLY=ON
cmake --build build-player --config Release --target genie
./build-player/app/genie --project=projects/demo/build   # Windows: app/Release/genie.exe
```

The player keeps the game's aspect ratio (`video.width` x `video.height`),
adding black bars when the window or page has another shape, and shows the
same world area at every size.

With no `--project` it opens the `genie.project` in the working directory.
Editor flags (`--build`, `--rebake`, `--perf`, `--mcp_port`, ...) are unknown
to it, and `--mode=editor` is an error. `wish` itself is linked whole. Its
tests are the player's own plus the engine-independent ones.

## WebAssembly (browser build)

> **VS Code:** `.vscode/settings.json` sets `cmake.useCMakePresets` to
> `never`, so the CMake panel uses kits for native builds. The `wasm`
> presets (`CMakePresets.json`) are not offered there; build them from a
> terminal with the commands below (emsdk activated in that shell).

The `genie` player ("Player-only build" above) -- server and client -- also
builds to WebAssembly with [Emscripten](https://emscripten.org) and runs
inside a browser tab, no native process behind it
(`spec/20_webassembly/DESIGN.md`). It renders with `sdl3_gl_renderer`'s GLES
3.0 profile on WebGL2 and uses pthreads, so the page must be served with
cross-origin isolation headers.

Prerequisites:

- emsdk, activated in the shell (`source <emsdk>/emsdk_env.sh`; tested
  with Emscripten 7.0):

  ```sh
  git clone https://github.com/emscripten-core/emsdk.git
  ./emsdk/emsdk install latest
  ./emsdk/emsdk activate latest
  source ./emsdk/emsdk_env.sh
  ```

Build with the `wasm` preset (`CMakePresets.json`), which builds the player and turns off
everything the browser can't have (`sdl3_gpu`, the
shared libraries, wish's web renderer; bison's network transports and wish's
civetweb/libcurl are dropped automatically under Emscripten):

```sh
cmake --preset wasm
cmake --build build-wasm --target genie
```

This writes the player, `build-wasm/app/genie.html`/`.js`/`.wasm`. It holds no
project, so build it once and reuse it for any game.

**The project** goes in its own data file. Build it with a native full build,
then pack the output next to the player (Python only, no emsdk):

```sh
genie --project=projects/demo --build
python3 tools/wasm/pack_project.py projects/demo/build -o build-wasm/app/demo.data
```

After changing the game, run those two again and reload the page. The player
and the project must come from the same engine version.

Serve the directory with the COOP/COEP headers threads need --
`tools/wasm/serve.py` sets them; `python -m http.server` does not:

```sh
python3 tools/wasm/serve.py build-wasm/app --port 8000
```

`genie.html` plays `demo.data`; `genie.html?package=mygame.data` plays another
file served from the same site, and `?package=https://...` one from another
site that allows the page with CORS ([releases.md](releases.md#the-engine-in-the-browser)).

**Downloading levels as they are needed.** Pack with `--on-demand` and the data
file holds only the manifest, the catalog and the startup package; the other
packages go to a directory beside it, which the player downloads from on first
use ([packages.md](packages.md#downloading-packages-on-demand)):

```sh
python3 tools/wasm/pack_project.py projects/demo/build -o build-wasm/app/demo.data --on-demand
# writes demo.data and demo.packages/*.package: serve both
```

`cmake --preset wasm-release` (`build-wasm-release/`) adds LTO and Closure
for a smaller, faster bundle. Both presets already compile with `-O3`. Serve
everything compressed (gzip or Brotli).
Measured with the `wasm` preset (Emscripten 6.0.12, built demo project):
`genie.wasm` 12.1 MB (5.5 MB with gzip -9), `genie.js` 340 KB (77 KB), and
the demo's `demo.data` 25.6 MB.
**Hosting.** Any static host works if it can send
`Cross-Origin-Opener-Policy: same-origin` and
`Cross-Origin-Embedder-Policy: require-corp`. On hosts that can't set
headers (e.g. GitHub Pages) the page registers `coi-serviceworker.js`,
written beside it, which adds them, and reloads once.

**Tests.** The presets build no unit tests. To run the engine's under Node
(Emscripten's `CMAKE_CROSSCOMPILING_EMULATOR`), configure the full wasm tree,
which also needs a native `genie_asset_processor`
(`-DGENIE_HOST_ASSET_PROCESSOR=<path>`, default `./build/tools/asset_processor/`):

```sh
cmake --preset wasm -DGENIE_PLAYER_ONLY=OFF -DGENIE_BUILD_TESTS=ON
cmake --build build-wasm
ctest --test-dir build-wasm
```

The `sdl3_gl_renderer` lifecycle tests are left out (Node has no canvas),
and the two audio tests that need a device pulling frames skip (miniaudio
has no null backend on Emscripten). The browser itself is covered by a
Playwright smoke test (needs the `playwright` npm package with Chromium):

```sh
node tests/wasm/smoke_test.cjs build-wasm/app   # needs demo.data, see above
```

It serves the bundle, waits for the project's startup scene, checks the canvas
is not blank, clicks and types into it, and fails on any abort or page error.
`tests/wasm/audio_test.cjs <app dir> [package]` records the sound of a project
with music while the page is kept busy, and fails on dropouts.

**Not in the browser build:** the editor and overlay, automation (`get_tree`/`screenshot`), remote RMI transports,
and `--renderer sdl3_gpu`.

## Pushing changes to main

`main` is updated through pull requests, not direct pushes. Before pushing,
run the native tests and, if you touched shared code, the wasm ones (see
above):

```sh
cmake --build build && ctest --test-dir build
git switch -c <topic-branch>
git add <files> && git commit
git push -u origin <topic-branch>
gh pr create --base main
```

If the change also needs a new `extern/bison` commit, commit and push it in
the bison repository first, then check out that SHA in `extern/bison` and
commit the updated submodule pointer here (never commit inside the
submodule checkout itself), so the pointer exists on the remote when the PR
is pushed.

## Video playback

Video (`video_component`/`video_manager`, `spec/16_video/DESIGN.md`) is
always built, the browser included: it decodes **Ogg Theora** video with
Vorbis audio through the `extern/ogg`, `extern/vorbis` and `extern/theora`
submodules (`cmake/XiphVideo.cmake`), with no system packages. Decoding runs
on the CPU (no GPU decodes Theora), so keep clips modest -- at most 720p and
30 fps for the browser and mobile.

Only `.ogv` files are video assets. Convert other formats once, when
authoring, e.g. with the ffmpeg CLI:

```sh
ffmpeg -i in.mp4 -c:v libtheora -q:v 7 -c:a libvorbis -q:a 4 out.ogv
```

Video only renders on genie's own `sdl3_gpu`/`sdl3_gl` backends (it needs
`deferred_capable_renderer::create_dynamic_texture()`); wish's plain
`sdl3`/`web` renderers never show a `VideoComponent`'s frames.

## Project extensions

A `src/` folder beside a project's `genie.project` is compiled into genie.
Options (`GENIE_ENABLE_EXTENSIONS`, `GENIE_PROJECTS_DIR`,
`GENIE_DISABLED_EXTENSIONS`) are described in [extensions.md](extensions.md).
