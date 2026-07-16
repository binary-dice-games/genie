# genie — Examples

## Running the genie app

The `genie` app runs in standalone mode: server and client fused into one
process, no transport, always windowed via SDL3.

```sh
# Linux / MSYS2
./build/app/genie

# native Windows (Visual Studio generator)
./build/app/Release/genie.exe
```

### Flags

| Flag | Default | Description |
|------|---------|-------------|
| `--title` | `Genie` | Window title. |
| `--width` | `1280` | Initial window width in pixels. |
| `--height` | `720` | Initial window height in pixels. |
| `--font_size` | `16` | Base font size in pixels. |

Close the window to stop the app.
