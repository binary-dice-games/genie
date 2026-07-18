# genie — Examples

## Running the genie app

The `genie` app runs in standalone mode: server and client fused into one
process, no transport. It builds a small demo scene on startup -- a
`Window` containing a `Viewport` showing four textured quads (one per icon
in [resources/](../resources), laid out in a 2x2 grid with varied
position/rotation/scale) -- so a manual run has something to look at. The
renderer backend is selected at runtime with `--renderer`:

```sh
# Linux / MSYS2 -- SDL3 window (default)
./build/app/genie

# native Windows (Visual Studio generator)
./build/app/Release/genie.exe

# browser via WebSocket instead of a native window (requires
# -DWISH_ENABLE_WEB=ON at configure time)
./build/app/genie --renderer web
# then open http://127.0.0.1:8080 in a browser

# SDL_GPU deferred rendering demo (requires -DGENIE_ENABLE_SDL3_GPU=ON at
# configure time, plus a Vulkan-capable device -- see docs/building.md)
./build/app/genie --renderer sdl3_gpu
```

`--renderer sdl3_gpu` additionally lights the demo scene with a point light
and renders an overlapping "Tree"/"Character" quad pair whose per-pixel
depth/normal textures resolve via a real depth test (DESIGN.md §12) rather
than draw order.

### Flags

| Flag | Default | Description |
|------|---------|-------------|
| `--title` | `Genie` | Window title. |
| `--width` | `1280` | Initial window width in pixels. |
| `--height` | `720` | Initial window height in pixels. |
| `--font_size` | `16` | Base font size in pixels. |
| `--renderer` | `sdl3` | Rendering backend: `sdl3`, `sdl3_gpu`, or `web`. |
| `--web_port` | `8080` | HTTP/WebSocket port for `--renderer web`. |
| `--web_bind` | `127.0.0.1` | Bind address for `--renderer web`. |

With `--renderer sdl3`, close the window to stop the app. With `--renderer
web`, stop it with Ctrl+C.
