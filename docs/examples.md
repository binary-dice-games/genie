# genie — Examples

## Running the genie app

The `genie` app runs in standalone mode: server and client fused into one
process, no transport. It builds a small demo scene on startup -- a
`Window` containing a `Viewport` showing four textured quads (one per icon
in [resources/](../resources), laid out in a 2x2 grid with varied
position/rotation/scale) -- so a manual run has something to look at. The
renderer backend is selected at runtime with `--renderer`. genie's own
`sdl3_gpu`/`web_deferred` backends are the two **main**, tested renderers
(DESIGN.md §1) and are the default (`sdl3_gpu`) and default web choice
(`web_deferred`); wish's forward-only `sdl3`/`web` remain for compatibility:

```sh
# Linux / MSYS2 -- SDL_GPU deferred rendering window (default; needs a
# Vulkan-capable device, or a software one -- see docs/building.md)
./build/app/genie

# native Windows (Visual Studio generator)
./build/app/Release/genie.exe

# browser via WebSocket, deferred (genie's own, main web renderer)
./build/app/genie --renderer web_deferred
# then open http://127.0.0.1:8080 in a browser

# wish's forward-only renderers (compatibility only, not required for new
# feature testing)
./build/app/genie --renderer sdl3
./build/app/genie --renderer web
```

`--renderer sdl3_gpu`/`web_deferred` additionally light the demo scene with a
point light and render an overlapping "Tree"/"Character" quad pair whose
per-pixel depth/normal textures resolve via a real depth test (DESIGN.md §12)
rather than draw order.

### Flags

| Flag | Default | Description |
|------|---------|-------------|
| `--title` | `Genie` | Window title. |
| `--width` | `1280` | Initial window width in pixels. |
| `--height` | `720` | Initial window height in pixels. |
| `--font_size` | `16` | Base font size in pixels. |
| `--renderer` | `sdl3_gpu` | Rendering backend: `sdl3_gpu` or `web_deferred` (genie's own, main); `sdl3` or `web` (wish's, compatibility only). |
| `--web_port` | `8080` | HTTP/WebSocket port for `--renderer web`/`web_deferred`. |
| `--web_bind` | `127.0.0.1` | Bind address for `--renderer web`/`web_deferred`. |

With `--renderer sdl3`/`sdl3_gpu`, close the window to stop the app. With
`--renderer web`/`web_deferred`, stop it with Ctrl+C.
