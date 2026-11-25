# genie — Building

genie inherits its platform support from wish: **Linux, MSYS2, and native
Windows (MSVC)**. See [wish's own building guide](../extern/wish/docs/building.md)
for prerequisites (CMake, a C++20 compiler, and the packages wish's SDL3/ImGui
stack needs on each platform). The `genie` app (a `genie::server` and a
`genie::client` over the in-memory transport) needs at least one of
`WISH_ENABLE_SDL3` (the default) or `WISH_ENABLE_WEB` on, so it has a
renderer backend to run. genie turns wish's own server-side media playback
(`WISH_ENABLE_MEDIA`) off: it builds its own miniaudio with the `ma_engine`
API that genie's audio subsystem needs, and the two copies would collide.

genie's own renderers -- `sdl3_gpu`, `sdl3_gl`, and `web_deferred`
(`spec/01_core_architecture/DESIGN.md`'s "Architectural decisions" section,
`spec/07_rendering/DESIGN.md`'s "Renderer backends" section) -- are the only
`--renderer` backends the `genie` app offers (ON by default,
`GENIE_ENABLE_SDL3_GPU`/`GENIE_ENABLE_SDL3_GL`/`GENIE_ENABLE_WEB_DEFERRED`
below). wish's forward-only `sdl3`/`web` renderers are no longer a runtime
option here (spec/18_architecture_migration/PLAN.md step 2).

## Getting the source

Clone the repository and initialize submodules (`extern/wish`, plus
everything wish itself needs):

```sh
git clone <genie-repo-url>
cd genie
git submodule update --init --recursive
```

## Configuring

```sh
cmake -S . -B build
```

### CMake options

| Option | Default | Description |
|--------|---------|-------------|
| `GENIE_BUILD_TESTS` | `ON` | Build and register genie's GoogleTest suite. |
| `GENIE_ENABLE_SDL3_GPU` | `ON` | Build `sdl3_gpu_renderer`, genie's own SDL_GPU-based deferred rendering backend (`spec/01_core_architecture/DESIGN.md`'s "Architectural decisions" section, `spec/07_rendering/DESIGN.md`'s "`sdl3_gpu_renderer`" section). Requires `glslc` (Ubuntu/Debian: `apt-get install glslc`, part of the `shaderc` package) on `PATH` to compile `src/imgui/shaders/*.glsl` to SPIR-V at build time, and a Vulkan-capable device to actually run (see "Deferred rendering" below). |
| `GENIE_ENABLE_SDL3_GL` | `ON` | Build `sdl3_gl_renderer`, a desktop OpenGL 3.3 core sibling to `sdl3_gpu_renderer` (`spec/07_rendering/DESIGN.md`'s "`sdl3_gl_renderer`" section), for environments with a working OpenGL stack but no Vulkan driver (e.g. WSL without a passthrough driver). Requires OpenGL dev headers/libs (`find_package(OpenGL)`); no shader compiler needed -- its GLSL is hand-authored text compiled at runtime. |
| `GENIE_ENABLE_WEB_DEFERRED` | `ON` | Build `web_deferred_renderer`, genie's own WebGL2 MRT deferred rendering web backend (`spec/01_core_architecture/DESIGN.md`'s "Architectural decisions" section, `spec/07_rendering/DESIGN.md`'s "`web_deferred_renderer`" section). Requires `WISH_ENABLE_WEB=ON` (genie seeds this default to `ON` itself, overriding wish's own default, so this "just works" unless explicitly overridden). |
| `GENIE_ENABLE_VIDEO` | `ON` | Build `video_component`/`video_manager` (`spec/16_video/DESIGN.md`), decoding video via FFmpeg. Requires `libavformat`/`libavcodec`/`libavutil`/`libswscale`/`libswresample` dev packages discoverable via `pkg-config` -- see "Video playback" below. Automatically downgrades to `OFF` (not a configure error) when they aren't found, since the rest of the engine builds and runs fine without video support. |
| `GENIE_BUILD_SHARED` | `ON` | Build `genie_client_dll` (`libgenie_client.so`/`genie_client.dll`), the bison-ABI dynamic library a host application embeds genie through -- see [spec/05_server/DESIGN.md](../spec/05_server/DESIGN.md#the-host-application-interface-a-bison-abi-dynamic-library) and `include/genie_client_c.h`. Also gates `bindings/cpp` (the header-only `genie_cpp` C++ binding and its example/tests) -- see [docs/bindings.md](bindings.md). |

wish's own CMake options (`WISH_ENABLE_SDL3`, `WISH_ENABLE_WEB`, etc.) are
still available and forwarded through `add_subdirectory(extern/wish)` -- see
[wish's building.md](../extern/wish/docs/building.md#cmake-options) for the
full list. genie forces `WISH_BUILD_TESTS=OFF` so wish's own (much larger)
test suite doesn't build as part of a normal genie build, and defaults
`WISH_ENABLE_WEB=ON` (see `GENIE_ENABLE_WEB_DEFERRED` above).

## Building

```sh
cmake --build build
```

The `genie` app binary lands at `build/app/genie` (`build/app/genie.exe` on
Windows).

`cmake --build build` also bakes `assets/` into `resources/`
(`spec/13_asset_toolchains/DESIGN.md`) via the `genie_assets` target, which
`genie` depends on -- no extra step needed, and cheap on an unchanged tree (the
baker skips anything already up to date). The shader toolchain (its only
toolchain so far, used to bake the checked-in demo shader) needs `glslc` on
`PATH` -- the same prerequisite `GENIE_ENABLE_SDL3_GPU` already documents, but
required *unconditionally* here, independent of that option:
`genie_asset_processor` exits non-zero if any asset fails to bake, which fails
the whole `cmake --build` (by design -- a broken/missing shader shouldn't
silently ship a stale or missing `resources/`). Run the baker by hand while
iterating on asset content, without a full rebuild:

```sh
./build/tools/asset_processor/genie_asset_processor --help
```

## Running the tests

```sh
ctest --test-dir build
```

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
with `-DGENIE_ENABLE_SDL3_GPU=OFF` -- `--renderer sdl3_gl`/`--renderer
web_deferred` are the other backends the `genie` app offers.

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

### `--renderer web_deferred`

Building the WebGL2 MRT web backend (`GENIE_ENABLE_WEB_DEFERRED`, `ON` by
default) needs no extra tools -- open `http://<web_bind>:<web_port>` in any
WebGL2-capable browser (including headless Chromium, e.g. via automation).
See `spec/07_rendering/DESIGN.md`'s "`web_deferred_renderer`" section for the
protocol and browser client. If
`-DWISH_ENABLE_WEB=OFF` is passed explicitly, also pass
`-DGENIE_ENABLE_WEB_DEFERRED=OFF` (its prerequisite) -- `--renderer
sdl3_gpu`/`--renderer sdl3_gl` are the other backends the `genie` app offers.

## Running native automation (SDL3)

`sdl3_gpu_renderer`/`sdl3_gl_renderer` implement the same automation
capability set `web_deferred_renderer` already has (query the widget tree,
screenshot, inject input) -- see `spec/07_rendering/DESIGN.md`'s "Automation"
notes on each backend's own section, and `include/genie_client_c.h`'s
"Automation" section for the C ABI. Requires `-DWISH_ENABLE_AUTOMATION=ON`
in addition to whichever SDL3 backend is enabled (both `ON` by default):

```sh
cmake -S . -B build -DWISH_ENABLE_AUTOMATION=ON
cmake --build build --target genie_client_dll
```

```python
from genie import Session

with Session(renderer="sdl3_gpu", title="genie automation demo") as s:
    scene_mgr = s.find_manager("scene_manager")
    # ... build a scene, as with a headless Session() ...
    tree = s.get_tree()
    s.click("some.dot.path")
    png_bytes = s.screenshot()
```

Without a display, SDL3's offscreen video driver opens both backends
(`sdl3_gpu` via Mesa's lavapipe Vulkan driver, `mesa-vulkan-drivers`):
`SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy`. The same applies to
`tests/test_demo_lighting.cpp`, a lighting regression test that renders the
demo on both backends. Set `GENIE_DEMO_LIGHTING_SCREENSHOT_DIR=<dir>` to keep
its screenshots. Its `web_deferred` counterpart is
`GENIE_WEB_AUTOMATION_TEST=1 node --test tests/web/*.test.mjs`, which needs
Node Playwright. The Python binding tests need `GENIE_LIB`/`BISON_LIB`
pointing at `build/src/libgenie_client.so` and
`extern/wish/extern/bison/bindings/python` on `PYTHONPATH` unless those are
found automatically.

Unlike `web_deferred_renderer`'s automation (reached over its WebSocket port
by a separate `wish.automation.AutomationClient` process) or wish's own
native SDL3 automation (reached over an existing RMI connection by a
separate `wish.Client` process), genie has no transport of any kind between
"the script" and "the render loop" -- `Session` *is* the process that owns
both, so the automation methods above are ordinary calls on the same
`Session` object already used to build the scene, no second client/process
involved.

## Video playback

Building `video_component`/`video_manager` (`GENIE_ENABLE_VIDEO`, `ON` by
default, `spec/16_video/DESIGN.md`) needs FFmpeg's decode libraries discoverable
via `pkg-config`:

- Ubuntu/Debian: `apt-get install libavformat-dev libavcodec-dev libavutil-dev libswscale-dev libswresample-dev pkg-config`
- MSYS2: `pacman -S mingw-w64-x86_64-ffmpeg mingw-w64-x86_64-pkgconf`
- Native MSVC: install an FFmpeg "dev"/"shared" SDK build (e.g. via vcpkg's
  `ffmpeg` port) and ensure its `.pc` files are on `PKG_CONFIG_PATH`.

If these aren't found, configuring still succeeds -- `GENIE_ENABLE_VIDEO`
is silently downgraded to `OFF` and the rest of the engine builds normally,
just without `VideoComponent` support. Video only renders on genie's own
`sdl3_gpu`/`sdl3_gl`/`web_deferred` backends (it needs
`deferred_capable_renderer::create_dynamic_texture()`); wish's plain
`sdl3`/`web` renderers never show a `VideoComponent`'s frames.

FFmpeg is used directly (libavformat/libavcodec/libavutil/libswscale/
libswresample) rather than libmpv or libvlc: libvlc is GPL-licensed,
incompatible with linking into this MIT-licensed engine; libmpv's LGPL
build is overly restrictive on available codecs and its full build is
GPLv2+. FFmpeg's own LGPL build (no `--enable-gpl`, no nonfree codecs) is
compatible via dynamic linking, and both libmpv/libvlc are themselves built
on FFmpeg -- using it directly avoids a whole player/OSD/scripting layer
this feature doesn't need.
